#!/usr/bin/env python3
"""The GUI image stores of block 01 (entries 0 and 69), addressed the way the
firmware does: by the RAM pointer of an image's descriptor.

Each store is loaded whole, so a pointer maps straight onto the file
(STORES: entry, file offset, RAM address). An image is its 4-byte OSD
descriptor (height-1 in 10 bits, 2 spare, width-1 in 10 bits, type byte)
and run-length pixels, padded to 4 bytes and followed by a 0x18-byte record
{u16 0xE, u16, u16, u16 bpp, u32 0, u32 bytes, u32 RAM ptr, u32 0} that
describes the image before it. (gui_images.py reads that record as a header
of the image after it, which gives the right pixels and the neighbour's
pointer.) Pixel formats are gui_images.py's; a type 3 stream may end on a
half word when the last pixels fall in its first three codes.
"""
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STOCK = ROOT / 'unpacked/OLY_E_113_1400.dissected/01.main-lang.bin'
LANG = ROOT / 'patched/OLY_E_113_1400.dissected/01.main-lang.bin'
STORES = ((0, 0x7E0, 0xBF06A000, 0x3D8800), (69, 0x9385E0, 0xBF46A000, 0x39A600))


def offset(ptr):
    """File offset of the descriptor the firmware reads at RAM ptr."""
    for _, lo, ram, size in STORES:
        if ram <= ptr < ram + size:
            return lo + ptr - ram
    return None


def pointer(off):
    for _, lo, ram, size in STORES:
        if lo <= off < lo + size:
            return ram + off - lo
    return None


def desc(b):
    """(width, height, type byte) of a descriptor."""
    return ((b[1] >> 4) | (b[2] & 0x3F) << 4) + 1, (b[0] | (b[1] & 3) << 8) + 1, b[3]


def mkdesc(w, h, t):
    return bytes([(h - 1) & 0xFF, ((h - 1) >> 8) & 3 | ((w - 1) & 0xF) << 4, ((w - 1) >> 4) & 0x3F, t])


def decode(blk, off):
    """(w, h, type, pixels, bytes used after the descriptor) of the image at off."""
    w, h, t = desc(blk[off:off + 4])
    px, i, n = [], off + 4, w * h
    if t & 7 == 3:
        while len(px) < n:
            v = struct.unpack_from('<Q', blk, i)[0]
            i += 8
            for k in range(6):
                c = (v >> (10 * k)) & 0x3FF
                px += [c >> 2] * ((c & 3) + 1)
                if len(px) >= n:
                    if k < 3:
                        i -= 4
                    break
    elif t == 1:
        while len(px) < n:
            b = blk[i]
            i += 1
            px += [b >> 2 & 3] * ((b & 3) + 1) + [b >> 6] * ((b >> 4 & 3) + 1)
    elif t & 8:
        while len(px) < n:
            b = blk[i]
            i += 1
            px += [b >> 6] * ((b & 63) + 1)
    else:
        while len(px) < n:
            b = blk[i]
            i += 1
            px += [b >> 4] * ((b & 15) + 1)
    return w, h, t, px[:n], i - off - 4


def room(blk, off):
    """Bytes an image at off may use after its descriptor: its own, padded to
    the record that follows."""
    used = decode(blk, off)[4]
    return ((off + 4 + used + 3) & ~3) - off - 4


def encode3(px, w, h):
    """Type 3; runs never cross a row (the OSD engine draws row by row)."""
    codes = []
    for y in range(h):
        row, x = px[y * w:(y + 1) * w], 0
        while x < w:
            c, n = row[x], 1
            while x + n < w and n < 4 and row[x + n] == c:
                n += 1
            codes.append(c << 2 | (n - 1))
            x += n
    out = bytearray()
    for i in range(0, len(codes), 6):
        part = codes[i:i + 6]
        word = struct.pack('<Q', sum(c << (10 * k) for k, c in enumerate(part)))
        out += word[:4] if len(part) <= 3 else word
    return bytes(out)


def encode2(px, w, h):
    """Type 2: 4-bit colour, runs of up to 16, never across a row."""
    out = bytearray()
    for y in range(h):
        row, x = px[y * w:(y + 1) * w], 0
        while x < w:
            c, n = row[x], 1
            while x + n < w and n < 16 and row[x + n] == c:
                n += 1
            out.append(c << 4 | (n - 1))
            x += n
    return bytes(out)


def encode(px, w, h, t):
    if t == 1:
        return encode1(px, w, h)
    return encode3(px, w, h) if t & 7 == 3 else encode2(px, w, h)


def walk1(blk, seed=0x3B8048):
    """Yield the offsets of the type 1 icon set in entry 0 (254 images: the
    2-bit button badges, symbols and per-language "Back MENU" labels). Here
    the record after an image is 12 bytes, {u16 w, u16 h, u32 its RAM ptr,
    u32 0}; seed is any image of the set (the MENU badge)."""
    def record(off):
        try:
            w, h, t, _, used = decode(blk, off)
        except (IndexError, struct.error):
            return None
        rec = (off + 4 + used + 3) & ~3
        if t != 1 or struct.unpack_from('<HHII', blk, rec) != (w, h, pointer(off), 0):
            return None
        return rec
    off = seed
    while True:
        w, h, ptr, z = struct.unpack_from('<HHII', blk, off - 12)
        prev = offset(ptr)
        if z or prev is None or not record(prev):
            break
        off = prev
    while (rec := record(off)):
        yield off
        off = rec + 12


def encode1(px, w, h):
    """Type 1: 4-bit codes (2-bit colour, 2-bit run), two to a byte, low
    nibble first. Runs never cross a row, but the codes do not restart per
    row: one byte may end a row and start the next."""
    codes = []
    for y in range(h):
        row, x = px[y * w:(y + 1) * w], 0
        while x < w:
            c, n = row[x], 1
            while x + n < w and n < 4 and row[x + n] == c:
                n += 1
            codes.append(c << 2 | (n - 1))
            x += n
    codes += [0] * (len(codes) & 1)
    return bytes(codes[i] | codes[i + 1] << 4 for i in range(0, len(codes), 2))


def walk(blk):
    """Yield (entry, offset, w, h, type) for every image the 0x18-byte records
    chain together. A store has stretches that are not images (pointer
    tables, the type 1 set); after one the walk picks the chain up again at
    the next record that checks out."""
    import re
    head = re.compile(rb'(?s)\x0e\x00..(?:..)[\x01\x02\x04\x08\x10\x18\x20]\x00\x00\x00\x00\x00')
    for e, lo, ram, size in STORES:
        off, end = lo + (0x14 if e == 0 else 0), lo + size - 0x20
        while off < end:
            ok = False
            try:
                w, h, t, _, used = decode(blk, off)
                rec = (off + 4 + used + 3) & ~3
                nbytes, ptr = struct.unpack_from('<II', blk, rec + 12)
                ok = ptr == ram + off - lo and (nbytes + 3) & ~3 == rec - off
            except (IndexError, struct.error):
                pass
            if ok:
                yield e, off, w, h, t
                off = rec + 0x18
                continue
            m = head.search(blk, off + 4, end)
            if not m:
                break
            off = m.start() + 0x18
