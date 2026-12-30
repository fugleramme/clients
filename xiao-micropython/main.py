"""Fugleramme's page on a Seeed Spectra 6 panel: the 13.3" from a XIAO EE02
board, or the 7.3" from a XIAO EE04. config.py's WIDTH and HEIGHT pick which.

MicroPython's SEEED_XIAO_ESP32S3 build (the 13.3" needs the board's octal
PSRAM), copied to the board as main.py. Enable "External e-ink panel" on the
frame's admin page and set "External panel size" to the panel's first. Every wake it asks the frame for /frame.e6 with the ETag of the last
frame page on the glass (or none if a notice replaced it); an unchanged page
costs a 304 and nothing else. A new one is downloaded whole, checked, and only
then sent to the panel. The frame may be served over HTTPS, which the port
picks. Then it sleeps for the poll the page's header carries, which is the
admin's "Panel refresh", never below MIN_SLEEP_MINUTES (or until
DAILY_UPDATE_TIME each day when configured in config.py).

Every page request carries the panel's health as query parameters: battery
voltage, a CRC32 of its program, wake counters and how the previous wake and
its refresh went. The frame's access log is the telemetry; the frame parses
nothing. Below LOW_BATTERY the panel asks once to be charged and then draws
nothing more, so the request stays on the glass once the battery is flat, but
it keeps requesting the page so the log follows the cell as it drains.

When something goes wrong the panel says so in black on white, once: a page
that does not fit this panel or a frame that is not serving one at once, a
frame it cannot reach only after NOTICE_AFTER wakes in a row, so a restart or
a Wi-Fi blip leaves the birds up. The next page that arrives replaces it.

The panel is taken over without a cut to its supply. A brief interruption of
an energised panel has repeatedly left it unable to refresh, though the exact
mechanism is not established. A refresh is trusted only when BUSY actually
moved and stayed low for a full refresh's time. A failed refresh is never
retried in the same wake; the next wake's takeover recovers the panel.

Every OTA_EVERY_N_RUNS wakes the panel also asks the frame for its own program
at FIRMWARE. A different program is downloaded, compile-checked and staged as
main.py.new, and boot.py swaps it in at the next boot as a trial: the new
program deletes boot.py's main.py.bak once a wake has reached the frame
without a problem, and otherwise boot.py puts the old one back and keeps the
rejected version at bay through main.etag. A watchdog in boot.py catches a
program that hangs instead of crashing, and an update that keeps failing the
same way is announced on the glass. OTA is off while FIRMWARE is None.

The user LED (GPIO21, active low) reports the wake: 1 long = button 1, 2 long
= button 2, 1 short = timer wake or reset. Button 2 only checks for updates
while OTA is on. Then short-long-short once Wi-Fi is up, five short when it
cannot join, steady on while the panel refreshes (~30 s), and three short if
that refresh failed.

The file format is in Fugleramme's docs
(https://arnegiacomo.dev/fugleramme/screens/#e6-file-format). The panels'
command sequences come from Seeed_GFX2's Driver_T133A01.cpp and
Driver_ED2208.cpp (https://github.com/Seeed-Studio/Seeed_GFX2, MIT License,
see its LICENSE). The 13.3"'s is only inspired by it: several changes were
made at once to recover a corrupted panel. They seem to fix the failures seen
here. They were not bisected, so which change matters is not known.
GPIO 43 and 44 double as UART0, so use the USB REPL.
"""

import binascii
import json
import os
import socket
import ssl
import struct
import time
from collections import namedtuple

import config
import esp32
import framebuf
import machine
import network

RUN_STARTED_MS = time.ticks_ms()

# load configuration
WIFI_NETWORKS = config.WIFI_NETWORKS
WIFI_HINT = config.WIFI_HINT
FRAME_HOST = config.FRAME_HOST
FRAME_PORT = config.FRAME_PORT
FRAME_TLS = config.FRAME_TLS
FIRMWARE = getattr(config, "FIRMWARE", None)
OTA_ENABLED = isinstance(FIRMWARE, str)
MIN_SLEEP_MINUTES = config.MIN_SLEEP_MINUTES
NOTICE_AFTER = config.NOTICE_AFTER
# OTA replaces main.py but not config.py, so an older config.py may lack these.
LOW_BATTERY = getattr(config, "LOW_BATTERY", 3.6)
DAILY_UPDATE_TIME = getattr(config, "DAILY_UPDATE_TIME", None)
UTC_OFFSET_HOURS = getattr(config, "UTC_OFFSET_HOURS", 0)
DST_RULE = getattr(config, "DST_RULE", None)
NTP_HOST = getattr(config, "NTP_HOST", "pool.ntp.org")
MIN_VALID_YEAR = 2025
WIDTH = config.WIDTH
HEIGHT = config.HEIGHT

# /frame.e6: a 20-byte little-endian header, then the left-controller rows
# followed by the right-controller rows.
HEADER = "<4sHBBHHII"
BLACK, WHITE = 0, 1

# T133A01 and ED2208 BUSY is active-low: LOW while refreshing, HIGH when idle.
# A healthy 13.3" full refresh stays busy for about 28 s, or about 47 s on a
# cold panel. Treat a missing or very short BUSY-low as a refresh that never
# started.
REFRESH_START_MS = 2_000
REFRESH_MIN_BUSY_MS = 10_000
REFRESH_TIMEOUT_MS = 60_000

# boot.py arms this; main.py feeds it during long network waits.
WATCHDOG_TIMEOUT_MS = 300_000

