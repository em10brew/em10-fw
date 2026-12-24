#!/usr/bin/env python3
"""Find dispatch tables: runs (>=4) of fixed-stride records holding a pointer to a
string and a pointer to a function. Output: addr stride str_off fn_off count samples."""
import sqlite3, numpy as np
db = sqlite3.connect('disasm/fw.db')
B = 0x7D991020
img = open('unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin','rb').read()
strs = dict(db.execute('select addr,s from str'))
S = np.array(sorted(strs), dtype=np.int64); F = np.array(sorted(a for (a,) in db.execute('select addr from func')), dtype=np.int64)
w = np.frombuffer(img[:len(img)//4*4], dtype='<u4').astype(np.int64)
isS = np.isin(w, S); isF = np.isin(w, F)
found = []
for stride in (2,3,4,5,6,7,8,10,12):
    for so in range(stride):
        for fo in range(stride):
            if so == fo: continue
            for ph in range(stride):
                rows = (len(w) - ph - stride) // stride
                base = ph + np.arange(rows) * stride
                ok = isS[base+so] & isF[base+fo]
                # runs of True
                d = np.diff(np.concatenate(([0], ok.view(np.int8), [0])))
                st = np.where(d == 1)[0]; en = np.where(d == -1)[0]
                for a, b in zip(st, en):
                    if b - a >= 4: found.append((int(B + base[a]*4), stride*4, so*4, fo*4, int(b-a)))
found.sort(key=lambda t: (t[0], -t[4]))
last = 0
for a, st, so, fo, c in found:
    if a < last: continue
    last = a + st*c
    o = (a-B)//4
    sample = [strs[int(w[o+k*(st//4)+so//4])][:22] for k in range(min(c, 5))]
    print(f'{a:08x} stride={st:2d} s@{so:2d} f@{fo:2d} n={c:4d}  {sample}')
