#!/usr/bin/env python3
"""Does the picture carry real colour?   colour_check.py <host> [-n 5] [--save f.jpg]

Point the camera at a scene with several different colours (not a white wall). In a picture with real
colour Cb and Cr vary independently or against each other: their correlation over the frame came out at
-0.45 to -0.78. In a picture that lost its colour (grey with a tint, e.g. line length 2060 or the wrong
0x370C / 0x4520 pair) they are locked together: +0.5 to +0.8. A white wall looks fine in both cases."""
import argparse, io, urllib.request, numpy as np
from PIL import Image
ap = argparse.ArgumentParser(); ap.add_argument('host'); ap.add_argument('-n', type=int, default=5); ap.add_argument('--save')
a = ap.parse_args()
def frame(): return urllib.request.urlopen(f'http://{a.host}/jpg', timeout=10).read()
frame()
for i in range(a.n):
    d = frame(); im = Image.open(io.BytesIO(d))
    if a.save and i == 0: open(a.save, 'wb').write(d)
    y = np.asarray(im.convert('YCbCr').resize((400, 300))).astype(float)
    cb, cr = y[..., 1].ravel(), y[..., 2].ravel()
    c = np.corrcoef(cb, cr)[0, 1]
    print(f'{im.width}x{im.height}  Cb mean {cb.mean():5.1f} sd {cb.std():4.1f}  Cr mean {cr.mean():5.1f} sd {cr.std():4.1f}  '
          f'correlation {c:+.2f}  ->  {"NO COLOUR" if c > 0.3 else "colour" if c < -0.2 else "unclear (scene with few colours?)"}')