# The panel's program is checked every OTA_EVERY_N_RUNS wakes. An update is
# staged for boot.py, which swaps it in and leaves main.py.bak behind until
# the new program has pulled a page cleanly. The board pulls the buttons high
# and a press pulls them low: any press on button 1 (GPIO2, XIAO D1) forces a
# fresh page, while button 2 (GPIO3, XIAO D2, "Next Page") asks for an update
# check at once when OTA is on. EXT0 and EXT1 tell the two buttons apart after
# the wake.
OTA_EVERY_N_RUNS = 48
MAX_FIRMWARE_BYTES = 1_000_000
BUTTON_REFRESH = 2
BUTTON_NEXT = 3

# The XIAO's user LED (GPIO21) is the board's only controllable light: active
# low, so 0 is on. It blinks the wake's progress, since a page takes a while.
LED = 21
SHORT, LONG = 120, 480

# ADC_EN gates VBAT through a 10K/10K divider into BAT_ADC.
BAT_ADC, ADC_EN, BAT_RATIO = 1, 6, 2.0
# No cell powering the board reads below this: a lower reading means none is
# connected (USB only) or the read failed.
NO_BATTERY = 3.0
# Volts above LOW_BATTERY that lift the request to charge again.
RECHARGED = 0.2
# Only a charge reaches this; it restarts the counters the request reports.
FULL_BATTERY = 4.1
LOW_BATTERY_MESSAGE = (
    "The battery is nearly empty. Plug in a USB-C cable to charge it and bring the birds back."
)

FRESH = {
    "etag": "",
    "shown": "",
    "failures": 0,
    "poll": MIN_SLEEP_MINUTES,
    "wakes_since_firmware_check": 0,
    "wakes_since_redraw": 0,
    # When the battery last read FULL_BATTERY, and the wakes since.
    "charged_at": None,
    "wakes_since_charge": 0,
    # The previous wake's work, reported by the next one.
    "last_wake_duration_ms": 0,
    "last_refresh_result": "",
    "last_refresh_duration_ms": 0,
    "ota_failures": 0,
}

# (result, duration in ms) of this wake's last panel refresh, if it had one.
LAST_REFRESH = None

# EE02 and EE04 wiring, from Seeed_GFX2's XIAO_ePaper_Board_Configs.h. Only the
# EE02 has CS1, for the 13.3"'s second controller.
SCK, MOSI = 7, 9  # XIAO D8, D10
CS0, CS1, DC, RST, BUSY, POWER = 44, 41, 10, 38, 4, 43

# Controller-select bit flags for the shared SPI bus. BOTH reaches every
# controller a glass has.
PRIMARY, SECONDARY, BOTH = 1, 2, 3

# Each row is (controller target, register command, command data), in hardware init order.
T133A01_INIT = (
    (PRIMARY, 0x74, b"\x00\x0c\x0c\xd9\xdd\xdd\x15\x15\x55"),
    (BOTH, 0xF0, b"\x49\x55\x13\x5d\x05\x10"),
    (BOTH, 0x00, b"\xdf\x69"),
    (PRIMARY, 0xA5, b"\x44\x54\x00"),
    (BOTH, 0x50, b"\x37"),
    (BOTH, 0x60, b"\x03\x03"),
    (BOTH, 0x86, b"\x10"),
    (BOTH, 0xE3, b"\x22"),
    (BOTH, 0x61, b"\x04\xb0\x03\x20"),
    (PRIMARY, 0x01, b"\x0f\x00\x28\x2c\x28\x38"),
    (PRIMARY, 0xB6, b"\x07"),
    (PRIMARY, 0x06, b"\xe0\x20"),
    (PRIMARY, 0xB7, b"\x01"),
    (PRIMARY, 0x05, b"\xe0\x20"),
    (PRIMARY, 0xB0, b"\x01"),
    (PRIMARY, 0xB1, b"\x02"),
    # PLL: absent from the Seeed init. One of the changes added at once.
    # Whether it matters on its own is not known.
    (BOTH, 0x30, b"\x08"),
)

# The 7.3"'s single controller, as Seeed's driver sets it up.
ED2208_INIT = (
    (PRIMARY, 0xAA, b"\x49\x55\x20\x08\x09\x18"),
    (PRIMARY, 0x01, b"\x3f\x00\x32\x2a\x0e\x2a"),
    (PRIMARY, 0x00, b"\x5f\x69"),
    (PRIMARY, 0x03, b"\x00\x54\x00\x44"),
    (PRIMARY, 0x05, b"\x40\x1f\x1f\x2c"),
    (PRIMARY, 0x06, b"\x6f\x1f\x16\x25"),
    (PRIMARY, 0x08, b"\x6f\x1f\x1f\x22"),
    (PRIMARY, 0x13, b"\x00\x04"),
    (PRIMARY, 0x30, b"\x02"),
    (PRIMARY, 0x41, b"\x00"),
    (PRIMARY, 0x50, b"\x3f"),
    (PRIMARY, 0x60, b"\x02\x00"),
    (PRIMARY, 0x61, b"\x03\x20\x01\xe0"),
    (PRIMARY, 0x82, b"\x1e"),
    (PRIMARY, 0x84, b"\x01"),
    (PRIMARY, 0x86, b"\x00"),
    (PRIMARY, 0xE3, b"\x2f"),
    (PRIMARY, 0xE0, b"\x00"),
    (PRIMARY, 0xE6, b"\x00"),
)

# What sets one glass apart from another. `cs` lists the controllers' select
# pins, PRIMARY first: each takes an equal run of the payload. `reset` is the
# reset pulse's low and high time in ms, and `ready_after_reset` whether BUSY
# goes high after it: the ED2208 keeps it low until its setup is in. `ccset`
# is CCSET's data before each controller's pixels, or None for none, and `drf`
# the refresh command's data. `scale` and `margin` size the notice text, since
# the built-in font is only 8 px.
Layout = namedtuple(
    "Layout",
    ("name", "cs", "init", "reset", "ready_after_reset", "ccset", "drf", "scale", "margin"),
)

