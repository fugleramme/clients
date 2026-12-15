# Hacking on the bird watcher

Notes for the agent or developer who changes the ESP32 sketch or the
Pi setup. The user-facing picture is in `README.md` next to this.

## Toolchain

- `arduino-cli`, no Arduino IDE, no PlatformIO. The sketch is a plain
  `.ino` project and compiles as one.
- Verified combination: core `esp32:esp32@3.3.12`,
  `GFX Library for Arduino@1.7.0`, `PNGdec@1.1.6`. An older reference
  sketch for the same panel was tested with 3.3.10 and GFX 1.6.6 -
  if the display ever misbehaves after an update, that version gap
  is the first suspect.
- The FQBN that builds, exactly:

  ```
  esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,CDCOnBoot=default
  ```

  The option is `CDCOnBoot`, not `USBCDC` - the latter does not exist
  and arduino-cli rejects the whole FQBN.
- Port access: the account needs to be in `dialout`. In an agent or
  service session that did not inherit the group after a
  `usermod -aG dialout`, wrap commands in `sg dialout -c '...'`.
- After every upload the board keeps running the old app: the upload's
  RTS reset does not restart it. Pulse DTR/RTS with pyserial or
  power-cycle. A fresh sketch that never shows up in the serial log:
  suspect a stale `~/.cache/arduino/sketches/` build first.
- **Opening the serial port can hold the board in reset.** The CH340's
  DTR/RTS lines feed the auto-reset circuit, and *opening* the port
  (pyserial, `arduino-cli monitor`, any terminal) asserts them. Clear
  DTR but leave RTS asserted, and the ESP32 sits in reset the whole
  time the port stays open: black screen, zero output, not even the
  `ESP-ROM` banner - which looks exactly like a firmware hang or a
  dead board. Always `ser.setDTR(False)` **and** `ser.setRTS(False)`
  right after opening; to reset on purpose, pulse `setRTS(True)`,
  ~100 ms, `setRTS(False)`. Diagnostic signature: the board goes dark
  and silent *the moment the port opens* = the port holds it in reset,
  not a crash. (2026-12-15: three "hang" reports during a hardware
  test session were all this, including two that survived a power
  cycle and one that looked like a screenshot-button bug.)
