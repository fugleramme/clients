# ESP32-8048S070

The fugleramme bird page on a small colour display, set up for a
window. The screen is an
[ESP32-8048S070](https://circuitpython.org/board/sunton_esp32_8048S070/)
(7", 800x480 colour LCD, touch, SD) - a Sunton board of the "Cheap
Yellow Display" family, also sold as ESP32-8048S070C. No Inky panel,
no MQTT, no middleman: the ESP32 pulls the page over HTTP from your
Fugleramme server. Everything server-side - fugleramme, BirdNET-Go,
the admin page - is documented upstream:
[arnegiacomo.dev/fugleramme](https://arnegiacomo.dev/fugleramme/) and
[github.com/arnegiacomo/fugleramme](https://github.com/arnegiacomo/fugleramme).

<img src="./images/esp32-8048s070-landscape.jpg" alt="The ESP32-8048S070 frame showing a collage in landscape" width="600">

*More pictures of the build (portrait orientation, board without its
frame): [`images/`](./images).*

Tested on an ESP32-8048S070 V1.3 with core `esp32:esp32@3.3.12`,
`GFX Library for Arduino@1.7.0` and `PNGdec@1.1.6`, against a
Raspberry Pi 4 running BirdNET-Go and fugleramme. Landscape and
portrait (software-rotated) orientation are both verified on the
board. Builds pass `-DPNG_MAX_BUFFERED_PIXELS=9218` as a compiler
flag - the stock PNGdec buffer is too small for the 1152 px wide page
(see the commands below).

`HACKING.md` in this folder is the build and maintenance notes
for whoever changes it.

## How it works

- The ESP32 fetches `http://<frame-host>:<port>/collage.png` every
  30 s, sending the stored ETag. A 304 means nothing changed and the
  glass keeps its picture. A 200 is written to the SD card as
  `/collage.png` - via a temp file that is renamed only when the
  transfer completed, so a failed download never truncates the
  picture - and then decoded.
- The landscape page (1152x720) is rescaled 1152 -> 800 and drawn at
  y = -10, which crops the page's 10 px paper margin top and bottom;
  a portrait page (720x1152) is detected from the PNG itself and
  shown rotated, so it reads upright on the turned board (see
  "Running it").
- During an outage the display simply keeps the last picture and
  retries forever. Nothing needs restarting after the server comes
  back. The ETag lives only in RAM, so the first fetch after a power
  cut is always a fresh page.

## Installing the ESP32

On Fugleramme's admin page, under "Web view", set "Aspect" to 16:10
and "Resolution" to 720p - the 1152x720 page this display is built
for. If the server has an e-ink panel, turn off "Lock to panel"
first. A page wider than 1200 px is not drawn: the display keeps
what it shows and the serial monitor says `could not display PNG`.

1. SD card, FAT32 - copy the files from `sd-card/` here in this repo:
   - `config.ini`, filled in with your `WIFI_SSID`, `WIFI_PASS`,
     `FRAME_HOST` (name or address of your Fugleramme server) and
     `FRAME_PORT` (8080). The copy in this repo has placeholders. The
     card is the config source; the sketch reads it at every boot.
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
   DTR/RTS (or power-cycle it) or it keeps running the old app. Note
   that *opening* a serial monitor can hold the board in reset the
   same way - `HACKING.md` has the details.
5. On the monitor you should see the hardware checks, the WiFi
   join, one `200` fetch and then `304`s every 30 s.
6. To update the sketch later, re-run the compile and upload
   commands of step 3 and pulse DTR/RTS (step 4); the SD card
   contents stay as they are.

## Running it

- **Switch between widescreen and portrait:** on Fugleramme's admin
  page, under "Web view", tick the "Portrait" checkbox (untick it for
  widescreen). The display handles it automatically on its next fetch
  (within 30 s): the 720x1152 page is shown rotated, upright when the
  board is turned so the USB-C edge is at the bottom. Both
  orientations are verified on the board.
- **Take a screenshot:** tap the touch button on the display -
  top-right in widescreen, the same physical spot on the board in
  portrait (visually top-left of the turned page). The icon flashes
  and the current collage is copied to the SD card as
  `/collage_NNNN.png`; the latest 50 are kept.

## Troubleshooting

- No picture at all: check the serial monitor first - the hardware
  checks and the `[FRAME]` fetch lines say whether the board booted,
  joined WiFi and reached the server. The WiFi must be the 2.4 GHz
  band (the ESP32-S3 is 2.4 GHz only).
- `no SD-Card - use default` on the display: the card is missing,
  not FAT32, or `config.ini` is unreadable.
- Everything else - the build traps, the rotation and touch mapping,
  the fetch-loop logging - is in `HACKING.md`.
