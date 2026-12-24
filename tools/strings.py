#!/usr/bin/env python3
"""English UI strings by id (block 01 entry 8): strings.py [ID…] | -s TEXT"""
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FLASH = 0x41500020           # block 01 file offset 0 = flash 0x41500020
RAM = 0xBFD2A000             # pointer base: 2391 of 2442 ids land on string starts
IDTAB = 0x1AFF8              # u32 RAM pointers, one per string id (entry word 0 points here)


def load(path=ROOT / 'unpacked/OLY_E_113_1400.dissected/01.main-lang.bin'):
    blk = Path(path).read_bytes()
    a, size = struct.unpack_from('<2I', blk, 8 * 16)
    ent = blk[a - FLASH:a - FLASH + size]
    out = {}
    for i in range((size - IDTAB) // 4):
        p, = struct.unpack_from('<I', ent, IDTAB + 4 * i)
        o = p - RAM
        if not 0 <= o < IDTAB:
            continue
        e = o
        while e + 1 < len(ent) and ent[e:e + 2] != b"\0\0":
            e += 2
        out[i] = ent[o:e].decode('utf-16le', 'replace')
    return out


if __name__ == '__main__':
    s = load()
    if sys.argv[1:2] == ['-s']:
        for i, t in s.items():
            if sys.argv[2].lower() in t.lower():
                print(f'{i:#06x} {t!r}')
    else:
        for a in sys.argv[1:]:
            print(f'{int(a, 0):#06x} {s.get(int(a, 0))!r}')
