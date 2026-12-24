#!/usr/bin/env python3
"""Count damaged pictures.   jpeg_check.py <host> [-n 25] [--keep dir]

Three checks per picture, because each catches something the others miss:
  stream   start/end markers present and ffmpeg decodes it without a warning (needs ffmpeg in the path)
  band     a jump in mean brightness or colour between rows of 8-pixel blocks (data lost inside the picture)
  shift    the picture's mean Cb or Cr is far from the median of the run (frames that decode cleanly but
           have a lifted colour channel, as with a line length below 2064)"""
import argparse, io, os, subprocess, tempfile, urllib.request, numpy as np
from PIL import Image
ap = argparse.ArgumentParser(); ap.add_argument('host'); ap.add_argument('-n', type=int, default=25); ap.add_argument('--keep')
a = ap.parse_args()
def frame():
    try: return urllib.request.urlopen(f'http://{a.host}/jpg', timeout=10).read()
    except Exception: return b''
have_ffmpeg = subprocess.run(['which', 'ffmpeg'], capture_output=True).returncode == 0
frame(); res = []; chroma = []
for i in range(a.n):
    d = frame(); why = ''
    if a.keep: os.makedirs(a.keep, exist_ok=True); open(os.path.join(a.keep, f'{i:03d}.jpg'), 'wb').write(d)
    if d[:2] != b'\xff\xd8' or d[-2:] != b'\xff\xd9': why = 'stream(markers)'
    elif have_ffmpeg:
        with tempfile.NamedTemporaryFile(suffix='.jpg') as t:
            t.write(d); t.flush()
            if subprocess.run(['ffmpeg', '-v', 'warning', '-i', t.name, '-f', 'null', '-'], capture_output=True, text=True).stderr.strip(): why = 'stream(ffmpeg)'
    try:
        y = np.asarray(Image.open(io.BytesIO(d)).convert('YCbCr')).astype(float)
        h = y.shape[0] // 8 * 8
        rows = y[:h].reshape(h // 8, 8, y.shape[1], 3).mean(axis=(1, 2))
        jump = np.abs(np.diff(rows, axis=0)).max()
        if not why and jump > 22: why = f'band({jump:.0f})'
        chroma.append((y[..., 1].mean(), y[..., 2].mean()))
    except Exception:
        why = why or 'undecodable'; chroma.append((np.nan, np.nan))
    res.append(why)
c = np.array(chroma); med = np.nanmedian(c, axis=0)
for i in range(len(res)):
    if not res[i] and np.abs(c[i] - med).max() > 6: res[i] = f'shift(Cb {c[i][0]:.0f} Cr {c[i][1]:.0f}, median {med[0]:.0f} {med[1]:.0f})'
bad = [x for x in res if x]
print(f'{len(bad)}/{len(res)} damaged' + ('' if have_ffmpeg else '  (ffmpeg not found: stream check is markers only)'))
for x in sorted(set(bad)): print(f'  {bad.count(x)} x {x}')
