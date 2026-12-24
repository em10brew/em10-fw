#!/usr/bin/env python3
"""cardfw.py verify|unpack|pack — the card-update container the boot loader's
`[firmup]` updater reads (DCOLYMP/E113????.BIN and friends), implemented exactly
as the second boot stage checks it; see notes/firmup.md.

  verify FILE          walk the blocks and run every check the camera runs
  unpack FILE DIR      write blocks.txt + one descrambled payload per block
  pack DIR OUT         rebuild a card image from a blocks.txt made by unpack

verify and pack refuse a file with a block that would write to the boot area,
flash below 0x40300000: that write can't be recovered from a card. Nothing is
written and the exit status is 1. unpack only warns, so a bad file can be read.

  --allow-boot-write   verify or pack it anyway, with a warning
  -h, --help           show this

A block is a 0x20-byte header, `len` bytes of scrambled payload and a 0x20-byte
tail that echoes the header and carries the checksum word, so 0x40 + len in all.
The whole block is written to flash at header.addr, which puts the payload at
header.addr + 0x20."""
import struct, sys
from pathlib import Path

KIND = {0: 'USR', 1: 'OSD', 2: 'PIC', 3: 'WAV', 4: 'FRAME', 5: 'ADJSLF',
        6: 'RESCOM', 7: 'NOREXE', 8: 'C3D', 9: 'GUIDE', 10: 'BEAUTY',
        11: 'GPS', 12: 'PSES', 13: 'LANG', 14: 'LENS', 15: 'FLASH'}
BY_NAME = {v: k for k, v in KIND.items()}
MODEL = 0x1130                      # E-M10 (Mark I); the loader rejects anything else
# the device letter at +0x01, as sub_7d9b2fa5 dispatches on it. 'L' and 'F' are
# for the attached lens and flash unit and are the only two the firmware does
# not model-check, so a lens file carries its own model (0x2110 on the 14-42 EZ)
DEVICE = {0x45: 'E body', 0x41: 'A lang', 0x56: 'V sound', 0x54: 'T pic',
          0x44: 'D c3d', 0x49: 'I pses', 0x51: 'Q gps', 0x4C: 'L lens',
          0x46: 'F flash'}
NO_MODEL_CHECK = (0x4C, 0x46)
BOOT_END = 0x40300000               # block 00; the boot stages are below it
MAX_BLOCKS = 32                     # the iterator's table is 0x20 entries
# per 16-byte group, out[i] = in[PERM[quad][i]]
PERM = ((1, 3, 0, 2), (2, 0, 3, 1), (3, 2, 1, 0), (1, 2, 0, 3))


def _permute(buf, off, n, inverse):
    for g in range(off, off + n, 16):
        for q in range(4):
            p = PERM[q]
            b = buf[g + 4 * q:g + 4 * q + 4]
            if inverse:
                out = bytearray(4)
                for i in range(4):
                    out[p[i]] = b[i]
            else:
                out = bytes(b[p[i]] for i in range(4))
            buf[g + 4 * q:g + 4 * q + 4] = out


def _invert(buf, off, n):
    for w in range(off, off + n, 4):
        v, = struct.unpack_from('<I', buf, w)
        struct.pack_into('<I', buf, w, ~v & 0xffffffff)


def descramble(buf, off, n):
    """sub_7d9b26ec: byte permutation then one's complement, in place."""
    _permute(buf, off, n, False)
    _invert(buf, off, n)


def scramble(buf, off, n):
    _invert(buf, off, n)
    _permute(buf, off, n, True)


