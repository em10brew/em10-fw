#!/usr/bin/env python3
"""Dump block 00 words with string/pointer annotations: menudump.py START END"""
import struct
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import strings

ROOT = Path(__file__).resolve().parent.parent
B = 0x7D991020
D = (ROOT / 'unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin').read_bytes()
S = strings.load()


def w(a):
    return struct.unpack_from('<I', D, a - B)[0]


if __name__ == '__main__':
    a, e = int(sys.argv[1], 16), int(sys.argv[2], 16)
    while a < e:
        v = w(a)
        lo, hi = v & 0xFFFF, v >> 16
        note = ''
        if lo == 4 and hi in S:
            note = 'str ' + repr(S[hi][:40])
        elif B <= v < B + len(D):
            note = '-> ' + ' '.join(f'{w(v + 4 * k):08x}' for k in range(4))
        print(f'{a:08x}: {v:08x}  {note}')
        a += 4
