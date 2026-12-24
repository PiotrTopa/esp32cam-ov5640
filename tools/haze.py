#!/usr/bin/env python3
"""Night haze: how much brighter is the dark floor in the middle of the picture than at its sides?

  haze.py <host> [--band 0,0.25] [-n 10]      band = top,bottom of the rows to use, as fractions

Use a dark scene at high gain and pick a band of rows without lamps. Ten pictures are averaged; the 20th
percentile of brightness in the middle fifth is compared with the outer tenths. Here: +37 to +46 with the
analog block at its power-on values, -0.4 to +0.1 with the reference values. Also prints the black level
and the row texture (mean departure of each row from its two neighbours)."""
import argparse, io, urllib.request, numpy as np
from PIL import Image
ap = argparse.ArgumentParser(); ap.add_argument('host'); ap.add_argument('--band', default='0,0.25'); ap.add_argument('-n', type=int, default=10)
a = ap.parse_args(); t, b = [float(x) for x in a.band.split(',')]
def get(u): return urllib.request.urlopen(f'http://{a.host}{u}', timeout=10).read()
get('/jpg'); fr = []
for i in range(a.n):
    try: fr.append(np.asarray(Image.open(io.BytesIO(get('/jpg'))).convert('L')).astype(float))
    except Exception: pass
y = np.mean(fr, axis=0); h, w = y.shape; band = y[int(t * h):int(b * h)]
c = np.percentile(band[:, 2 * w // 5:3 * w // 5], 20)
e = np.percentile(np.concatenate([band[:, :w // 10].ravel(), band[:, -w // 10:].ravel()]), 20)
rm = fr[-1].mean(1); v = get('/reg?a=0x402c&n=2').split()
print(f'{len(fr)} pictures  dark floor: middle {c:.1f}, sides {e:.1f}, haze {c - e:+.1f}   frame mean {y.mean():.1f}   '
      f'row texture {np.abs(rm[1:-1] - (rm[:-2] + rm[2:]) / 2).mean():.2f}   black level {int(v[0], 16) * 256 + int(v[1], 16)}')