# The glass is picked by the size the config names: OTA replaces main.py but
# never config.py, so the program cannot ask for anything older configs lack.
LAYOUTS = {
    # 100/100 ms reset. Seeed uses 20/20 ms. CCSET before each controller's
    # DTM, unlike the Seeed driver. Both among the changes made at once.
    (1200, 1600): Layout(
        name='13.3"',
        cs=(CS0, CS1),
        init=T133A01_INIT,
        reset=(100, 100),
        ready_after_reset=True,
        ccset=b"\x01",
        drf=b"\x01",
        scale=4,
        margin=96,
    ),
    (800, 480): Layout(
        name='7.3"',
        cs=(CS0,),
        init=ED2208_INIT,
        reset=(20, 10),
        ready_after_reset=False,
        ccset=None,
        drf=b"\x00",
        scale=3,
        margin=48,
    ),
}
LAYOUT = LAYOUTS[(WIDTH, HEIGHT)]


class Problem(Exception):
    def __init__(self, message: str, lasting: bool = False):
        super().__init__(message)
        self.lasting = lasting


class RefreshProblem(OSError):
    def __init__(self, message: str, code: str):
        super().__init__(message)
        self.code = code


_WATCHDOG = None


def blink(pattern) -> None:
    """Blink the user LED: `pattern` is on-durations in ms, off in between."""
    led = machine.Pin(LED, machine.Pin.OUT, value=1)  # active low: 1 is off
    for duration in pattern:
        led.value(0)
        time.sleep_ms(duration)
        led.value(1)
        time.sleep_ms(duration)


def button_wake() -> str:
    """Which button woke the board: refresh, update, or an empty string."""
    try:
        reason = machine.wake_reason()
    except (AttributeError, ValueError):
        return ""  # a build without wake reasons still sleeps and checks on the count
    if reason in (getattr(machine, "PIN_WAKE", None), getattr(machine, "EXT0_WAKE", None)):
        return "refresh"
    if reason == getattr(machine, "EXT1_WAKE", None):
        return "update"
    return ""


def feed_watchdog() -> None:
    """Feed the watchdog boot.py arms during a firmware trial, over long
    network waits. Outside a trial nothing is armed, and feeding would be
    pointless."""
    global _WATCHDOG
    if _WATCHDOG is None:
        if not there("main.py.bak"):
            return
        _WATCHDOG = machine.WDT(timeout=WATCHDOG_TIMEOUT_MS)
    _WATCHDOG.feed()


def wifi_hint() -> str:
    """The network that connected last time, tried first if still configured."""
    try:
        with open(WIFI_HINT) as file:
            return file.read()
    except OSError:
        return ""


def connect() -> None:
    hint = wifi_hint()
    wlan = network.WLAN(network.STA_IF)
    wlan.active(True)
    # The remembered network goes first; the rest keep their configured order.
    for ssid, password in sorted(WIFI_NETWORKS, key=lambda pair: pair[0] != hint):
        print("wifi: trying", ssid)
        wlan.connect(ssid, password)
        for _ in range(30):
            feed_watchdog()
            if wlan.isconnected():
                print("wifi: joined", ssid)
                if ssid != hint:
                    with open(WIFI_HINT, "w") as file:
                        file.write(ssid)
                blink((SHORT, LONG, SHORT))
                return
            time.sleep(1)
        wlan.disconnect()
    blink((SHORT,) * 5)
    raise Problem(
        "Cannot join any Wi-Fi network: " + ", ".join(ssid for ssid, _ in WIFI_NETWORKS) + "."
    )


def disconnect() -> None:
    network.WLAN(network.STA_IF).active(False)


def battery() -> float:
    """Battery voltage, averaged through the gated divider and corrected for
    it. A failed read must never stop a wake, so it returns 0.0: unknown."""
    try:
        enable = machine.Pin(ADC_EN, machine.Pin.OUT, value=0)
        adc = machine.ADC(machine.Pin(BAT_ADC))
        adc.atten(machine.ADC.ATTN_11DB)
        enable.value(1)
        try:
            time.sleep_ms(10)
            microvolts = sum(adc.read_uv() for _ in range(5))
        finally:
            enable.value(0)
    except Exception as error:
        print("battery: read failed:", error)
        return 0.0
    return microvolts / 5 / 1_000_000 * BAT_RATIO


def firmware_hash() -> str:
    """A CRC32 of the running program, to tell firmware versions apart."""
    try:
        with open("main.py", "rb") as file:
            return f"{binascii.crc32(file.read()) & 0xFFFFFFFF:08x}"
    except OSError:
        return ""


def status(volts: float, state: dict) -> str:
    """This wake's health as a query string: the frame's access log is the
    telemetry, the frame parses nothing."""
    parts = []
    if volts:
        parts.append(f"battery={volts:.2f}")
    parts.append(f"firmware={firmware_hash()}")
    if OTA_ENABLED:
        parts.append(f"wakes_since_firmware_check={state['wakes_since_firmware_check']}")
    parts.append(f"wakes_since_redraw={state['wakes_since_redraw']}")
    # Zero after a power loss, which RTC memory does not survive.
    if state["last_wake_duration_ms"]:
        parts.append(f"last_wake_duration_ms={state['last_wake_duration_ms']}")
    if state["last_refresh_result"]:
        parts.append(f"last_refresh_result={state['last_refresh_result']}")
        parts.append(f"last_refresh_duration_ms={state['last_refresh_duration_ms']}")
    return "&".join(parts)


