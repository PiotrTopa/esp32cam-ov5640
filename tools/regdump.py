#!/usr/bin/env python3
"""Dump the OV5640 registers that matter, or compare two dumps.

  regdump.py <host> out.json        read through http://<host>/reg (the example sketch)
  regdump.py --diff a.json b.json   registers that differ

Registers that change by themselves (gain, exposure, white-balance estimate, black level) are left out of
the comparison unless --all is given."""
import json, sys, urllib.request
RANGES = [(0x3000, 0x40), (0x3100, 0x09), (0x3400, 0x07), (0x3500, 0x0c), (0x3600, 0x40), (0x3700, 0x40), (0x3800, 0x22),
          (0x3824, 0x01), (0x3900, 0x07), (0x3a00, 0x20), (0x3c00, 0x10), (0x4000, 0x0a), (0x402c, 0x08), (0x4300, 0x01),
          (0x4407, 0x01), (0x4514, 0x01), (0x4520, 0x01), (0x4713, 0x01), (0x4837, 0x01), (0x5000, 0x06), (0x501f, 0x01),
          (0x5180, 0x25), (0x5300, 0x10), (0x5580, 0x10), (0x5800, 0x3e)]
LIVE = set(range(0x3400, 0x3406)) | set(range(0x3500, 0x350c)) | set(range(0x402c, 0x4034)) | set(range(0x5198, 0x51a5)) | \
       set(range(0x3a0f, 0x3a12)) | {0x3a1b, 0x3a1e, 0x3a1f} | set(range(0x3c0c, 0x3c10)) | {0x558c} | {0x3000 + i for i in (0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29)}
def dump(host):
    out = {}
    for a, n in RANGES:
        for o in range(0, n, 32):
            k = min(32, n - o)
            for attempt in range(3):
                try:
                    v = urllib.request.urlopen(f'http://{host}/reg?a=0x{a + o:04x}&n={k}', timeout=6).read().split()
                    if len(v) == k: break
                except Exception: v = []
            if len(v) != k: raise SystemExit(f'no answer for 0x{a + o:04x}')
            for i, x in enumerate(v): out[f'{a + o + i:04x}'] = int(x, 16)
    return out
if __name__ == '__main__':
    a = [x for x in sys.argv[1:] if x != '--all']
    if a and a[0] == '--diff':
        x, y = json.load(open(a[1])), json.load(open(a[2])); n = 0
        for k in sorted(set(x) | set(y)):
            if x.get(k) != y.get(k) and ('--all' in sys.argv or int(k, 16) not in LIVE):
                n += 1; print(f'0x{k}: {x.get(k, -1):02x} -> {y.get(k, -1):02x}')
        print(f'{n} registers differ')
    elif len(a) == 2:
        json.dump(dump(a[0]), open(a[1], 'w'), indent=0); print('written', a[1])
    else: print(__doc__)
