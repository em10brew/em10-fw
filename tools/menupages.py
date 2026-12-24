#!/usr/bin/env python3
"""Dump the menu controller tables of block 00 (notes/menu.md, "Menu code").

menupages.py [PAGE...]     page table 0x7E598C7C: list type, popup bindings,
                           Right and OK transitions (all pages by default)
menupages.py -k [KIND]     what a (kind, arg) transition opens (0x7E592F0C)"""
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
B = 0x7D991020
D = (ROOT / 'unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin').read_bytes()
PAGES, NPAGES = 0x7E598C7C, 73
KINDS, NKINDS = 0x7E592F0C, 10
NONE_CTRL, NONE_DATA = 0x27, 0x5C


def u(fmt, a):
    return struct.unpack_from('<' + fmt, D, a - B)


def transitions(tag, a, n):
    for i in range(n):
        level, item, value, action, kind, arg, target = u('IHHIIII', a + 24 * i)
        s = f'  {tag} {a + 24 * i:08x}: level {level} item {item:#06x}'
        if level == 2:
            s += f' value {value:#x}'
        if action:
            s += f' action {action:08x}'
        s += f' -> ({kind:#x}, {arg:#x})'
        if target:
            s += f' or target {target:08x}'
        print(s)


def pages(only):
    for i in range(NPAGES):
        page, ltype, larg, a, na, r, nr, k, nk = u('IIIIIIIII', PAGES + 0x24 * i)
        if only and page not in only:
            continue
        print(f'page {page} @{PAGES + 0x24 * i:08x}: list type {ltype} arg {larg:#x}')
        for j in range(na & 0xFFFF):
            t, item, _, cb = u('IHHI', a + 12 * j)
            print(f'  popup {a + 12 * j:08x}: item {item:#06x} list type {t}'
                  + (f' via {cb:08x}' if cb else ''))
        transitions('right', r, nr & 0xFFFF)
        transitions('ok   ', k, nk & 0xFFFF)


def kinds(only):
    for i in range(NKINDS):
        kind, recs, n = u('IIH', KINDS + 12 * i)
        if only and kind not in only:
            continue
        print(f'kind {kind:#x}: {n} records @{recs:08x}')
        for j in range(n):
            arg, ctrl, carg, data, darg, init = u('6I', recs + 24 * j)
            s = f'  arg {arg:#x}:'
            s += ' no controller' if ctrl == NONE_CTRL else f' controller {ctrl} arg {carg:#x}'
            s += ', no data' if data == NONE_DATA else f', data {data:#x} arg {darg:#x}'
            if init:
                s += f', init {init:08x}'
            print(s)


if __name__ == '__main__':
    args = sys.argv[1:]
    if args and args[0] == '-k':
        kinds([int(x, 0) for x in args[1:]])
    else:
        pages([int(x, 0) for x in args])
