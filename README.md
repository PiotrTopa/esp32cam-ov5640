# OV5640 on an ESP32-CAM: what goes wrong and a set-up that works

The OV5640 is sold as the 5-megapixel upgrade for the ESP32-CAM. Plugged in and run with Espressif's
[esp32-camera](https://github.com/espressif/esp32-camera) driver it gave, on the module tested here: a sensor
too hot to touch, corrupt JPEGs, a purple haze over the picture at night, no real colour at 800x600, a purple
cast in daylight and pink overexposed areas.

Each of these has a cause that can be measured and, except for the heat, a cure in software. This repository
holds the measurements, the cures as one header file, an example sketch and the small tools used to check them.

Everything here comes from **one OV5640 autofocus module on two ESP32-CAM boards**, measured on 23-25 December
2026 with the driver bundled in Arduino core esp32 3.3.12. Treat it as a tested starting point, not a
datasheet. What was not checked is listed [at the end](#not-checked).

| | |
|---|---|
| ![night haze before and after](img/night-haze-before-after.jpg) | Night, 15.5x gain. Left: analog block as the driver leaves it. Right: reference values. |
| ![no colour, then colour](img/colour-lost-vs-fixed.jpg) | Daylight, 800x600. Left: colour lost (grey with a tint). Right: all fixes. |
| ![pink highlights, then white](img/highlights-pink-vs-headroom.jpg) | White paper, overexposed. Left: no gain headroom. Right: 25 % headroom. |

## Symptom, cause, cure

| Symptom | Cause | Cure | In `ov5640_fix.h` |
|---|---|---|---|
| Most JPEGs corrupt (bands, decoder errors) | 24 MHz sensor clock with this driver's clock settings | 20 MHz | `xclk_hz` |
| Sensor not found on some boots | The driver's 10 ms power pulse on the AI-Thinker layout | Supply left on, clock started before the probe, probe repeated | `begin()` |
| Module too hot to touch | Internal 1.5 V core regulator fed from 3.3 V, plus a clock generator running at twice the needed rate | Half multiplier with half divider, 1x pad drive: a third less sensor current. The regulator loss stays (hardware) | `low_power` |
| Purple haze over the picture centre at high gain, row noise | The driver never writes the reference values of 26 analog registers | Write them (values from the Linux driver) | `analog` |
| No real colour at any binned size after that | 0x370C = 0x03 (Linux value) clashes with this driver's 0x4520 = 0x0B | Keep 0x370C = 0x02 for binned sizes | `analog` |
| No real colour at sizes up to 800x600, or half the frames tinted | The driver's line length of 2060 clocks is 4 short | 2100 clocks | `min_line` |
| Picture nearly black until a restart, after the lens was covered | Black level re-measured only when the gain changes | Bit 1 of 0x4005: every frame | `apply()` |
| Purple cast in daylight | The automatic white balance overshoots on this module | Trim the sensor's own estimate twice a second | `wb_r`, `wb_b`, `poll()` |
| Overexposed areas pink | Green and blue gain 1.0: a clipped pixel never reaches white | 25 % headroom on all three gains, exposure target lowered to match | `wb_headroom` |
| Half the frame rate | Vertical flip in the sensor | Leave it off, turn the picture in the receiver | - |
| A lowered gain limit is ignored | The sensor keeps its gain while exposure is on target | Pull the gain down by hand once | `setGainLimit()` |

The numbers behind every row, and the dead ends, are in [docs/FINDINGS.md](docs/FINDINGS.md).

## Result with all of it on

800x600 JPEG at quality 10 on a board with PSRAM:

- 23.2 frames a second from the sensor; 20.5 a second over the example's HTTP stream on a home 2.4 GHz network;
- 0 damaged pictures in runs of 15 to 25 at 800x600, 1280x720 and 1600x1200;
- white paper reads 253 / 253 / 253 at 800x600 and 254 / 254 / 254 at 1600x1200 (overcast daylight, noon);
- night haze (dark floor in the middle minus the sides) -0.1, against +37 with the driver's set-up;
- sensor current a third lower than with the driver's clock settings (board 270 mA against 331 mA at 5 V).

The module still runs hot. See [Heat](docs/FINDINGS.md#heat).

## Use

The repository is laid out as an Arduino library. Copy it into your `libraries` folder, or copy
`src/ov5640_fix.h` next to your sketch.

```cpp
#include "esp_camera.h"
#include <ov5640_fix.h>

OV5640Fix fix;

void setup() {
  camera_config_t c = { /* your pins, PIXFORMAT_JPEG, buffers ... */ };
  fix.wb_r = 88; fix.wb_b = 82;       // trim for the module tested here; fit your own with tools/wb_fit.py
  fix.fps = 23;                       // optional: clock just fast enough for this rate
  fix.begin(c);                       // instead of esp_camera_init(&c)
  fix.setFrameSize(FRAMESIZE_SVGA);   // instead of sensor->set_framesize()
}

void loop() {
  fix.poll();                         // white balance and exposure target, twice a second
  delay(100);
}
```

- The driver rewrites its clock, line-length and readout registers on every size change. Always change the
  size through `setFrameSize()`, or call `fix.apply()` afterwards.
- The calls use the sensor's control bus, which the driver does not lock. Call them from one task or put
  one lock of your own around them and around every other `sensor_t` call (the example does).
- With an OV2640 or OV3660 every call passes through and changes nothing.
- `examples/OV5640Fixed` is a complete sketch for the AI-Thinker ESP32-CAM: page, `/jpg`, MJPEG stream,
  `/status`, `/set?...` for every switch and `/reg` for raw register access. The tools talk to it.

Build the example from the repository folder:

```
arduino-cli compile -b esp32:esp32:esp32cam:PartitionScheme=min_spiffs,CPUFreq=240 --library . examples/OV5640Fixed
```

## Without the header: the register list

After `esp_camera_init()` at **20 MHz**, and again after every `set_framesize()`:

```
0x380C/0x380D = 2100                    only when 0x3814 == 0x31 (binned sizes) and the value is lower
0x3036 = half its value, 0x3035 high nibble = half its value      (e.g. 0xB4/0x41 -> 0x5A/0x21)
0x302C bits 7:6 = 00                    pad drive 1x
0x4005 bit 1 = 1                        black level every frame
analog block, all sizes:
  0x3630=36 0x3631=0e 0x3632=e2 0x3633=12 0x3634=40 0x3635=13 0x3636=03
  0x3620=52 0x3621=e0 0x3622=01
  0x3703=5a 0x3704=a0 0x3705=1a 0x370b=60 0x3715=78 0x3717=01 0x371b=20 0x3731=12
  0x3901=0a 0x3905=02 0x3906=10
analog block, by readout mode:      binned (0x3814 == 0x31)     full
  0x3618                            00                          04
  0x3612                            29                          29
  0x3708                            64                          21
  0x3709                            52                          12
  0x370c                            02  (not 03)                00
```

White balance and headroom need the twice-a-second loop; see `poll()` in the header.

## Tools

Python 3 with `numpy` and `Pillow`; they read pictures and registers from the example sketch over HTTP.

| Tool | What it answers |
|---|---|
| `tools/colour_check.py <host>` | Does the picture carry real colour, or is it grey with a tint? |
| `tools/jpeg_check.py <host> -n 25` | How many pictures are damaged: stream errors, bands, colour-shifted frames |
| `tools/wb_fit.py <host> --box l,t,r,b` | White-balance trim from a sheet of white paper |
| `tools/haze.py <host>` | Night haze, row texture, black level |
| `tools/dark_slope.py <host>` | Sensor temperature trend from the dark current, no thermometer needed |
| `tools/regdump.py <host> out.json` | Register dump, and `--diff` between two dumps |

## Hardware tested

- Sensor: one OV5640 autofocus module (chip id 0x5640, revision 0xB0) with a short flex, from an ESP32-CAM kit.
- Board A: ESP32-CAM kit board, ESP32-D0WD-V3, no working PSRAM. One 61 KB buffer in internal RAM, sizes up to 800x600.
- Board B: older AI-Thinker ESP32-CAM, ESP32-D0WDQ6, 4 MB PSRAM. Three buffers, sizes up to 1600x1200.
  Most measurements are from this one.
- JPEG output only.

## Not checked

- Any second OV5640 module, fixed-focus modules, other lenses. The white-balance trim in particular belongs
  to this module's lens and filter and moved by a few percent between morning and noon light.
- Direct sun, dusk, street lighting as the main light.
- Sizes above 1600x1200, and pixel formats other than JPEG.
- ESP32-S3 boards and boards with their own camera regulators.
- A 1.5 V regulator in place of the board's 1.2 V one, which is the real cure for the heat.
- Lens-shading calibration. The module's lens vignettes strongly and the sensor's table is left at its default.
- Autofocus. The focus motor was left alone; the lens rests in usable focus for distant scenes.
- 24 MHz together with the halved clock multiplier.
- Long runs. The longest continuous use was a few hours.

## Sources

- Analog reference values and the 0x4005 setting: the Linux kernel driver `drivers/media/i2c/ov5640.c`.
- The core-supply explanation of the heat: esp32-camera issue 172 and the Arduino forum thread
  "OV5640 solution for overheating".
- Everything else: measurements in this repository.

MIT licence. Not affiliated with OmniVision or Espressif.
