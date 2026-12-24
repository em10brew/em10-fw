#!/usr/bin/env python3
"""findbase.py IMG — estimate the load base of a decrypted OM-D main-code block by
matching mov imm32 operands against string offsets (mode of the delta histogram)."""
import re, struct, sys, numpy as np
d = open(sys.argv[1], 'rb').read()
vals = np.unique(np.array([struct.unpack('<I', m.group(1))[0] for m in re.finditer(rb'\xfc[\xcc-\xcf\xdc-\xdf](....)', d, re.S)], dtype=np.int64))
hi = vals >> 24
top = np.bincount(hi.astype(np.int64), minlength=256)
cand_hi = [h for h in np.argsort(-top)[:4] if h not in (0, 0xff)]
starts = np.array([m.start() for m in re.finditer(rb'(?<=\x00)[\x20-\x7e]{6,}\x00', d)], dtype=np.int64)
s = np.random.default_rng(3).choice(starts, min(3000, len(starts)), replace=False)
best = None
for h in cand_hi:
    c = vals[(hi == h) | (hi == h + 1)]
    if not len(c): continue
    u, n = np.unique((c[None, :] - s[:, None]).ravel(), return_counts=True)
    i = n.argmax()
    if best is None or n[i] > best[1]: best = (int(u[i]), int(n[i]))
print(hex(best[0]), best[1], 'of', len(s))
