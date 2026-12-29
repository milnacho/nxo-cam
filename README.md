# NXO Glitch Cam (NGC)

A pocket camera that ruins your photos on purpose. Press the shutter and the photo comes out already glitched: saturated colors, red and blue edges knocked out of line, pixel trails melting off to one side. You pick the effects on the camera with a knob, before you shoot.

Inside there's an ESP32-S3 with a 5 MP OV5640 sensor and a 2" screen, in a 3D-printed enclosure (the body is 68 × 98 × 28 mm). Photos go to a microSD card and over to your phone by WiFi, no cables or apps needed. The parts come to about € 25.

The NGC is the first model in the NXO line, and it's made for you to build: the firmware, the enclosure and the parts list are all here. Change whatever you like and add your own effects. Take it out on the street and have fun.

![NXO Glitch Cam](case/build/render/spin.gif)

## Effects

You turn them on and mix them from the FX tab in the menu, and they stay saved when you power off.

| Row | What it does to the photo |
|---|---|
| PIXEL SORT | Sorts whole runs of pixels by brightness: the trails. `H` horizontal, `V` vertical, `EXP` is an experimental variant |
| CHROMA AB | Chromatic aberration: red shifts one way and blue the other |
| SATURATE | Saturation and contrast cranked way up |
| 8-BIT | Big blocks and only a few color levels |
| NOIR | Hard-contrast black and white (overrides SATURATE) |
| INVERT | Negative |
| INTENSITY | `LOW`, `MED` and `HIGH` are fixed. In `AUTO`, the less light there is, the harder the effect hits |

A regular photo is 1024×768. The effects work at half that resolution and then scale back up 2×, so the chunky pixels are part of the look.

With **HD** on (SET tab), the viewfinder and the photo go up to 2560×1920. If any effects are on, two files are saved: the photo with effects at 1280×960, with finer detail, and the untouched 5 MP original (`PHOTO_0001_O.JPG`). The tradeoff is a much slower viewfinder.

There's also a long exposure of 3, 5 or 10 seconds (it stacks frames and develops the average, always at 1024×768) and a timer with the same delays, counting down on the screen and on the LED for selfies.

## Usage

