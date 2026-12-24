#!/usr/bin/env python3
"""Sensor temperature without a thermometer.   dark_slope.py <host> [--every 60]

The OV5640 reports the black level of its shielded pixels (0x402C-0x4033). That level rises with exposure
time, and the slope is the dark current, which roughly doubles every 6-8 degrees. The tool freezes the gain
at 15.5x, reads the level at two exposure times and prints the slope in units per line of exposure.
Compare settings A-B-A with a few minutes of settling each; the picture is disturbed while it measures.
Seen here: 4.4 with the driver's clock settings, 0.2-0.4 with the lower-power ones, 0.02 with the core on an
external supply, about 0 with an ice cube on the module."""
import argparse, time, urllib.request
ap = argparse.ArgumentParser(); ap.add_argument('host'); ap.add_argument('--every', type=float, default=0); a = ap.parse_args()
def r(reg, n):
    return [int(x, 16) for x in urllib.request.urlopen(f'http://{a.host}/reg?a=0x{reg:04x}&n={n}', timeout=6).read().split()]
def w(reg, v): urllib.request.urlopen(f'http://{a.host}/reg?a=0x{reg:04x}&v=0x{v:02x}', timeout=6).read()
def level():
    v = r(0x402c, 8); return sum(v[i] * 256 + v[i + 1] for i in (0, 2, 4, 6)) / 4
def slope():
    w(0x4005, 0x1a); w(0x3503, 0x07); w(0x350a, 0x00); w(0x350b, 0xf8); w(0x3500, 0x00)   # manual, 15.5x
    s = 0
    for k in range(2):
        w(0x3501, 0x03); w(0x3502, 0x70); time.sleep(1.5); lo = level()      # 55 lines
        w(0x3501, 0x37); w(0x3502, 0x50); time.sleep(1.5); hi = level()      # 885 lines
        s += (hi - lo) / 830 / 2
    w(0x3503, 0x00)
    return s
while True:
    print(time.strftime('%H:%M:%S'), f'dark slope {slope():.3f} per line   clock 0x3035/36 = {r(0x3035, 2)}, drive 0x302C = {r(0x302c, 1)[0]:#04x}', flush=True)
    if not a.every: break
    time.sleep(a.every)
