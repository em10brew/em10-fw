#!/usr/bin/env python3
"""Replace the E-M10 (Mark I) v1.4 menu font's ASCII glyphs with Space Mono Bold.

Block 01 entries 35..68 are the per-language menu fonts, each loaded to RAM at
0xBFCAA020. 31 of them start with the same 94 ASCII glyphs (0x20..0x7D) at
entry offsets 0x5C..0x2760, indexed by a {u16 width, u16 height, u32 RAM ptr}
table. Each glyph is a 4-byte descriptor (height-1 in 10 bits, width-1 in 10
bits, type 0x09) followed by nibble RLE: high nibble = coverage level 0/4/8/C,
low nibble = run-1; high nibble 1 = transparent run of low+17. Cells are 32 px
tall with the baseline on row 25; the renderer adds its own letter spacing.
Entries 36, 37 and 51 are separate sparse fonts (29/24 px) and stay stock.

Run after tools/patch.py, which refreshes patched/ from unpacked/.
"""
import struct, sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
STOCK = ROOT / 'unpacked/OLY_E_113_1400.dissected/01.main-lang.bin'
LANG = ROOT / 'patched/OLY_E_113_1400.dissected/01.main-lang.bin'
TTF = Path.home() / '.local/share/fonts/adabit/SpaceMono-Bold.ttf'

FLASH = 0x41500000          # block 01 load address (entry table holds flash addrs)
RAM = 0xBFCAA020            # where every language font entry is loaded
FIRST, END = 0x5C, 0x2760   # stock ASCII glyph stream inside each entry
FONTS = [e for e in range(35, 69) if e not in (36, 37, 51)]
CELL_W, CELL_H, BASELINE = 12, 32, 25
PITCH = 14                  # CELL_W + the renderer's ~2 px spacing
LEVELS = (0x0, 0x4, 0x8, 0xC)

def entries(blk):
    return [struct.unpack_from('<4I', blk, i * 16) for i in range(70)]

def glyph_bitmap(font, ch):
    im = Image.new('L', (CELL_W, CELL_H), 0)
    dr = ImageDraw.Draw(im)
    adv = font.getlength(ch)
    dr.text(((CELL_W - adv) / 2, BASELINE + 1), ch, font=font, fill=255, anchor='ls')
    # 4 coverage levels, like the stock glyphs
    return [[LEVELS[round(im.getpixel((x, y)) * 3 / 255)] for x in range(CELL_W)]
            for y in range(CELL_H)]

def encode(rows):
    w, h = len(rows[0]), len(rows)
    out = bytearray([(h - 1) & 0xFF, ((h - 1) >> 8) & 3 | ((w - 1) & 0xF) << 4,
                     ((w - 1) >> 4) & 0x3F, 0x09])
    # runs never cross a row: the OSD font engine restarts its count per row
    for px in rows:
        i = 0
        while i < len(px):
            c, n = px[i], 1
            while i + n < len(px) and px[i + n] == c and n < (32 if c == 0 else 16):
                n += 1
            out.append(0x10 | (n - 17) if n > 16 else c << 4 | (n - 1))
            i += n
    return bytes(out)

def decode(buf, off):
    h = (buf[off] | (buf[off + 1] & 3) << 8) + 1
    w = ((buf[off + 1] >> 4) | (buf[off + 2] & 0x3F) << 4) + 1
    px, j = [], off + 4
    while len(px) < w * h:
        b = buf[j]; j += 1
        px += [0] * ((b & 15) + 17) if b >> 4 == 1 else [b >> 4] * ((b & 15) + 1)
    assert len(px) == w * h, 'run crosses glyph end'
    return w, h, [px[r * w:(r + 1) * w] for r in range(h)]

def main():
    stock, blk = STOCK.read_bytes(), bytearray(LANG.read_bytes())
    font = ImageFont.truetype(str(TTF), round(PITCH * 1000 / 612, 2))
    chars = [chr(c) for c in range(0x20, 0x7E)]
    stream, ptrs = bytearray(), []
    for ch in chars:
        g = encode(glyph_bitmap(font, ch))
        ptrs.append(RAM + FIRST + len(stream))
        stream += g
        assert decode(g, 0)[2] == glyph_bitmap(font, ch)
    if len(stream) > END - FIRST:
        sys.exit(f'new ASCII glyphs need {len(stream)} bytes, only {END - FIRST} available')
    ref = None
    for e in FONTS:
        a, size = entries(blk)[e][:2]
        o = a - FLASH
        ent = bytes(stock[o:o + size])
        if blk[o:o + size] != ent:
            sys.exit(f'entry {e} in patched/ is not stock; rerun tools/patch.py first')
        ref = ref or ent[FIRST:END]
        t = ent.find(struct.pack('<I', RAM + FIRST)) - 4
        old = [struct.unpack_from('<HHI', ent, t + i * 8) for i in range(94)]
        if ent[FIRST:END] != ref or any(h != CELL_H for _, h, _ in old) or old[0][2] != RAM + FIRST:
            sys.exit(f'entry {e}: ASCII glyph block does not match the expected layout')
        blk[o + FIRST:o + END] = bytes(stream).ljust(END - FIRST, b'\0')
        for i, p in enumerate(ptrs):
            struct.pack_into('<HHI', blk, o + t + i * 8, CELL_W, CELL_H, p)
    LANG.write_bytes(blk)
    print(f'Space Mono Bold: {len(chars)} glyphs, {len(stream)} of {END - FIRST} bytes, '
          f'{len(FONTS)} language fonts')
    preview(stock, blk)

def preview(stock, blk):
    a = entries(stock)[42][0] - FLASH     # English
    def line(buf, s, y, im):
        t = buf.find(struct.pack('<I', RAM + FIRST), a) - 4
        x = 8
        for ch in s:
            w, _, p = struct.unpack_from('<HHI', buf, t + (ord(ch) - 0x20) * 8)
            gw, gh, rows = decode(buf, a + p - RAM)
            for yy, r in enumerate(rows):
                for xx, c in enumerate(r):
                    if c:
                        v = c * 17
                        im.putpixel((x + xx, y + yy), (v * 0xE0 // 255, v * 0xDE // 255, v * 0xF4 // 255))
            x += w + 2
    texts = ['Shooting Menu 1', 'Card Setup  Reset/Myset', 'Picture Mode  Image Aspect',
             'Digital Tele-converter  Off  4:3', 'ISO AUTO  WB AUTO  S-AF  F5.6  1/250']
    im = Image.new('RGB', (560, 2 * len(texts) * 34 + 24), (0x0D, 0x18, 0x1F))
    for k, s in enumerate(texts):
        line(stock, s, 8 + k * 34, im)
        line(blk, s, 16 + (len(texts) + k) * 34, im)
    im.save(ROOT / 'patched/font-preview.png')
    print('preview: patched/font-preview.png (stock top, Space Mono bottom)')

if __name__ == '__main__':
    main()
