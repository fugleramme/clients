# ESP32-8048S070

The fugleramme bird page on a small colour display, set up for a
window. A Raspberry Pi 4 (4 GB) runs BirdNET-Go and fugleramme; the
only screen is an [ESP32-8048S070](https://circuitpython.org/board/sunton_esp32_8048S070/)
(7", 800x480 colour LCD, touch, SD) next to the window - a Sunton
board of the "Cheap Yellow Display" family, also sold as
ESP32-8048S070C. No Inky panel, no MQTT, no middleman: the ESP32
pulls the page over HTTP.

Tested on an ESP32-8048S070 V1.3 with core `esp32:esp32@3.3.12`,
`GFX Library for Arduino@1.7.0` and `PNGdec@1.1.6`, against a
Raspberry Pi 4 running BirdNET-Go and fugleramme. Builds pass
`-DPNG_MAX_BUFFERED_PIXELS=9218` as a compiler flag - the stock PNGdec
buffer is too small for the 1152 px wide page (see the commands below
and `HACKING.md`).

`HACKING.md` in this folder is the build and maintenance notes
for whoever changes it.

## How it works

- The Pi listens with a USB sound card (a UGreen USB 2 dongle, C-Media
  CM108) and a Primo EM272Z1 electret capsule on it. BirdNET-Go
  classifies, fugleramme renders the collage and serves it at
  `http://<pi>:8080/collage.png` - 1152x720, the kiosk's 16:10 shape
  at 720p - with ETag and 304 support.
- The ESP32 fetches that URL every 30 s, sending the stored ETag.
  A 304 means nothing changed and the glass keeps its picture. A 200
  is written to the SD card as `/collage.png` and decoded. The
  landscape page (1152x720) is rescaled 1152 -> 800 and drawn at
  y = -10, which crops the page's 10 px paper margin top and bottom;
  a portrait page (720x1152) is detected from the PNG itself and
  shown rotated, so it reads upright on the turned board (see
  "Running it").
- During an outage the display simply keeps the last picture and
  retries forever. Nothing needs restarting after the Pi comes back.
- BirdNET-Go's own UI is on the Pi at `:8090`. Detections, history
  and statistics live there, not in fugleramme.

## Installing the Pi

1. Flash Raspberry Pi OS Lite 64-bit with Raspberry Pi Imager:
   hostname `bird-watcher`, SSH enabled, Wi-Fi configured. The
   hostname matters, the ESP32 resolves the Pi by name.
2. Install fugleramme by hand:

   ```bash
   curl -fsSL https://raw.githubusercontent.com/arnegiacomo/fugleramme/main/install.sh | bash
   ```

   The prompts, in order:
   - "Do you have BirdNET-Go installed?" - 1, install it here,
     alongside the frame (the installer brings its own container).
   - Ports 8080 and 8090 - defaults, Enter.
   - "install ... ?" for each missing dependency - yes.
   - "continue installation without a USB mic?" - plug the sound
     card in before running the script; this should not appear.
   - "enable USB gadget mode?" - no, as always here.
   - "reboot now?" - yes; SPI/I2C and the group changes need it,
     and BirdNET-Go listens again on its own after the reboot.

   See the repo's `docs/install.md` for the details.
3. BirdNET-Go (`:8090`) settings:
   - Attach the mic: a fresh container starts with no audio source.
     The device's stable id comes from
     `GET /api/v2/system/audio/devices` (`stableId` field); attach
     it in BirdNET-Go's Realtime settings, or over the API with
     `PATCH /api/v2/settings/realtime` - every write to
     BirdNET-Go needs its CSRF token, recipe under "Running it".
   - Species language German (`locale: de`).
   - Location close to Kiel - latitude 54.356, longitude 10.084:
     the range filter's species list is computed from it.
4. Frame admin (`:8080`) settings that matter for this display:
   - Aspect 16:10, Resolution 720p - the 1152x720 page.
   - Names: German primary, scientific secondary.
   - Species limit around 12: the panel shows the page at 0.69x, so
     fewer, larger birds keep the labels readable.
   - The owner's look: spotlight on, layout voids, ranking rarest,
     lookback all time, label size xlarge, style classic.
5. Router: a static lease for the Pi and its name `bird-watcher`.
   The ESP32 resolves the name, so no address is ever filled into
   the sketch - if your router does not resolve LAN names, fill the
   Pi's address into `FRAME_HOST` instead.
6. Swapping the Pi board changes its MAC, and with it the lease:
   re-point the lease in the router or the display loses the Pi.

## Installing the ESP32

1. SD card, FAT32 - copy the files from `sd-card/` here in this repo:
   - `config.ini`, filled in with your `WIFI_SSID`, `WIFI_PASS`,
     `FRAME_HOST` (`bird-watcher`) and `FRAME_PORT` (8080). The copy
     in this repo has placeholders. The card is the config source;
     the sketch reads it at every boot.
   - `background.png` (optional start image) and
     `icons/screenshot2.png` for the touch button. The button copies
     the current picture to `/collage_NNNN.png` on the card, keeps
     the latest 50 and warns briefly when one is removed.
2. Workstation tooling: `arduino-cli`, core `esp32:esp32`, libraries
   `GFX Library for Arduino` and `PNGdec`. `sketch.yaml` in the sketch
   folder pins the verified versions and FQBN (arduino-cli picks it up
   automatically); the compile command below adds the one flag it
   cannot express (see its `notes`).
3. Build and flash (the board shows up as `/dev/ttyUSB0`):

   ```bash
   arduino-cli compile --build-property "compiler.cpp.extra_flags=-DPNG_MAX_BUFFERED_PIXELS=9218" --fqbn "esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,CDCOnBoot=default" esp32-8048s070-arduino
   arduino-cli upload  -p /dev/ttyUSB0 --fqbn "esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,CDCOnBoot=default" esp32-8048s070-arduino
   arduino-cli monitor -p /dev/ttyUSB0 -c 115200
   ```

4. After the upload the board does not restart by itself: pulse
   DTR/RTS (or power-cycle it) or it keeps running the old app.
5. On the monitor you should see the hardware checks, the WiFi
   join, one `200` fetch and then `304`s every 30 s.
6. To update the sketch later, re-run the compile and upload
   commands of step 3 and pulse DTR/RTS (step 4); the SD card
   contents stay as they are.

## Running it

- **Remove a false detection** (a bird played from a phone, say):
  find its id with `GET http://<pi>:8090/api/v2/detections/recent`,
  take the `csrf` cookie from any BirdNET-Go response, then
  `DELETE http://<pi>:8090/api/v2/detections/<id>` with that cookie
  and an `X-CSRF-Token` header carrying the same value. A 204 means
  it is gone, and the page drops the bird on its next render.
- **Check the Pi's health** over ssh:

  ```bash
  ssh bird-watcher
  vcgencmd measure_temp     # under ~70 C is comfortable
  vcgencmd get_throttled    # 0x0 means no throttling, no undervoltage
  ```

  birdnet-go sitting at 100 % of a core for long stretches means the
  classifier falls behind real time on the Pi 4; the fix is the
  smaller model in BirdNET-Go's settings.
- **The display needs nothing.** It retries forever, and after a
  power cut its first fetch is always a fresh page (the ETag lives
  only in its RAM).
- **Switch between widescreen and portrait:** open
  `http://bird-watcher:8080/admin` and under "Web view" tick the
  "Portrait" checkbox (untick it for widescreen). The display
  handles it automatically on its next fetch (within 30 s): the
  720x1152 page is shown rotated, upright when the board is turned
  so the USB-C edge is at the bottom.
- **Take a screenshot:** tap the touch button on the display -
  top-right in widescreen, the same physical spot on the board in
  portrait (visually top-left of the turned page). The icon flashes
  and the current collage is copied to the SD card as
  `/collage_NNNN.png`; the latest 50 are kept.