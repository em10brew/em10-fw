#!/usr/bin/env python3
"""Read C:\\PLUGINS\\REGDUMP.BIN (adabit37+ loader diagnostic): the image
processor's register images, one live view job and one per job code of the
first picture of the boot.

  regdump.py REGDUMP.BIN              list the entries
  regdump.py REGDUMP.BIN N [WORDS]    dump entry N's register image (nonzero words)
  regdump.py REGDUMP.BIN N M          words that differ between entries N and M"""
import struct
import sys

PARAM, IMAGE = 0x440, 0x2000
ENTRY = 64 + PARAM + IMAGE


def entries(path):
    d = open(path, 'rb').read()
    for i in range(len(d) // ENTRY):
        e = d[i * ENTRY:(i + 1) * ENTRY]
        h = struct.unpack_from('<16I', e)
        if h[0] != 0x44474552:
            break
        yield {'code': h[1], 'ctx': h[2], 'image': h[3], 'params': h[4], 'shots': h[5],
               'in_shot': h[6], 'cpu': h[7], 'ctxw': h[8:16],
               'param': e[64:64 + PARAM], 'regs': struct.unpack_from(f'<{IMAGE // 4}I', e, 64 + PARAM)}


def main(a):
    es = list(entries(a[0]))
    if len(a) == 1:
        for i, e in enumerate(es):
            nz = sum(1 for w in e['regs'] if w)
            f = e['in_shot']
            print(f"{i}: code {e['code']:08x} image {e['image']:08x} params {e['params']:08x} "
                  f"{'shot' if f & 1 else 'live view'}{' full-size' if f & 0x200 else ''}"
                  f"{' before the job end' if f & 0x100 else ''} cpu{e['cpu']} nonzero words {nz}")
        return
    x = es[int(a[1])]
    if len(a) == 2 or a[2].startswith('w'):
        for i, w in enumerate(x['regs']):
            if w:
                print(f'+{4 * i:04x}: {w:08x}')
        return
    y = es[int(a[2])]
    for i, (p, q) in enumerate(zip(x['regs'], y['regs'])):
        if p != q:
            print(f'+{4 * i:04x}: {p:08x} {q:08x}')


if __name__ == '__main__':
    main(sys.argv[1:])