def there(name: str) -> bool:
    try:
        os.stat(name)
        return True
    except OSError:
        return False


def installed_etag() -> str:
    """What the running program believes is on the frame, kept in flash rather
    than RTC memory: a power cut during a trial must not lose it, or the
    rejected version would be fetched all over again."""
    try:
        with open("main.etag") as file:
            return file.read()
    except OSError:
        return ""


def firmware_target(path: str):
    """Split a FIRMWARE URL into (host, port, tls, path); a bare path is
    served by the frame's own host."""
    if "://" not in path:
        return FRAME_HOST, FRAME_PORT, FRAME_TLS, path
    tls = path.startswith("https://")
    hostpart, _, location = path.partition("://")[2].partition("/")
    host, _, port = hostpart.partition(":")
    return host, int(port) if port else (443 if tls else 80), tls, "/" + location


def read_exactly(sock, buffer) -> None:
    view = memoryview(buffer)
    got = 0
    while got < len(buffer):
        feed_watchdog()
        count = sock.readinto(view[got:])
        if not count:
            raise OSError("connection closed early")
        got += count


def _get(path: str, etag: str, target=None):
    """One GET to the frame, headers consumed. `target` is an optional
    (host, port, tls) triple for a request that goes to another host than the
    frame's page. Returns (sock, status, etag, content_length) - the socket
    still open, closed by the caller in its own finally."""
    host, port, tls = target or (FRAME_HOST, FRAME_PORT, FRAME_TLS)
    address = socket.getaddrinfo(host, port)[0][-1]
    sock = socket.socket()
    sock.settimeout(30)
    try:
        sock.connect(address)
        if tls:
            # server_hostname carries the SNI the frame's certificate needs.
            sock = ssl.wrap_socket(sock, server_hostname=host)
        request = f"GET {path} HTTP/1.0\r\nHost: {host}\r\n"
        if etag:
            request += f"If-None-Match: {etag}\r\n"
        sock.write((request + "\r\n").encode())
        status = int(sock.readline().split()[1])
        served = ""
        length = None
        while (line := sock.readline()) not in (b"\r\n", b""):
            name, _, value = line.decode().partition(":")
            name = name.strip().lower()
            value = value.strip()
            if name == "etag":
                served = value
            elif name == "content-length":
                length = int(value)
        return sock, status, served, length
    except Exception:
        sock.close()
        raise


