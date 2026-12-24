#!/usr/bin/env python3
"""afmode.py [BLOCK00] — print the restriction rules for the AF-mode settings.

The settings module keeps one rule per setting at 0x7dc1700c (163 x 20 bytes):
`{u16 id, u16 alt, groups, u16 ngroups, fn, fn}`. A group is
`{conds, u16 ncond, map, u16 nmap}`; a condition is `{u16 camprop, u16 value,
fn}` and a map entry `{u16 from, u16 to}`. The first group all of whose
conditions hold wins: the menu then leaves selectable only the values that
appear as a `to` (0x7db6c488 -> 0x7e05383b -> menuvalues_load 0x7e2d3613), and
the setting's own value is replaced by its `to`. Default is no restriction.

0x122 is the still AF mode and 0x123 the movie one; their values are
0 S-AF, 1 C-AF, 2 MF, 3 S-AF+MF, 5 C-AF+TR. 0xa3 is the AF target mode, where
0 is All (MODE_AF_AREA_TYPE_ALL) and 1, 2, 3 are unnamed in the firmware.
"""
import struct, sys
from pathlib import Path

BASE = 0x7D991020
RULES, NRULES, STRIDE = 0x7DC1700C, 163, 20
AF = {0x122: 'still AF mode', 0x123: 'movie AF mode', 0xa3: 'AF target mode'}
VAL = {0: 'S-AF', 1: 'C-AF', 2: 'MF', 3: 'S-AF+MF', 5: 'C-AF+TR'}
TARGET = {0: 'All'}
# the camprops these rules condition on, as far as they are pinned down
PROP = {
    0x18: 'take mode',
    0x1de: 'Time Lapse',
    0x257: 'lens MF switch',
    0x259: 'HDR',
    0x26b: 'AF area type (3 = Four Thirds lens)',
    0x2c: 'movie recording',
    0x3b66: 'Wi-Fi remote',
    0x3b6a: '?',
}
ROOT = Path(__file__).resolve().parent.parent
img = Path(sys.argv[1] if len(sys.argv) > 1
           else ROOT / 'unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin').read_bytes()
u16 = lambda a: struct.unpack_from('<H', img, a - BASE)[0]
u32 = lambda a: struct.unpack_from('<I', img, a - BASE)[0]

for i in range(NRULES):
    rule = RULES + STRIDE * i
    sid = u16(rule)
    if sid not in AF:
        continue
    groups, n = u32(rule + 4), u16(rule + 8)
    print(f'{sid:#06x}  {AF[sid]}: {n} groups @ {groups:#x}')
    for g in range(n):
        rec = groups + 16 * g
        conds, nc, vmap, nm = u32(rec), u16(rec + 4), u32(rec + 8), u16(rec + 12)
        cond = ' and '.join(
            f'{PROP.get(u16(conds + 8 * k), "?")} ({u16(conds + 8 * k):#x}) == {u16(conds + 8 * k + 2)}'
            for k in range(nc))
        names = TARGET if sid == 0xa3 else VAL
        allowed = [names.get(v, str(v)) for v in
                   dict.fromkeys(u16(vmap + 4 * k + 2) for k in range(nm))]
        print(f'  {g:2d} @{rec:#x} map {vmap:#x}: if {cond}')
        print(f'        -> selectable: {", ".join(allowed)}')