def wordsum(b):
    return sum(struct.unpack('<%dI' % (len(b) // 4), b)) & 0xffffffff


def header(kind, addr, length, version, variant=0):
    h = bytearray(0x20)
    h[0:2] = b'OE'
    struct.pack_into('>H', h, 2, MODEL)
    struct.pack_into('<II', h, 8, addr, length)
    struct.pack_into('<H', h, 0x10, version)
    h[0x14], h[0x15], h[0x16] = kind, 1, variant
    return h


def boot_write(n, blk):
    """What is wrong with where block n lands, or None if it stays out of the boot area."""
    # 'L' and 'F' go to the lens and flash unit by letter, whatever the kind
    # says, so their addresses are not in the body's flash
    if blk[1] in NO_MODEL_CHECK:
        return None
    addr, length = struct.unpack_from('<II', blk, 8)
    total = 0x40 + length
    # the erase and the program (0x7d971b8c, 0x7d9b40d3) keep the low 28 bits,
    # so 0x80000000 or 0x50000000 is the first boot stage as well
    off = addr & 0x0fffffff
    if addr >= BOOT_END and off >= BOOT_END & 0x0fffffff and off + total <= 0x10000000:
        return None
    where = f'block {n}: writes flash {addr:#010x}-{addr + total - 1:#010x}'
    if addr >> 28 != 4:
        where += f' (the camera drops the top 4 bits, so {0x40000000 | off:#010x})'
    if off + total > 0x10000000:
        where += ' (wraps around to 0x40000000)'
    return f'{where}, into the boot area below {BOOT_END:#010x}. This can brick the camera for good'


def guard(n, blk, allow_boot):
    bad = boot_write(n, blk)
    if bad and not allow_boot:
        raise ValueError(f'REFUSED: {bad}')
    if bad:
        print(f'WARNING: {bad}', file=sys.stderr)


def blocks(data, check=True, allow_boot=False):
    """Walk the file the way sub_7d9bb948 does, descrambling each block.
    With check, a block that writes to the boot area raises unless allow_boot."""
    o = n = 0
    while o < len(data):
        if n >= MAX_BLOCKS:
            raise ValueError(f'more than {MAX_BLOCKS} blocks')
        if o + 0x20 > len(data):
            raise ValueError(f'block {n}: truncated header at {o:#x}')
        hdr = data[o:o + 0x20]
        length, = struct.unpack_from('<I', hdr, 0xC)
        total = 0x40 + length
        if o + total > len(data):
            raise ValueError(f'block {n}: wants {total:#x} bytes, {len(data) - o:#x} left')
        blk = bytearray(data[o:o + total])
        variant = blk[0x16]
        if blk[0x15] == 1:
            if length % 16 or total <= 0x40:
                raise ValueError(f'block {n}: payload {length:#x} is not a multiple of 16')
            descramble(blk, 0x20, length)
        if check:
            want = b'OLY' if variant == 1 else b'O'
            if bytes(blk[:len(want)]) != want:
                raise ValueError(f'block {n}: magic is not {want!r} (OLY or O jya Nai)')
            if blk[1] not in DEVICE:
                raise ValueError(f'block {n}: device letter {blk[1]:#x} '
                                 f'({chr(blk[1])!r}) is not one the firmware accepts')
            model, = struct.unpack_from('>H', blk, 2)
            if blk[1] not in NO_MODEL_CHECK and model != MODEL:
                raise ValueError(f'block {n}: model {model:#06x}, not {MODEL:#06x}')
            if blk[0x14] not in KIND:
                raise ValueError(f'block {n}: unknown kind {blk[0x14]:#x}')
            tail = blk[total - 0x20:]
            if tail[:0x14] != blk[:0x14]:
                raise ValueError(f'block {n}: tail does not echo the header')
            if wordsum(blk) != 0:
                raise ValueError(f'block {n}: word sum {wordsum(blk):#010x}, not 0')
            guard(n, blk, allow_boot)
        yield n, blk, total
        o += total
        n += 1


def cmd_verify(path, allow_boot=False):
    data = Path(path).read_bytes()
    n = -1
    bad = 0
    for n, blk, total in blocks(data, allow_boot=allow_boot):
        bad += boot_write(n, blk) is not None
        addr, length = struct.unpack_from('<II', blk, 8)
        ver, = struct.unpack_from('<H', blk, 0x10)
        print(f'block {n}: {DEVICE[blk[1]]:<7s} model {struct.unpack_from(">H", blk, 2)[0]:#06x} '
              f'kind {blk[0x14]:#04x} {KIND[blk[0x14]]:<6s} '
              f'flash {addr:#010x} payload {length:#x} -> {addr + 0x20:#010x} '
              f'ver {ver >> 8:x}.{ver & 0xff:x} total {total:#x}')
    print(f'{n + 1} block(s), {len(data):#x} bytes, ' +
          (f'{bad} WRITING TO THE BOOT AREA, other checks pass' if bad else 'all checks pass'))


def cmd_unpack(path, out):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    data = Path(path).read_bytes()
    lines = []
    for n, blk, total in blocks(data, allow_boot=True):
        addr, length = struct.unpack_from('<II', blk, 8)
        ver, = struct.unpack_from('<H', blk, 0x10)
        name = f'{n:02d}.{KIND[blk[0x14]].lower()}.bin'
        (out / name).write_bytes(blk[0x20:0x20 + length])
        lines.append(f'{KIND[blk[0x14]]} {addr:#010x} {ver:#06x} {blk[0x16]} {name}')
        print(f'{name}: {length:#x} bytes for flash {addr + 0x20:#010x}')
    (out / 'blocks.txt').write_text(
        '# kind flash_addr version magic_variant payload\n' + '\n'.join(lines) + '\n')


def cmd_pack(src, out, allow_boot=False):
    src = Path(src)
    data = bytearray()
    n = 0
    for line in (src / 'blocks.txt').read_text().splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        kind, addr, ver, variant, name = line.split()
        payload = (src / name).read_bytes()
        if len(payload) % 16:
            sys.exit(f'{name}: {len(payload):#x} bytes is not a multiple of 16')
        blk = bytearray(header(BY_NAME[kind], int(addr, 0), len(payload),
                               int(ver, 0), int(variant)))
        guard(n, blk, allow_boot)
        n += 1
        blk += payload
        blk += blk[:0x1C] + b'\0\0\0\0'
        # the last word absorbs the sum: it is the only field the camera does
        # not also read out of the header echo
        struct.pack_into('<I', blk, len(blk) - 4, -wordsum(blk) & 0xffffffff)
        if blk[0x15] == 1:
            scramble(blk, 0x20, len(payload))
        data += blk
        print(f'{name}: kind {kind} -> flash {int(addr, 0) + 0x20:#010x}, block {len(blk):#x}')
    Path(out).write_bytes(data)
    print(f'{out}: {len(data):#x} bytes')


def main():
    args = sys.argv[1:]
    if '-h' in args or '--help' in args:
        print(__doc__)
        return
    opts = {'allow_boot': True} if '--allow-boot-write' in args else {}
    args = [a for a in args if a != '--allow-boot-write']
    try:
        cmd, args = args[0], args[1:]
        fn = {'verify': cmd_verify, 'unpack': cmd_unpack, 'pack': cmd_pack}[cmd]
    except (IndexError, KeyError):
        sys.exit(__doc__)
    if cmd == 'unpack':
        opts = {}
    if any(a.startswith('--') for a in args):
        sys.exit(__doc__)
    try:
        fn(*args, **opts)
    except ValueError as e:
        if 'REFUSED' in str(e):
            e = f'{e}. --allow-boot-write overrides this'
        sys.exit(f'{args[0]}: {e}')


if __name__ == '__main__':
    main()