def fetch(etag: str, query: str):
    """Returns (page, poll): page is None when the frame still has the one
    drawn, and poll is None with it, since a page the frame revalidates
    carries the same poll as the one on the glass."""
    sock, status, new_etag, _length = _get(f"/frame.e6?{query}", etag)
    try:
        if status == 304:
            # Unchanged: the frame has nothing to send and the glass keeps its birds.
            print("page: unchanged")
            return None, None
        if status == 404:
            raise Problem(
                'The frame is not serving this panel. Enable "External e-ink '
                'panel" on its admin page, under the "Frame" tab, and set '
                f'"External panel size" to {LAYOUT.name}.',
                lasting=True,
            )
        if status == 503:
            raise Problem("The frame has not drawn a page yet.")
        if status != 200:
            raise Problem(f"The frame answered {status}.")

        # The header declares the poll, format, dimensions, payload length and CRC.
        header = bytearray(struct.calcsize(HEADER))
        read_exactly(sock, header)
        magic, version, encoding, poll, width, height, length, crc = struct.unpack(HEADER, header)

        if (magic, version, encoding) != (b"E6F1", 1, 1):
            raise Problem(
                "The frame sends a page this program cannot read.",
                lasting=True,
            )

        # A page for another panel cannot be resized, only refused.
        if (width, height, length) != (WIDTH, HEIGHT, WIDTH * HEIGHT // 2):
            raise Problem(
                f"The frame lays its page out for a {width}x{height} panel, "
                f"this one is {WIDTH}x{HEIGHT}. Is another panel connected "
                "to the frame?",
                lasting=True,
            )

        pixels = bytearray(length)
        read_exactly(sock, pixels)

        # Damaged pixels would smear across an e-ink panel for days; check first.
        if binascii.crc32(pixels) != crc:
            raise Problem("The page arrived damaged.")

        return (pixels, new_etag), poll
    finally:
        sock.close()


def clock_valid() -> bool:
    """True when the RTC looks synced rather than stuck at the 2000 epoch."""
    return time.gmtime()[0] >= MIN_VALID_YEAR


def sync_time() -> None:
    """Sync the RTC via NTP while Wi-Fi is up. Never raises: if NTP fails,
    keep whatever clock is already in the RTC."""
    try:
        import ntptime

        ntptime.host = NTP_HOST
        if hasattr(ntptime, "timeout"):
            ntptime.timeout = 5
        feed_watchdog()
        ntptime.settime()
        year, month, day, hour, minute, second, _, _ = time.gmtime()
        print(f"time: synced {year:04d}-{month:02d}-{day:02d} {hour:02d}:{minute:02d}:{second:02d} UTC")
    except Exception as error:
        print("time: NTP sync failed:", error)


def _nth_sunday(year: int, month: int, n: int) -> int:
    """Day of month (1-31) for the n-th Sunday of (year, month)."""
    # weekday: 0=Monday .. 6=Sunday
    first_wday = time.gmtime(time.mktime((year, month, 1, 0, 0, 0, 0, 0)))[6]
    return 1 + (6 - first_wday) % 7 + (n - 1) * 7


def _is_us_dst(utc_ts: int, std_offset_s: int) -> bool:
    """True when US Daylight Saving Time applies at utc_ts (UTC epoch seconds):
    2nd Sunday in March at 02:00 standard time until 1st Sunday in November at
    02:00 daylight time (01:00 standard time)."""
    year = time.gmtime(utc_ts)[0]
    start_day = _nth_sunday(year, 3, 2)
    end_day = _nth_sunday(year, 11, 1)
    start_utc = time.mktime((year, 3, start_day, 2, 0, 0, 0, 0)) - std_offset_s
    end_utc = time.mktime((year, 11, end_day, 1, 0, 0, 0, 0)) - std_offset_s
    return start_utc <= utc_ts < end_utc


def utc_offset_seconds(utc_ts: int) -> int:
    """Local offset from UTC in seconds at utc_ts, applying DST_RULE if set."""
    std_offset_s = int(UTC_OFFSET_HOURS * 3600)
    if DST_RULE == "US" and _is_us_dst(utc_ts, std_offset_s):
        return std_offset_s + 3600
    return std_offset_s


def seconds_until_daily(target_hour: int, target_minute: int) -> int:
    """Seconds from now until the next occurrence of target_hour:target_minute
    in local time (applying UTC_OFFSET_HOURS and DST_RULE), skipping a slot
    closer than MIN_SLEEP_MINUTES so early RTC drift cannot cause a second wake."""
    now_utc = int(time.time())
    std_offset_s = int(UTC_OFFSET_HOURS * 3600)
    now_local = time.gmtime(now_utc + utc_offset_seconds(now_utc))
    base_date_utc = time.mktime((now_local[0], now_local[1], now_local[2], 0, 0, 0, 0, 0))
    target_s = target_hour * 3600 + target_minute * 60
    min_wait_s = MIN_SLEEP_MINUTES * 60
    for day_offset in (0, 1, 2):
        utc_std = base_date_utc + day_offset * 86_400 + target_s - std_offset_s
        utc_dst = utc_std - 3600
        candidate = utc_dst if DST_RULE == "US" and _is_us_dst(utc_dst, std_offset_s) else utc_std
        wait_s = candidate - now_utc
        if wait_s >= min_wait_s:
            return wait_s
    return 86_400


def next_sleep_seconds(state: dict, retry: bool = False) -> int:
    """Seconds to sleep: until DAILY_UPDATE_TIME when configured and the clock
    is valid (unless a transient failure should retry sooner), otherwise the
    frame's poll interval."""
    if DAILY_UPDATE_TIME is not None:
        if not retry and clock_valid():
            return seconds_until_daily(*DAILY_UPDATE_TIME)
        return MIN_SLEEP_MINUTES * 60
    return max(state["poll"], MIN_SLEEP_MINUTES) * 60


def download(etag: str, query: str, refresh: bool = False):
    try:
        connect()
        if DAILY_UPDATE_TIME is not None:
            sync_time()
        # A forced refresh asks for the body even when our ETag still matches.
        return fetch("" if refresh else etag, query)
    except Problem:
        raise
    except Exception as error:
        raise Problem(f"Cannot reach the frame at {FRAME_HOST}:{FRAME_PORT} ({error}).") from error
    finally:
        # Wi-Fi is only needed for fetching; keep it off while the panel refreshes.
        disconnect()


def firmware():
    """Returns (source, etag) for the panel's program, or None while it is
    unchanged - or while a frame that predates the route answers 404, which is
    not a failure, only nothing new."""
    installed = installed_etag()
    host, port, tls, path = firmware_target(FIRMWARE)
    sock, status, served, length = _get(path, installed, (host, port, tls))
    try:
        if status in (304, 404):
            return None
        if status != 200:
            raise Problem(f"The frame answered {status} for {FIRMWARE}.")
        if served == "":
            # Without an ETag there is nothing to revalidate against, so every
            # check would download and install the program again. Say so
            # instead of silently rebooting the panel once an interval.
            raise Problem(f"The frame sent {FIRMWARE} without an ETag.")
        if length is None:
            raise Problem("The frame did not send the program's length.")
        if length <= 0 or length > MAX_FIRMWARE_BYTES:
            raise Problem(f"The frame sent an implausible program length ({length}).")
        if served != installed:
            print("ota: new version", served)
            blink((SHORT,))
        source = bytearray(length)
        read_exactly(sock, source)
        return bytes(source), served
    finally:
        sock.close()


def download_firmware():
    try:
        connect()
        return firmware()
    except Problem:
        raise
    except Exception as error:
        raise Problem(f"Cannot reach the frame at {FRAME_HOST}:{FRAME_PORT} ({error}).") from error
    finally:
        disconnect()


def update(state: dict, asked: bool):
    """Check the frame for a new program when the count runs out or the button
    asks. Returns (state, problem): the problem is None when the check was
    skipped or passed, and the failure the panel may want to say when it did
    not. On a new version this never returns: the board restarts onto it, and
    boot.py rolls it back if it fails its trial."""
    if not OTA_ENABLED:
        return state, None
    if not asked and state["wakes_since_firmware_check"] < OTA_EVERY_N_RUNS:
        return state, None
    if there("main.py.bak"):
        # A trial is still unconfirmed; installing now would overwrite the way
        # back with the program being trialled.
        return state, None
    print("ota: checking", FIRMWARE)
    try:
        answer = download_firmware()
    except Problem as problem:
        # The counter goes back to zero: a failed check waits a full interval
        # for the next one instead of retrying on every wake.
        return dict(
            state, wakes_since_firmware_check=0, ota_failures=state["ota_failures"] + 1
        ), problem
    if answer is None:
        print("ota: up to date")
        return dict(state, wakes_since_firmware_check=0, ota_failures=0), None
    source, served = answer
    print("ota: installing", served)
    try:
        compile(source, "main.py", "exec")
    except SyntaxError:
        # Never rename a program that cannot load; say so once the streak says.
        return dict(state, ota_failures=state["ota_failures"] + 1), Problem(
            "The frame sends a program this panel cannot load."
        )
    # Stage atomically: boot.py must never see a half-written program.
    with open("main.py.tmp", "wb") as file:
        file.write(source)
        file.flush()
    try:
        os.remove("main.py.new")
    except OSError:
        pass
    os.rename("main.py.tmp", "main.py.new")
    # Record what was installed before restarting, in flash so a power cut
    # cannot lose it, and after staging so a cut here only costs one refetch.
    with open("main.etag.tmp", "w") as file:
        file.write(served)
        file.flush()
    try:
        os.remove("main.etag")
    except OSError:
        pass
    os.rename("main.etag.tmp", "main.etag")
    blink((SHORT,) * 5)
    machine.reset()


def wrap(text: str, width: int) -> list:
    lines, line = [], ""
    for word in text.split():
        if line and len(line) + 1 + len(word) > width:
            lines.append(line)
            line = word
        else:
            line = f"{line} {word}" if line else word
    return lines + [line]


def notice(message: str) -> bytearray:
    """A page, packed like /frame.e6's, saying `message` the glass's own way up."""
    pixels = bytearray(WIDTH * HEIGHT // 2)
    count = len(LAYOUT.cs)
    part = len(pixels) // count
    view = memoryview(pixels)
    # GS4_HMSB framebuffers view this payload, one packed 4-bit part per controller.
    parts = [
        framebuf.FrameBuffer(
            view[i * part : (i + 1) * part], WIDTH // count, HEIGHT, framebuf.GS4_HMSB
        )
        for i in range(count)
    ]
    for glass in parts:
        glass.fill(WHITE)

    scale, margin = LAYOUT.scale, LAYOUT.margin
    glyph = framebuf.FrameBuffer(bytearray(8), 8, 8, framebuf.MONO_HLSB)
    # Rasterize one built-in 8x8 glyph at a time; scale enlarges its set pixels below.
    across = WIDTH - 2 * margin

    for row, line in enumerate(wrap(f"Fugleramme: {message}", across // (8 * scale))):
        for col, char in enumerate(line):
            glyph.fill(0)
            glyph.text(char, 0, 0, 1)
            for gy in range(8):
                for gx in range(8):
                    if not glyph.pixel(gx, gy):
                        continue
                    x = margin + (col * 8 + gx) * scale
                    y = margin + (row * 10 + gy) * scale
                    # Every part gets each box; FrameBuffer clips to its own bounds.
                    for i, glass in enumerate(parts):
                        glass.fill_rect(x - i * WIDTH // count, y, scale, scale, BLACK)
    return pixels


class Panel:
    """Robust lifecycle.

    An energised panel must never see a short power interruption: refreshes
    after one have failed here, though the mechanism is not established. GPIO43
    (the panel's load switch) is UART0 TX: the ROM dirty-powers the panel at
    every boot, and this class takes such a panel over without touching its
    supply. The reset and extra init steps recover it in practice. They were
    added together and not bisected.
    """

    def __init__(self):
        # Release the hold off() left through the previous deep sleep.
        for num in (RST, DC) + LAYOUT.cs + (SCK, MOSI):
            machine.Pin(num, hold=False)
        # Drive the load switch high without releasing it first. A brief cut
        # of an energised panel has broken refreshes here.
        self.power = machine.Pin(POWER, machine.Pin.OUT, value=1)
        self.spi = machine.SPI(
            1,
            baudrate=10_000_000,
            polarity=0,
            phase=0,
            sck=machine.Pin(SCK),
            mosi=machine.Pin(MOSI),
        )
        self.cs = tuple(
            (1 << i, machine.Pin(num, machine.Pin.OUT, value=1)) for i, num in enumerate(LAYOUT.cs)
        )
        self.dc = machine.Pin(DC, machine.Pin.OUT, value=0)
        self.rst = machine.Pin(RST, machine.Pin.OUT, value=1)
        self.busy = machine.Pin(BUSY, machine.Pin.IN)

    def command(self, target: int, command: int, data=b"") -> None:
        # Shared SPI carries commands and data; CS selects controllers and DC distinguishes the two.
        chips = [pin for chip, pin in self.cs if target & chip]
        for pin in chips:
            pin.value(0)
        self.dc.value(0)
        self.spi.write(bytes([command]))
        if data:
            self.dc.value(1)
            self.spi.write(data)
        for pin in chips:
            pin.value(1)
        self.dc.value(0)

    def command_rows(self, target: int, command: int, data) -> None:
        """Send a DTM in row-sized chunks, unlike the Seeed driver."""
        chips = [pin for chip, pin in self.cs if target & chip]
        for pin in chips:
            pin.value(0)
        self.dc.value(0)
        self.spi.write(bytes([command]))
        self.dc.value(1)
        view = memoryview(data)
        # 64 rows of one controller's part, e.g. 300 bytes each on the 13.3".
        stride = (WIDTH // 2 // len(self.cs)) * 64
        for offset in range(0, len(view), stride):
            self.spi.write(view[offset : offset + stride])
            time.sleep_ms(1)
        for pin in chips:
            pin.value(1)
        self.dc.value(0)

    def wait(self, seconds: int = 5) -> None:
        # The controller takes a moment to pull BUSY low after a command; ready is high.
        time.sleep_ms(10)
        started = time.ticks_ms()
        # ticks_diff handles wraparound of MicroPython's tick counter.
        deadline = time.ticks_add(started, seconds * 1000)
        while True:
            if self.busy.value():
                return
            if time.ticks_diff(deadline, time.ticks_ms()) < 0:
                raise OSError("panel stayed busy")
            time.sleep_ms(50)

    def on(self) -> None:
        # POWER is already high; give it the settle a cold power-on got.
        time.sleep_ms(100)
        low, high = LAYOUT.reset
        self.rst.value(0)
        time.sleep_ms(low)
        self.rst.value(1)
        time.sleep_ms(high)
        if LAYOUT.ready_after_reset:
            self.wait(5)
        for target, command, data in LAYOUT.init:
            self.command(target, command, data)
            time.sleep_ms(10)
        # PON before any pixel data, unlike Seeed's T133A01 driver. One of the
        # changes not tested in isolation.
        self.command(BOTH, 0x04)
        self.wait(5)
        time.sleep_ms(30)

    def refresh(self) -> None:
        """Run DRF and follow BUSY through a real refresh, not just its edges."""
        started = time.ticks_ms()
        while self.busy.value():
            if time.ticks_diff(time.ticks_ms(), started) >= REFRESH_START_MS:
                raise RefreshProblem("panel did not start refreshing", "no_start")
            time.sleep_ms(2)

        busy_since = time.ticks_ms()
        while not self.busy.value():
            now = time.ticks_ms()
            if time.ticks_diff(now, busy_since) >= REFRESH_TIMEOUT_MS:
                raise RefreshProblem("panel stayed busy", "stuck_busy")
            time.sleep_ms(5)

        busy_ms = time.ticks_diff(time.ticks_ms(), busy_since)
        if busy_ms < REFRESH_MIN_BUSY_MS:
            raise RefreshProblem(f"panel released BUSY after only {busy_ms} ms", "short_busy")

    def draw(self, pixels) -> None:
        part = len(pixels) // len(self.cs)
        view = memoryview(pixels)
        for i, (target, _) in enumerate(self.cs):
            chunk = view[i * part : (i + 1) * part]
            if LAYOUT.ccset is not None:
                self.command(BOTH, 0xE0, LAYOUT.ccset)
                self.wait(5)
                time.sleep_ms(10)
            self.command_rows(target, 0x10, chunk)
        time.sleep_ms(30)
        self.command(BOTH, 0x12, LAYOUT.drf)
        self.refresh()

    def off(self) -> None:
        """Clean shutdown: POF, cut power, then hold the outputs at 0 V through
        deep sleep so the idle panel drains instead of being back-fed (GPIO44/CS0
        carries a UART pull-up). BUSY is the panel's output, so it stays an
        input."""
        # A hung controller may never release BUSY, but the power cut and pin
        # hold must still happen.
        try:
            self.command(BOTH, 0x02, b"\x00")
            self.wait(5)
            time.sleep_ms(100)
        finally:
            self.power.value(0)
            # Not every build offers deinit; a failed one leaves the pins to the hold below.
            try:
                self.spi.deinit()
            except (AttributeError, OSError):
                pass
            for num in (RST, DC) + LAYOUT.cs + (SCK, MOSI):
                machine.Pin(num, machine.Pin.OUT, value=0, hold=True)
            machine.Pin(BUSY, machine.Pin.IN)
            # MicroPython 1.24+ leaves this out on chips that hold single pins
            # through deep sleep, the ESP32-S3 among them: hold=True above does
            # it there. Calling it anyway raised after every draw, so the new
            # ETag was never saved and every wake redrew the same page.
            hold = getattr(esp32, "gpio_deep_sleep_hold", None)
            if hold is not None:
                hold(True)


def show(pixels) -> None:
    """One attempt only: a refresh that fails from the partial-charge window
    cannot be retried with a short power cycle; the next wake's takeover
    recovers the panel instead."""
    global LAST_REFRESH
    started = time.ticks_ms()
    result = "io_error"
    # LED held on while the panel refreshes (~30 s): do not press anything,
    # and do not unplug, until it goes out.
    panel = Panel()
    led = machine.Pin(LED, machine.Pin.OUT, value=0)
    try:
        panel.on()
        panel.draw(pixels)
        result = "ok"
    except OSError as error:
        result = getattr(error, "code", result)
        print("panel: refresh failed:", error)
        led.value(1)
        blink((SHORT,) * 3)  # three short blinks: the refresh failed
        raise
    finally:
        LAST_REFRESH = (result, time.ticks_diff(time.ticks_ms(), started))
        # The page is on the glass by now: no shutdown error may cost the
        # caller the ETag, poll and trial confirmation it saves after this.
        try:
            panel.off()
        except Exception as error:
            print("panel: shutdown failed:", error)
        led.value(1)


def load(rtc) -> dict:
    """Load the ETag, last notice text, failure count and poll from RTC memory
    across deep-sleep wakes."""
    try:
        return dict(FRESH, **json.loads(bytes(rtc.memory()).decode()))
    except ValueError:
        return FRESH  # a cold start leaves the memory empty


def main(wake: str) -> int:
    """One wake: fetch, draw when the page moved, and return the seconds to sleep."""
    refresh = wake == "refresh"
    # Button 2 asks for an immediate update check; button 1 only repaints.
    asked = wake == "update"
    rtc = machine.RTC()
    state = load(rtc)
    volts = battery()
    print("battery:", round(volts, 2), "V")
    # A resting cell creeps back above LOW_BATTERY: once the request to charge
    # is up, only a real charge lifts it.
    asked_to_charge = state["shown"].startswith(LOW_BATTERY_MESSAGE)
    low = NO_BATTERY <= volts < LOW_BATTERY + (RECHARGED if asked_to_charge else 0)
    if volts >= FULL_BATTERY or state["charged_at"] is None:
        # Until a full charge is seen, count from the cold start: RTC time and
        # memory survive deep sleep, not a power loss.
        state = dict(state, charged_at=time.time(), wakes_since_charge=0)
    state = dict(
        state,
        wakes_since_redraw=state["wakes_since_redraw"] + 1,
        wakes_since_charge=state["wakes_since_charge"] + 1,
    )
    if OTA_ENABLED:
        state = dict(state, wakes_since_firmware_check=state["wakes_since_firmware_check"] + 1)
    if state["last_refresh_result"] not in ("", "ok"):
        # The last refresh failed, so the glass does not necessarily hold this
        # page. Force the body fetch even if its ETag still matches.
        state = dict(state, etag="")
    rtc.memory(json.dumps(state).encode())
    state, problem = update(state, asked)
    if problem is not None and state["ota_failures"] >= NOTICE_AFTER and not low:
        # An update that keeps failing is worth the glass saying so. It never
        # costs this wake's page, though: the page below is still fetched and
        # drawn, and when it moves it replaces the notice.
        message = f"The panel's program update keeps failing. ({problem})"
        print("fugleramme:", message)
        if message != state["shown"]:
            show(notice(message))
            state = dict(state, shown=message, wakes_since_redraw=0)
        rtc.memory(json.dumps(state).encode())
    # A notice is not the page: ask for the body even when the saved page ETag
    # still matches, so the next good wake replaces the notice. When low, the
    # page is still requested, so the log follows the cell as it drains, but
    # never drawn, so the saved ETag spares the body.
    etag = state["etag"] if low or not state["shown"] else ""
    retry = False
    try:
        page, poll = download(etag, status(volts, state), refresh)
    except Problem as problem:
        failures = state["failures"] + 1
        retry = not problem.lasting and failures < NOTICE_AFTER
        message = str(problem)
        print("fugleramme:", message)
        # Below LOW_BATTERY the request to charge stays on the glass instead.
        if not low and message != state["shown"] and (problem.lasting or failures >= NOTICE_AFTER):
            # Show lasting errors at once, but wait for repeated transient failures.
            # The message check avoids redrawing the same notice.
            show(notice(message))

            # No ETag: the next page that arrives replaces the notice. The poll is
            # the frame's, not the page's, so it outlives the reset.
            state = dict(state, etag="", shown=message, wakes_since_redraw=0)
        state = dict(state, failures=failures)
    else:
        if poll is not None:
            state = dict(state, poll=poll)
        # Below LOW_BATTERY the page would replace the request to charge, and
        # the glass must keep that once the battery is flat.
        if page is not None and not low:
            pixels, etag = page
            show(pixels)
            print("page: drawn")
            state = dict(state, etag=etag, shown="", wakes_since_redraw=0)
        # This wake reached the frame without a problem, which is the trial's
        # confirmation: boot.py keeps main.py.bak exactly until it sees this.
        try:
            os.remove("main.py.bak")
        except OSError:
            pass
        state = dict(state, failures=0)
    # If NTP synced the clock after charged_at was recorded at the 2000 epoch,
    # rebase charged_at so the low-battery notice doesn't report ~9000 days.
    if clock_valid() and time.gmtime(state["charged_at"])[0] < MIN_VALID_YEAR:
        state = dict(state, charged_at=time.time())
    if low and not asked_to_charge:
        # Drawn after the request, so the voltage is logged even if this fails.
        days = (time.time() - state["charged_at"]) // 86_400
        message = (
            f"{LOW_BATTERY_MESSAGE} It ran {days} days and "
            f"{state['wakes_since_charge']} wakes on this charge."
        )
        print("fugleramme:", message)
        show(notice(message))
        state = dict(state, shown=message, wakes_since_redraw=0)
    rtc.memory(json.dumps(state).encode())
    return next_sleep_seconds(state, retry=retry)


# Immediate feedback on why the board woke, before anything slow happens:
#   1 long  = button 1 (refetch and redraw)
#   2 long  = button 2 (firmware update check, when OTA is on)
#   1 short = timer wake, reset or power-on
_wake = button_wake()
blink({"refresh": (LONG,), "update": (LONG, LONG)}.get(_wake, (SHORT,)))

try:
    seconds = main(_wake)
except Exception as error:
    print("fugleramme:", error)
    seconds = MIN_SLEEP_MINUTES * 60

# Record this wake's work for the next wake to report.
_rtc = machine.RTC()
_result, _duration = LAST_REFRESH or ("", 0)
_rtc.memory(
    json.dumps(
        dict(
            load(_rtc),
            last_wake_duration_ms=time.ticks_diff(time.ticks_ms(), RUN_STARTED_MS),
            last_refresh_result=_result,
            last_refresh_duration_ms=_duration,
        )
    ).encode()
)

print(f"sleep: {seconds} s ({seconds / 60:.1f} min)")

# DAILY_UPDATE_TIME (if set) or the frame's poll decides the sleep; the minimum
# is the floor under it. Button 1 forces a fresh page, button 2 asks for an
# update check at once when OTA is on; EXT0 and EXT1 keep them distinguishable
# on the next wake. A board that fails to arm the buttons must still sleep:
# awake, it drains the battery.
try:
    for pin in (BUTTON_REFRESH, BUTTON_NEXT):
        machine.Pin(pin, machine.Pin.IN, machine.Pin.PULL_UP)
    esp32.wake_on_ext0(machine.Pin(BUTTON_REFRESH), 0)
    esp32.wake_on_ext1((machine.Pin(BUTTON_NEXT),), 0)
except Exception as error:
    print("fugleramme: button wake not armed:", error)
machine.deepsleep(seconds * 1000)
