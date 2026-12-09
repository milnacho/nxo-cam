# NXO Glitch Cam (NGC)

A pocket digital camera that glitches photos as you take them: pixel sort, chromatic aberration, 8-bit. It's an ESP32-S3 with an OV5640 sensor and a 2" screen, with a WiFi gallery for getting photos onto your phone with no cables or apps. The enclosure is parametric and 3D-printable.

The NGC is the first model in the NXO line.

![NXO Glitch Cam](case/build/render/spin.gif)

## Usage

| Control | Viewfinder | Menu |
|---|---|---|
| Shutter | Takes the photo (with the timer, if it's on) | Back to the viewfinder |
| Knob, turn | Exposure (EV ±3) | Moves between tabs / rows |
| Knob, click | Opens the menu | Enters / changes the value |
| Knob, long click | — | Goes back one level |

Menu:

![Menu](case/build/render/menu.gif)

- **FX**: pixel sort, chroma, saturation, 8-bit, noir, invert and intensity. Saved when you power off.
- **SET**: long exposure and timer (both reset to OFF at power-on) and screen brightness.
- **GAL**: starts the `NXO-CAM` network and shows a QR code to join it.
- **EXIT**: back to the viewfinder.

### Getting photos onto your phone

1. Menu → **GAL** → scan the QR code with your phone's camera.
2. Tap the **"Sign in to network"** notification (on iPhone it opens by itself).
3. The gallery opens: tap a photo to view it and swipe to get to the next one.
4. To save photos, open `192.168.4.1/gallery` in your browser.

The network shuts off by itself after 3 minutes with no phones connected.

## Hardware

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

Prices are what I paid (the ones marked ~ are estimates), not counting shipping or the microSD card.

Pins: screen `SCK 47 · SDA 45 · CS 43 · DC 14 · RST 21 · BL 44` · shutter `41` · encoder `A 1 · B 2 · SW 42` · SD `CLK 39 · CMD 38`.

## Firmware

Requires [PlatformIO](https://platformio.org/).

```bash
cd firmware
pio run -t upload                 # build and flash over native USB
pio device monitor                # logs
```

USB diagnostics with [`firmware/tools/camdbg.py`](firmware/tools/camdbg.py) (needs `pyserial` and `pillow`):

```bash
python3 firmware/tools/camdbg.py /dev/cu.usbmodem2101 cmd s      # sensor status
python3 firmware/tools/camdbg.py /dev/cu.usbmodem2101 dump vf.png # viewfinder capture
python3 firmware/tools/camdbg.py /dev/cu.usbmodem2101 ls          # list the SD card
```

## Enclosure

Generated with headless Blender from [`case/enclosure.py`](case/enclosure.py):

```bash
blender -b --factory-startup --python case/enclosure.py -- --render
```

It writes to `case/build/` the `.blend`, one STL per part already oriented for printing, renders and a check report (closed meshes, collisions between parts).

The GIF of the spinning camera is made from that `.blend` (needs ffmpeg):

```bash
blender -b --factory-startup --python case/spin.py
```

## Structure

```
firmware/     ESP32 code (PlatformIO)
case/         parametric enclosure and STLs
```

## License

The code is [MIT](LICENSE). The enclosure design (`case/`: models, STLs and renders) is [CC BY-NC 4.0](case/LICENSE): you can share and modify it with attribution, for non-commercial use.