- Rapid open/close cycles of the port can also knock the CH340 off the
  USB bus; if the device node vanishes on its own, suspect cable or
  port power (VBUS feeds the CH340 independently of the ESP32's state)
  before blaming the sketch.

## PNGdec, two things that will bite

- **The buffer flag is mandatory.** The stock `PNG_MAX_BUFFERED_PIXELS`
  ships at 320 and the 1152 px wide page then fails with error 2. Pass
  `-DPNG_MAX_BUFFERED_PIXELS=9218` (= `((1152*4 + 1)*2)`) as a compiler
  flag on every build - `--build-property
  "compiler.cpp.extra_flags=-DPNG_MAX_BUFFERED_PIXELS=9218"` for
  arduino-cli (the README commands and the CI workflow do this).
  `SystemTools::preCheck` prints the required value when it is wrong.
  Never patch the installed library copy instead.
- **`getLineAsRGB565` must get `0x0FFFFFFF` as the background
  parameter.** `0xFFFFFFFF` makes PNGdec 1.1.6 crash (Guru Meditation)
  on certain RGBA PNGs. The comment in `drawPngLine` records it.
- **Vertical mapping must match the horizontal one.** The page is
  1152x720 and the panel 800x480. `drawPngLine` resamples each line
  1152 -> 800 and maps source rows with the same 800/1152 factor.
  Resampling horizontally but mapping rows 1:1 distorts the page and
  runs the bottom ~30 % off the screen - that bug shipped once, so
  never touch one axis without the other.

## Rotation: portrait collages

- The panel is a parallel RGB (DPI) display: no SPI/command interface,
  no MADCTL, therefore **no hardware rotation**. `setRotation()` only
  works because GFX Library for Arduino 1.7.0 rotates in the PSRAM
  framebuffer (`Arduino_RGB_Display` has dedicated
  `gfx_draw_bitmap_to_framebuffer_rotate_1/2/3` fast paths for
  `draw16bitRGBBitmap`, and the line/text/fill primitives are
  rotation-aware).
- `openAndDecodePNG` picks the orientation **from the PNG itself**:
  `height > width` -> `setRotation(PORTRAIT_ROTATION)` plus the portrait
  line mapping in `drawPngLine`; landscape resets to rotation 0. Square
  images (the 64x64 button icon) leave the rotation untouched - do not
  "simplify" that away, or a button press in portrait mode would reset
  the rotation under the running collage. A fugleramme mode switch is
  picked up on the next 200 fetch; a 304 cannot change the orientation.
- `PORTRAIT_ROTATION` lives at the top of `DisplayManager.h`. Rotation 1
  puts the image top edge on the board's **physical right** edge: the
  page reads upright with the **physical left edge at the bottom**, so
  use 1 when the USB-C connector is on the left edge (with the landscape
  image upright), 3 when it is on the right. Upside-down picture? Flip
  1 <-> 3. Owner picked 1 on 2026-12-12, pending board check.
- Portrait mapping mirrors the landscape rule: long side (1152) -> panel
  long side (800) on both axes, each 720 px line scales to 500 logical
  px, centred on the 480 px wide logical display (the -10 offset crops
  the page's 10 px paper margins, analogous to the landscape `y = -10`).
  `scaleLine` takes the target width as a parameter - landscape passes
  800, portrait 500.
- **readPixels stride pitfall:** the framebuffer layout is physical
  (stride 800) no matter the rotation, while callers pass logical rects.
  `readPixels` maps every pixel through the rotation transform; a naive
  `fb + y*width() + x` stride is wrong under rotation.
- The GT911 reports **physical** touch coordinates; `getTouch`
  converts them to logical (rotation 1: `x = py`, `y = 799 - px`; rotation
  3: `x = 479 - py`, `y = px`). The screenshot button occupies the **same
  physical panel pixels** in both orientations (owner's choice, FW 1.4.2):
  (700, 50) landscape logical = (50, 29) portrait logical, because
  rotation 1 maps logical (x,y) -> physical (799-y, x); visually that is
  top-left of the turned portrait page. `ImageButton`'s touch margin
  (7 px per side) grows the hit rect ~20% beyond the 70x70 button rect
  without moving the icon.

## The fetch loop

- `HTTPClient` reports a 304 as `GET()` returning 304 with
  `getSize()` -1, so the loop is `if (code == 304) return;`.
- `http.header("ETag")` is empty unless
  `http.collectHeaders({"ETag"}, 1)` runs before `begin()`.
- `http.getStream()` returns a reference; use `getStreamPtr()` for a
  pointer. `Stream::read(buf, len)` does not exist on it; use
  `NetworkClient::read(uint8_t*, size_t)`.
- The ETag lives only in RAM, so the first fetch after every boot is
  always a 200. That is deliberate: a `/collage.png` truncated by a
  power cut then heals itself on the next boot.
- **The ETag is committed only after a complete download and a successful
  draw** (`fetchCollage`, FW 1.3.0). It used to be committed with the 200
  response headers; a hiccup mid-transfer then left the new ETag in RAM
  while the screen kept the old picture, every later fetch answered 304,
  and the display stayed stale until restart (happened twice, 2026-12-11).
  The body loop also has a 20 s no-data deadline and the HTTPClient has
  connect/read timeouts, so a half-open connection cannot block `loop()`
  forever. Do not reorder: headers → download → verify length → draw →
  commit ETag.
- `loop()` logs WiFi status transitions as `[WIFI] old -> new`. The core
  auto-reconnects by itself (STAClass `_autoReconnect` defaults to true in
  core 3.3.12), so a router reboot needs no restart of the frame - watch
  for `[WIFI] connected -> connection lost` and the way back.
- `fetchCollage()` logs around every GET (`GET <url>`, `code=`,
  `gespeichert:`). A fetch once hung in complete silence and the log
  could not show where; keep those lines when refactoring.
- The ESP32-S3 is 2.4 GHz only: it must join the router's 2.4 GHz
  band, not its 5 GHz SSID.
- The Pi is found by name (`FRAME_HOST`), so the router's lease is
  important: swapping the Pi board changes the MAC and silently
  breaks it. The fix lives in the README's install steps.

## The Pi side

- fugleramme stays read-only towards BirdNET-Go: the API on `/api/v2`
  is the interface, never its database (`.agents/detector.md`).
  Anything that edits detections belongs to BirdNET-Go, and the
  deletion recipe in `README.md` is how its own API does it.
- Every write to BirdNET-Go - PATCH and DELETE alike - needs its CSRF
  token, even with no password set: GET any endpoint once with a curl
  cookie jar, then send the `csrf` cookie back with an
  `X-CSRF-Token` header carrying the same value. Without it the
  answer is a 403 with an empty body, not a 401.
- The Pi runs web-only: no Inky attached, the kiosk takes its shape
  from the Aspect/Resolution admin settings. Do not "fix" anything
  that assumes a panel.
- Credentials never belong in a commit: the real WiFi password lives
  only on the SD card's `config.ini`; the copy in `sd-card/config.ini`
  here is a placeholder.