| Control | In the viewfinder | In the menu |
|---|---|---|
| Shutter | Takes the photo (with the timer, if it's on) | Back to the viewfinder |
| Knob, turn | Exposure (EV ±3) | Moves between tabs and rows |
| Knob, click | Opens the menu | Enters / changes the value |
| Knob, long click | — | Goes back one level |

![Menu](case/build/render/menu.gif)

- **FX**: the effects above.
- **SET**: long exposure and timer (both reset to OFF at power-on), HD and screen brightness.
- **GAL**: `VIEW PHOTOS` browses the photos on the SD card on the camera's screen; `WIFI` sends them to your phone.
- **EXIT**: back to the viewfinder.

After each photo the LED blinks twice: green if it made it to the SD card, red if it couldn't be saved.

### Getting photos onto your phone

1. Menu → **GAL** → **WIFI**. The camera starts its own network, `NXO-CAM`, and shows a QR code.
2. Scan the QR code with your phone to join, then tap the "sign in to network" notification (on iPhone it opens by itself).
3. The gallery opens: tap a photo to see it full size and swipe to get to the next one. From there you can save, rotate, edit and delete (you get 4 seconds to undo).

If that window won't let you save, or you're on a computer, open `192.168.4.1/gallery` in your browser.

The editor runs on your phone and has the same effects as the camera, plus light, contrast, color, warmth, crop and rotate. It saves a copy (`_E`) to the SD card, next to the photo. Shoot clean and break it later, or break it twice.

The network has no password: while it's on, anyone nearby can join. It shuts off by itself after 3 minutes with nobody connected.

## Building it

### Parts

| Part | Model | Price |
|---|---|---|
| Board + sensor | ESP32-S3-CAM (GOOUUU V1.3) + OV5640 | € 8.40 |
| Screen | ST7789 2" 320×240 (GMT020-06) | € 4.50 |
| Knob | EC11 encoder with push button | € 2.30 |
| Battery | LiPo 902030 500 mAh | € 3.90 |
| Charging | TP4056 USB-C | ~€ 0.50–1 |
| Shutter | M10 metal anti-vandal button | ~€ 1–2 |
| Power | SS12D00 switch | ~€ 0.10 |
| Screws and wires | 4 × M2×16 self-tapping | ~€ 1 |
| Enclosure | ~45 g of PLA | ~€ 1–1.50 |
| **Total** | | **~€ 23–25** |

Prices are what I paid (the ones marked ~ are estimates), not counting shipping or the microSD card. The firmware is set up for a board with 16 MB of flash and PSRAM.

Pins: screen `SCK 47 · SDA 45 · CS 43 · DC 14 · RST 21 · BL 44` · shutter `41` · encoder `A 1 · B 2 · SW 42`. The shutter and the encoder switch to GND (the firmware uses the internal pull-ups). The camera and the microSD slot come already wired on the board.

Power: the battery goes to `B+` / `B−` on the TP4056. `OUT+` goes through the switch to the board's `5V` pin, and `OUT−` to `GND`. There's no boost converter: the board runs straight off the battery voltage. The switch sits after the charger, so the battery charges with the camera off. My TP4056 board doesn't charge from a USB-C to USB-C cable (it has no CC resistors); a USB-A to USB-C cable works.

### Enclosure

![Exploded enclosure](case/build/render/4-exploded.png)

The STLs are in [`case/build/stl/`](case/build/stl), one per part and already oriented for printing. Each color is a separate part, so you don't need a multicolor printer. The three `usb-mount` files are the same part at three heights: use whichever one fits. It closes with the four M2 screws.

The enclosure is parametric: it comes from [`case/enclosure.py`](case/enclosure.py), which runs headless in Blender (4.1 or newer). The measurements are at the top of the file. If your screen or button is different, change the number and regenerate:

```bash
blender -b --factory-startup --python case/enclosure.py -- --render
```

You get the `.blend`, the STLs, the renders and a report in `case/build/`. The report tells you if any mesh was left open or if two parts collide.

### Firmware

With [PlatformIO](https://platformio.org/) installed and the board plugged in through its native USB:

```bash
cd firmware
pio run -t upload      # build and flash
pio device monitor     # logs
```

## Make it yours

### A new effect

All the effects live in [`firmware/src/nxo_fx.cpp`](firmware/src/nxo_fx.cpp). Each one is a function that takes the image in RGB888 and an intensity `gf` from 0 to 1, and modifies the image in place. To add yours:

1. A field in `FxSettings` ([`nxo_fx.h`](firmware/src/nxo_fx.h)), also added to `any()`.
2. The function in `nxo_fx.cpp` and its call in `fxProcess`, which is where the order is decided (currently: color → pixel sort → 8-bit → aberration).
3. The menu row: `FX_N` in [`nxo_menu.h`](firmware/src/nxo_menu.h), the name in `FX_NAMES` ([`nxo_menu.cpp`](firmware/src/nxo_menu.cpp)) and a case in `fxRowGet` / `fxRowNext` ([`main.cpp`](firmware/src/main.cpp)).

If you want to try a different pixel sort, there's a shortcut: `sortExp` is already wired to the menu as `EXP` and is there for exactly that. The web editor has its own copy of the effects in JavaScript ([`nxo_editor_page.h`](firmware/src/nxo_editor_page.h)); a new effect won't show up there until you port it.

You don't have to flash to see how it looks. `fxProcess` doesn't depend on Arduino and builds on your computer with the harness in [`firmware/tools/fx_host/`](firmware/tools/fx_host), which works on raw RGB (converted here with ffmpeg):

```bash
c++ -std=c++17 -O2 -DNXO_FX_HOST -Ifirmware/src \
    firmware/tools/fx_host/host.cpp firmware/src/nxo_fx.cpp -o fx_host

ffmpeg -i photo.jpg -vf scale=512:384 -f rawvideo -pix_fmt rgb24 in.rgb
./fx_host in.rgb 512 384 out.rgb 1 0.6 0 1 cs
ffmpeg -f rawvideo -pix_fmt rgb24 -s 512x384 -i out.rgb -vf scale=1024:768:flags=neighbor out.png
```

The example applies pixel sort `H` at intensity 0.6, plus chroma (`c`) and saturate (`s`). The full list of arguments is at the top of `host.cpp`, which is also where you give your effect a letter.

In the same folder, `check.sh <revision>` compares byte for byte against that git revision and confirms the existing effects still give the same output.

### USB diagnostics

[`firmware/tools/camdbg.py`](firmware/tools/camdbg.py) talks to the camera over the serial port (it needs `pyserial` and `pillow`). The rest of the commands are listed at the top of the file.

```bash
python3 firmware/tools/camdbg.py PORT cmd s           # sensor status
python3 firmware/tools/camdbg.py PORT dump vf.png     # viewfinder capture
python3 firmware/tools/camdbg.py PORT jpeg photo.jpg  # download the latest photo
python3 firmware/tools/camdbg.py PORT ls              # list the SD card
```

## License

The code is [MIT](LICENSE). The enclosure design (`case/`: models, STLs and renders) is [CC BY-NC 4.0](case/LICENSE): you can share and modify it with attribution, for non-commercial use.
