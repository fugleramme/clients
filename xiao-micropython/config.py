# Wi-Fi networks to join, in the order they should be tried: the first one
# that connects wins. Add one by appending an (ssid, password) pair.
WIFI_NETWORKS = (("your-network", "your-password"),)
# The network that connected last time, tried first on the next wake.
WIFI_HINT = "wifi"

# Change to your Fugleramme setup
FRAME_HOST = "fugleramme.local"
FRAME_PORT = 8080
# The frame is served over TLS on 443; set True for HTTPS on another port.
# Note: we don't enable host validation, just encryption to avoid having to store a certificate store
FRAME_TLS = FRAME_PORT == 443

# Set FIRMWARE to a URL serving the panel's latest program to enable OTA
# updates. The URL must return the file directly, with no authentication or
# redirect, for example the raw main.py from the main branch on GitHub:
# https://raw.githubusercontent.com/fugleramme/clients/main/xiao-micropython/main.py
# None disables OTA.
FIRMWARE = None

# The minimum sleep duration between two polls (and retry delay on transient errors)
MIN_SLEEP_MINUTES = 5

# Optional daily wake time as (hour, minute) in 24-hour local time, using
# UTC_OFFSET_HOURS and DST_RULE below. Set to None to follow the frame's
# "Panel refresh" interval instead.
DAILY_UPDATE_TIME = (23, 30)
# Standard-time offset from UTC in hours (e.g. -8 for US Pacific / PST,
# -5 for US Eastern / EST, 0 for UTC, 5.5 for IST).
UTC_OFFSET_HOURS = -8
# Daylight saving rule: "US" for US DST (2nd Sunday in March to 1st Sunday in
# November), or None for a fixed UTC offset year-round.
DST_RULE = "US"
# NTP server used to sync the clock when DAILY_UPDATE_TIME is set.
NTP_HOST = "pool.ntp.org"

# Failed wakes in a row before an unreachable frame is worth a refresh.
NOTICE_AFTER = 3

# The battery voltage below which the panel asks to be charged, once, and
# stops drawing pages so the request stays on the glass. The board reads the
# raw cell, so a one-cell LiPo is full around 4.2 V and a USB-powered board
# sits near 4.0 V.
LOW_BATTERY = 3.6

# The panel's size picks its driver: 1200, 1600 for the 13.3" on a XIAO
# EE02, 800, 480 for the 7.3" on a XIAO EE04.
WIDTH, HEIGHT = 1200, 1600
