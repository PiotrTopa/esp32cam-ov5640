#!/usr/bin/env python3
"""Fit the white-balance trim on a sheet of white paper.

  wb_fit.py <host> --box 0.54,0.25,0.58,0.30     box = left,top,right,bottom as fractions of the frame

Put the paper in ordinary light, and take the box WELL INSIDE the sheet: a box that touches the
background reads a few percent off. The paper must not be overexposed; the tool lowers the exposure level
until the box is below 230 and puts it back at the end. Prints wbr / wbb for OV5640Fix.wb_r / wb_b.
The trim moved by a few percent between morning and noon light; fit in the light you care about."""
import argparse, io, json, time, urllib.request, numpy as np
from PIL import Image
ap = argparse.ArgumentParser(); ap.add_argument('host'); ap.add_argument('--box', required=True); ap.add_argument('--save')
a = ap.parse_args(); box = [float(x) for x in a.box.split(',')]
def get(u): return urllib.request.urlopen(f'http://{a.host}{u}', timeout=10).read()
def patch(save=None):
    get('/jpg'); d = get('/jpg'); im = Image.open(io.BytesIO(d)).convert('RGB')
    if save: open(save, 'wb').write(d)
    c = np.asarray(im.crop((int(box[0] * im.width), int(box[1] * im.height), int(box[2] * im.width), int(box[3] * im.height)))).astype(float).reshape(-1, 3)
    return c.mean(0), c.std(0).mean()
ae = 0
while True:
    m, sd = patch()
    if m.max() < 230 or ae <= -5: break
    ae -= 1; get(f'/set?ae_level={ae}'); time.sleep(5)
print(f'exposure level {ae}: box R {m[0]:.0f} G {m[1]:.0f} B {m[2]:.0f}, spread {sd:.1f}' + ('  (spread above 15: is the box inside the paper?)' if sd > 15 else ''))
tr = tb = 100.0
for i in range(10):
    get(f'/set?wb=1&wbr={round(tr)}&wbb={round(tb)}'); time.sleep(5)
    m, sd = patch(a.save); st = json.loads(get('/status'))
    print(f'trim {tr:3.0f} / {tb:3.0f}  gains {st["wb_r"]:.2f} / {st["wb_b"]:.2f}  ->  R {m[0]:.0f} G {m[1]:.0f} B {m[2]:.0f}   G/R {m[1] / m[0]:.3f}  G/B {m[1] / m[2]:.3f}')
    if abs(m[1] / m[0] - 1) < 0.012 and abs(m[1] / m[2] - 1) < 0.012: break
    tr = min(200, max(50, tr * (m[1] / m[0]) ** 0.9)); tb = min(200, max(50, tb * (m[1] / m[2]) ** 0.9))
get('/set?ae_level=0')
print(f'result: wb_r = {round(tr)}, wb_b = {round(tb)}')
