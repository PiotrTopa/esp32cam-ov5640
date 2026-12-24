# Findings

One OV5640 autofocus module, two ESP32-CAM boards, esp32-camera as bundled with Arduino core esp32 3.3.12,
JPEG output. Measured 23-25 December 2026. Register numbers are the sensor's; "the driver" is esp32-camera.

Each section says what was seen, what was measured and what is only inferred. Board A is the kit board
without working PSRAM, board B the older AI-Thinker board with PSRAM (see the README).

Contents: [Sensor clock](#sensor-clock) · [Start-up](#start-up) · [Heat](#heat) · [Core supply](#core-supply) ·
[Night haze](#night-haze-the-analog-block) · [Colour lost: 0x370C](#colour-lost-1-0x370c-against-0x4520) ·
[Colour lost: line length](#colour-lost-2-line-length) · [Black level](#stuck-black-level) ·
[White balance](#white-balance) · [Pink highlights](#pink-highlights-gain-headroom) · [Flip and mirror](#flip-and-mirror) ·
[Frame rate](#frame-rate) · [Gain limit](#gain-limit) · [Lens](#lens) · [Standby](#standby) ·
[Unexplained](#unexplained) · [How to check a change](#how-to-check-a-change)

## Sensor clock

**20 MHz. Not 24 MHz.** 25 pictures per setting, checked with ffmpeg's decoder and a test for brightness bands
(board A, 800x600):

| XCLK | damaged pictures |
|---|---|
| 24 MHz | 22/25, 24/25. Also 16/25 at quality 30 (18 KB) and 10/25 at 400x296 (10 KB): not a matter of frame size |
| 22 MHz | 0/25 |
| 20 MHz | 0/25, 0/25, 0/40 |
| 12 MHz, 8 MHz | 0/25 each |

The damage looks like a broken JPEG encoder (bands, bad Huffman codes), not like sensor noise. The OV2640 on
the same boards is fine at 24 MHz. Not tested: 24 MHz with the halved clock multiplier described under Heat.

## Start-up

On the AI-Thinker layout GPIO32 switches the camera supply and the sensor's reset line is not wired to the
ESP32. The driver's own power pulse (10 ms off, 10 ms on, then the probe) is neither a clean reset nor enough
start-up time: the OV5640 probe failed on some boots.

What works: supply left on, sensor clock started before `esp_camera_init()`, the probe repeated up to three
times, and the driver's software reset doing the rest. `OV5640Fix::begin()` does this.

## Heat

The module gets too hot to hold. Two causes were found; software removes one.

**A thermometer without hardware.** The sensor reports the black level of its shielded pixels (0x402C-0x4033).
With 0x4005 = 0x1A it updates every frame, and it rises linearly with exposure time. The slope at a fixed gain
(15.5x here) is the dark current, which roughly doubles every 6-8 degrees. `tools/dark_slope.py` measures it.
Sanity checks: an ice cube on the module took the slope from 0.61 to about 0 within 20 s and it climbed back
over minutes; under a pillow it rose from 0.38 to 0.97 in 80 s; three minutes of standby took it to 0.001.

**Clock generator and pad drive.** The driver runs the clock multiplier at 160-200 with system divider 4, and
the output pads at 4x drive. Half the multiplier with half the divider gives the same output clocks and the
same frame rate (0x3036 180 -> 90, 0x3035 0x41 -> 0x21); 1x drive (0x302C 0xC3 -> 0x03) is enough for a short
flex. A-B-A on board A, 4-5 minutes of settling each:

| settings | dark slope, units per line |
|---|---|
| lower power, on about 5 min | 0.381 |
| driver's values, after 4 / 5 min | 4.383 / 4.429 |
| lower power, after 4 / 5 min | 0.238 / 0.223 |

About 19 times less dark current. By the doubling rule that is 25-34 degrees cooler; this is an inference, no
temperature was read. Pictures were intact in each state (0/20 damaged). Which of the two changes carries the
effect was not separated.

Board current with a USB meter in line (5.15 V, board A, Wi-Fi idle):

| sensor state | board | sensor share |
|---|---|---|
| software standby (0x3008 = 0x42) | 150 mA | 0 |
| driver's settings, full speed | 331 mA | 181 mA |
| lower power, full speed | 270 mA (250 and 265 on other readings) | 120 mA |
| lower power, half speed (0x3035 = 0x41) | 239 mA | 89 mA |
| lower power, quarter speed (0x3035 = 0x81) | 222 mA | 72 mA |

So the lower-power settings save a third of the sensor's current at no cost. Halving the frame rate saves only
31 mA more: about 58 mA flows whenever the sensor runs at all. These readings predate the analog reference
values; current and heat with those were not measured again.

Even so, with a small stick-on heatsink on the back of the sensor the module stays hard to hold. Plan a heat
path in any enclosure.

## Core supply

The larger part of the heat. The ESP32-CAM feeds the camera connector 3.3 V (I/O), 2.8 V (analog) and 1.2 V
(digital core), laid out for the OV2640. The OV5640's core wants 1.5 V, and by default it makes that itself
from the 3.3 V I/O supply with an internal regulator that burns the difference inside the chip. Register
0x3031 bit 3 switches that regulator off and takes the core supply from the connector's DVDD pin instead.
(Explanation and the hardware cure, a 1.5 V regulator in place of the board's 1.2 V one, are from
esp32-camera issue 172 and an Arduino forum thread; see the README.)

Tried here: the bit alone, on a stock board B, so the core ran on the board's 1.2 V, below its rated minimum.

| | internal regulator | external 1.2 V |
|---|---|---|
| sensor keeps answering | yes | yes |
| dark slope, settled | 0.097-0.103 | 0.022-0.023 |
| 800x600, full speed | 0/15 damaged | 0/15, 0/40 |
| 1280x720, full speed | 0/15 | 9/30 damaged |
| 1600x1200, full speed | 0/15 | 2/15, 4/30 damaged |
| 1280x720 / 1600x1200 at half clock (0x3035 = 0x41) | - | 0/30 / 0/30 |
| row texture at 15.5x gain | 0.15 | 0.32 |

About 4.5 times less dark current, and by touch "a bit less hot, still hard to hold". But:

- sizes above 800x600 need half the clock;
- the row noise doubles;
- **it fails when the module is cool.** Covering the lens and blowing on the heatsink, an ice cube, or taking
  the module outdoors at 5 degrees each brought a picture that showed only its brightest parts, on three
  occasions. After switching back to the internal regulator the owner reported it working. A cold test on the
  internal regulator was not repeated in a controlled way, so the link to the 1.2 V supply is likely, not proven.

Conclusion: not usable on a stock board. `OV5640Fix::externalCore()` exists for boards that have been given a
1.5 V regulator, which was not tested here. On a board that does not feed the DVDD pin the sensor is reported
to stop until a power cycle.

## Night haze: the analog block

At night, at high gain, the picture carried a purple veil, strongest in the centre, that stayed with the lens
fully masked. It was first taken for heat and then for the lens. It is neither.

Compared register by register with the Linux driver, which carries OmniVision's reference settings: the
esp32-camera tables never write 26 registers of the sensor's analog block (0x3612, 0x3618, 0x3620-0x3622,
0x3630-0x3636, 0x3703-0x3705, 0x3708, 0x3709, 0x370B, 0x370C, 0x3715, 0x3717, 0x371B, 0x3731, 0x3901, 0x3905,
0x3906), nor the lens-shading table (0x5800-0x583D), nor 0x4005. They stay at power-on values.

Night scene outdoors, 15.5x gain, 40 ms, 16 pictures averaged per row. "Haze" is the dark-field brightness of
the picture centre minus the edges:

| analog registers set to the reference | haze | black level | row texture |
|---|---|---|---|
| none (as the driver leaves them) | +46.1, repeat +45.4 | 3920 | 0.11 |
| 0x3630-0x3636 | +42.1 | 3894 | 0.18 |
| 0x3620-0x3622 | +48.9 | 2986 | 0.07 |
| 0x3703-0x3705, 0x370B | +6.4 | 3805 | 0.18 |
| 0x3715, 0x3717, 0x371B, 0x3731 | +39.0 | 4070 | 0.09 |
| 0x3901, 0x3905, 0x3906 | +42.7 | 1380 | 0.10 |
| 0x3612, 0x3618, 0x3708, 0x3709, 0x370C (readout mode) | +27.5 | 2297 | 0.09 |
| all but the readout-mode ones | +2.6 | 1536 | 0.04 |
| all | -0.4, repeat -0.3 | 969 | 0.02 |

Most of the haze comes from 0x3703, 0x3704, 0x3705 and 0x370B alone. Five registers depend on whether the
readout is binned (see the README's register list).

Re-measured two nights later with the final set-up (0x370C = 0x02, see the next section) on another dark
scene, 15.5x gain, 800x600:

| | haze | black level | row texture |
|---|---|---|---|
| driver's power-on values | +37.4, +37.0 | 4079 | 0.23-0.27 |
| reference values, 0x370C = 0x02 (final) | -0.1, 0.0 | 1146 | 0.05 |
| reference values, 0x370C = 0x03 | +0.1 | 1144 | 0.06 |

With the gain limit removed (63.9x) some of it comes back: haze +10 to +11, row texture 0.28.

Left out of the reference set: 0x302D and 0x471C. A first run that included them, together with the
autofocus registers, produced slow frames; they were not tried one by one.

Why the haze has the shape of the lens: with the sensor's lens correction off, this module's lens vignettes
strongly and off-centre (centre 57, edges 32, against 62 and 48 with the correction on). The correction
multiplies the dark regions several times, and with them any error left after the black-level subtraction.
Too little subtracted shows as a veil in exactly those regions, too much as a dark vignette there.

## Colour lost 1: 0x370C against 0x4520

The Linux tables use 0x370C = 0x03 for binned readout. This driver pairs binning with 0x4520 = 0x0B. With
that pair **every binned size (up to 1280x720) has no real colour**: a grey picture with a green or purple
tint. Night tests cannot show it, and a white wall cannot either; it took a daylight scene with wood, plants
and a sheet of paper.

Measure: the correlation of Cb and Cr over the frame (`tools/colour_check.py`). In a picture with real colour
they vary independently or against each other; in a tinted grey picture they are locked together.

| 800x600, daylight scene | correlation |
|---|---|
| reference values with 0x370C = 0x03 | +0.81 |
| driver's power-on analog values | -0.39 |
| reference values, 0x370C = 0x02 | -0.45 |
| reference values, 0x370C = 0x03 and 0x4520 = 0x10 | -0.46 |
| 1600x1200 (full readout, not affected) | -0.27 |
| final set-up: 800x600 / 1280x720 / 1600x1200 | -0.76 / -0.74 / -0.74 |

Both 0x370C = 0x02 and 0x4520 = 0x10 bring the colour back. The header keeps 0x370C = 0x02, because the
driver's values for 0x4514 under flip and mirror fit only its own 0x4520.

## Colour lost 2: line length

For binned sizes up to 920 pixels wide the driver sets a line (0x380C/D) of 2060 clocks. That is four clocks
too short, with any analog values:

| line length, 800x600 | picture |
|---|---|
| 2000 | no colour |
| 2040-2063 | no colour, green tint (correlation +0.52 to +0.56) |
| 2064 and up, tried to 2844 | real colour, every frame |

The edge is at 2068 with the power-on analog values. 1024x768 forced down to 2060 loses its colour the same
way. The clock multiplier makes no difference (60 to 100 tried), nor do the window offsets. The mechanism was
not established. The header sets 2100; the 2 % of frame rate is made up with the clock.

Shorter lines are worse in a different way. An attempt to gain frame rate with 1800-1972 clocks gave
pictures that decode without any error but alternate between two states frame by frame:

| line length | clock multiplier | colour-shifted frames |
|---|---|---|
| 2060 | 82, 90, 100 | 0/40 each (all in the same, wrong, state) |
| 1972 | 90 | 25/40 |
| 1896 | 90 | 18/40 |
| 1800 | 60, 70, 82, 90 | 17-26/40 each |

A check for decoder errors alone passes all of these. `tools/jpeg_check.py` also compares each frame's mean
colour with the median of the run.

## Stuck black level

Seen three times: the lens is covered for a moment, and afterwards the picture shows only its brightest parts
until a restart. In that state the gain sat at its limit and the black-level registers were frozen at
0x1549-0x161C, where 0x0F7x is normal for that gain; picture mean 14.

By default (0x4005 = 0x18) the sensor re-measures its black level only when the gain changes. With the gain
pegged at the limit, a wrong value stays. Setting bit 1 of 0x4005 (every frame) brought the level back within
2 s and the picture mean to 77 on the same scene. The Linux tables use 0x1A as well.

Why the level was that high at the moment it latched is not known. The three reproduced events were on the
1.2 V core supply while the module was being cooled; similar pictures were seen once before on board A with
the internal regulator and were not investigated then.

## White balance

With real colour restored, daylight pictures had a purple cast. The sensor's automatic white balance settles
near red 1.50 / blue 1.25 on this module; white paper is neutral near red 1.29 / blue 1.04.

The sensor keeps updating its own estimate (0x519F-0x51A4) while manual gains are in force (0x3406 bit 0,
0x3400-0x3405). So the estimate can be trimmed instead of replaced: twice a second it is read, scaled by two
percentages and written back as manual gains. The picture then still follows the light.

| fitted on | trim red / blue |
|---|---|
| white wall, overcast, 09:00 | 81 / 85 |
| white paper, overcast, noon | 88 / 82 |

So the trim moves by a few percent with the light, and it belongs to this module's lens and filter. With
88 / 82 the paper read green/red 0.99 and green/blue 0.99 at 800x600, 0.98 and 0.97 at 1600x1200.

Dead ends: the sensor's "simple" white-balance mode (0x5183 bit 7) is far worse (red 1.87, green 0.80).
Writing the gains as a group (0x3212) did not land at 3 frames a second; plain writes on change do.

## Pink highlights: gain headroom

With the trim, the gains were red 1.3, green 1.0, blue 1.0, and overexposed areas came out pink at the binned
sizes: white paper read 255 / 224 / 227 at 800x600 (249 / 247 / 239 at 1600x1200, where the analog gain was
lower). A clipped pixel sits below full scale once the black level has been taken off, so a channel with
gain 1.0 never reaches white while a channel with a higher gain does.

Cure: scale all three gains so the smallest is above 1.0.

| headroom | overexposed paper at 800x600, green / red |
|---|---|
| 100 % | 0.88-0.93 |
| 115 % | 1.00 |
| 130 % | 1.00 |
| 150 % | 1.00 |

With 125 % and the exposure target lowered to match, the paper read 253 / 253 / 253 at 800x600 and
254 / 254 / 254 at 1600x1200, and 215 / 215 / 214 three exposure steps down. 115 % was enough in daylight at
3x analog gain; 125 % leaves room for the higher black level at high gain.

The sensor meters exposure before these gains, so headroom alone makes the picture brighter by the same
factor. The header divides the exposure target (0x3A0F, 0x3A10, 0x3A1B, 0x3A1E, 0x3A11, 0x3A1F for the
driver's current `ae_level`) by the green gain: frame mean 128 without headroom, 123 with.

At night, 15.5x gain, lamps in the picture stay white with 100 % and with 125 % (254 / 251 / 250).

One measuring trap cost an hour here: a paper patch that touched the wooden table read 3-5 % yellow. Take
the patch well inside the sheet.

## Flip and mirror

**Vertical flip halves the frame rate.** With 0x3820 = 0x07 board B delivered 11.7-11.8 frames a second, with
0x3820 = 0x01 21.9, at the same clock (23.2 by the registers). It did not depend on gain limit, black-level
mode, clock, compression, frame size or core supply. Mirror costs nothing.

**Vertical flip at binned sizes also misleads the white balance.** The sensor's estimate went to red 1.40 /
blue 1.40 and white paper turned blue (154 / 161 / 184). It is the same with the analog block at its
power-on values, so it is not a side effect of the reference values. At 1600x1200 flip did not change the colour.

Mount the module the right way up, or turn the picture in the receiver.

## Frame rate

At 20 MHz with the lower-power clock settings and a line of 2100 clocks, 800x600:

- the driver's timing gives 21.8 frames a second (multiplier 90);
- multiplier 96 gives 23.2; 100 is the ceiling used by the header;
- from multiplier 108 on nearly every JPEG is damaged, on either core supply; slowing the output clock
  (0x3824) does not help.

`OV5640Fix::fps` sets the multiplier just high enough for a wanted rate, between 50 and 100, since the clock
is what costs heat. With `fps = 23`: 23.2 at 800x600, 23.1 at 1280x720, 8.9 at 1600x1200 (by the registers).

Delivered: 20.5 frames a second over the example's HTTP stream, 22 over a UDP transport, both at 800x600
quality 10 on a home 2.4 GHz network with one viewer. Board A, with one buffer in internal RAM, reaches about
half of that.

## Gain limit

The automatic gain is limited by 0x3A18/0x3A19, in sixteenths: the driver sets 0xF8 (15.5x), the chip allows
0x3FF (63.9x).

- A lowered limit is ignored while the sensor judges its exposure on target: the gain stayed at 44x under a
  15.5x limit until a restart. `setGainLimit()` pulls the gain down by hand once.
- With no limit, a dim room settles at 40-50x and the picture turns grey with a line texture.
- At 63.9x a noisy 1600x1200 frame at quality 10 no longer fits a buffer of width x height / 5 bytes; the
  driver then delivers nothing.

## Lens

- The lens rests in usable focus for distant scenes without the autofocus running. Driving the focus coil
  to either end (0x3602/0x3603) changed neither sharpness nor current (243 against 240 mA).
- It vignettes strongly, more on one side. The sensor's lens-shading table is the power-on one. A proper
  calibration (62 registers at 0x5800, from a flat field) was not done. The table in the Linux driver is one
  module's calibration and would be a starting point at best.

## Standby

0x3008 = 0x42 stops the sensor and keeps its settings; 0x02 wakes it. Board current fell from 270 to 150 mA
and the sensor woke normally. But see the first item below before relying on it.

## Unexplained

- **Sensor at the wrong bus address.** Once, on board A, after about ten minutes that included the first
  standby and running at 24 MHz, the sensor was no longer found. Raw bus reads showed it alive at address
  0x69 instead of 0x3C, with power-on registers, ignoring writes including a soft reset. A power cycle
  cleared it. Which of standby, 24 MHz or heat caused it is not known. It has not happened since at 20 MHz
  without standby.
- **A sound from the focus coil.** Twice, while the module was cooled with the lens covered (on the 1.2 V
  core supply), the owner heard the coil working, like a drive seeking. A watcher sampling the focus and
  autofocus registers three times a second across a later event logged no change.
- **"End of image missing".** ffmpeg flags some very small dark frames (5-20 % of samples in one run) although
  they decode fully. Read as a decoder quirk; not confirmed beyond three samples.
- **Why 2064 clocks.** The line-length edge is exact and repeatable, but nothing was found that explains it.

## How to check a change

Lessons paid for here:

1. **Decoder errors are not enough.** Frames with a shifted colour channel decode cleanly. Check stream
   errors and per-frame colour (`jpeg_check.py`).
2. **Judge colour on a scene with known colours**, never on a white wall or the sky. A tint over a grey
   picture can make a white wall measure neutral. `colour_check.py` tells the two apart.
3. **Check day and night.** The 0x370C fault was invisible at night; the haze is invisible by day.
4. **Keep reference patches away from edges**, and keep them out of overexposure when fitting white balance.
5. **Compare A-B-A** when measuring heat, with minutes of settling: the dark current drifts for a long time.
6. **Re-apply after every size change.** The driver rewrites clock, line length and readout registers then.
