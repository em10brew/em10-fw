#!/usr/bin/env python3
"""blocks.py unpack FILE.BIN DIR          the update file's blocks, as oly_fw_manip names them
blocks.py pack STOCK.BIN DISSECTED OUT  the stock file with these blocks in place of its own

The same files as `oly_fw_manip.exe --unpack` and `--pack` without wine:
DIR/OLY_E_113_1400.dissected/*.bin and DIR/OLY_E_113_1400.xml, which patch.py,
em10emu and pack.sh read. Every block goes through cardfw.py's checks, the ones
the camera's card updater runs."""
import struct, sys
from pathlib import Path
import cardfw

NAME = 'OLY_E_113_1400'
FILES = {0: 'main-code-01', 1: 'main-lang', 6: 'main-b106'}    # by section kind
INVERT = bytes(255 - i for i in range(256))


def descramble(buf, off, n):
    """cardfw.descramble a column at a time: 70 MB in half a second"""
    src, out = bytes(buf[off:off + n]), bytearray(n)
    for q, perm in enumerate(cardfw.PERM):
        for i in range(4):
            out[4 * q + i::16] = src[4 * q + perm[i]::16]
    buf[off:off + n] = out.translate(INVERT)


def scramble(buf, off, n):
    src, out = bytes(buf[off:off + n]).translate(INVERT), bytearray(n)
    for q, perm in enumerate(cardfw.PERM):
        for i in range(4):
            out[4 * q + perm[i]::16] = src[4 * q + i::16]
    buf[off:off + n] = out


def blocks(data):
    """(file name, the whole descrambled block) for each one"""
    cardfw.descramble = descramble
    for n, blk, _ in cardfw.blocks(data):
        yield f'{n:02}.{FILES[blk[0x14]]}.bin', blk


def unpack(data, out):
    out = Path(out)
    dis = out / f'{NAME}.dissected'
    dis.mkdir(parents=True, exist_ok=True)
    xml = ['<?xml version="1.0" ?>', '<olympus_fw>']
    for name, blk in blocks(data):
        (dis / name).write_bytes(blk[0x20:-0x20])
        addr, size = struct.unpack_from('<II', blk, 8)
        version, = struct.unpack_from('<H', blk, 0x10)
        flags, = struct.unpack_from('<H', blk, 0x14)
        xml.append(f'    <block sig="{blk[:2].hex()}" model="{blk[2:4].hex()}" addr="{addr:08x}" len="{size:08x}" '
                   f'version="{version:04x}" flags="{flags:04x}" file=".\\{NAME}.dissected\\{name}" />')
    (out / f'{NAME}.xml').write_text('\n'.join(xml + ['</olympus_fw>', '']), newline='\r\n')
    return dis


def pack(stock, dissected):
    out = bytearray()
    for name, blk in blocks(stock):
        new = (Path(dissected) / name).read_bytes()
        if len(new) != len(blk) - 0x40:
            raise ValueError(f'{name}: {len(new):#x} bytes, the block holds {len(blk) - 0x40:#x}')
        blk[0x20:-0x20] = new
        blk[-4:] = bytes(4)
        struct.pack_into('<I', blk, len(blk) - 4, -cardfw.wordsum(blk) & 0xffffffff)
        if blk[0x15] == 1:
            scramble(blk, 0x20, len(new))
        out += blk
    for _ in blocks(out):       # raises if the camera would refuse it
        pass
    return out


if __name__ == '__main__':
    try:
        if sys.argv[1:2] == ['unpack'] and len(sys.argv) == 4:
            print(unpack(Path(sys.argv[2]).read_bytes(), sys.argv[3]))
        elif sys.argv[1:2] == ['pack'] and len(sys.argv) == 5:
            Path(sys.argv[4]).write_bytes(pack(Path(sys.argv[2]).read_bytes(), sys.argv[3]))
        else:
            sys.exit(__doc__)
    except ValueError as e:
        sys.exit(f'{sys.argv[2]}: {e}')
