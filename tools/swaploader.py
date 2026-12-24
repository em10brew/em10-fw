#!/usr/bin/env python3
"""Put the loader in plugins/build into a build that already has one.

  python3 tools/swaploader.py BASE_BLOCK00 OUT_BLOCK00 PATCH...

A new loader for a camera whose build works needs nothing else to change, and
a fresh tools/build.sh run also redraws the fonts and icons. PATCH is the list
the base was built with. The loader's two slots are filled again and every
patch that points into the loader is rewritten; each must be in the base
already with the same opcode bytes, so a base built from other patches is
refused. Everything else stays byte for byte."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import patch  # noqa: E402

SLOTS = [(0x7DCA0000, patch.PM_NEW), (0x7DCC0000, 0x7DCD0000)]     # loader.ld


def main(base, out, *names):
    names = list(names)
    img = bytearray(Path(base).read_bytes())
    old = bytes(img)
    for lo, hi in SLOTS:
        img[lo - patch.BASE:hi - patch.BASE] = b'\xff' * (hi - lo)
    into, moved = [], 0
    for name in names:
        ps = patch.DYNAMIC[name](names) if name in patch.DYNAMIC else patch.PATCHES[name]
        for p in ps:
            if p[0] == 'lang':
                continue
            addr, stock, new = p[0], bytes.fromhex(p[1]), bytes.fromhex(p[2])
            o = addr - patch.BASE
            if any(lo <= addr < hi for lo, hi in SLOTS):
                img[o:o + len(new)] = new
                continue
            have = old[o:o + len(new)]
            if have == new:
                continue
            # the same instruction or pointer, aimed at another loader address
            diff = [i for i in range(len(new)) if have[i] != new[i]]
            if have == stock or name not in ('homebrew-menu', 'plugins', 'picture-modes') or diff[-1] - diff[0] > 3:
                if name in ('web-ui', 'guide-pictures'):
                    continue            # pages and pictures: the base keeps its own
                sys.exit(f'{name}: {addr:#x} holds {have.hex(" ")[:60]}, not what this patch list puts there')
            img[o:o + len(new)] = new
            moved += 1
    Path(out).write_bytes(img)
    changed = sum(a != b for a, b in zip(img, old))
    outside = [i + patch.BASE for i in range(len(img)) if img[i] != old[i]
               and not any(lo <= i + patch.BASE < hi for lo, hi in SLOTS)]
    print(f'{changed} bytes changed, {len(outside)} of them outside the loader, at {moved} hooks'
          + ''.join(f' {a:#x}' for a in outside))


if __name__ == '__main__':
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
