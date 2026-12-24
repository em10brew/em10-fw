#!/usr/bin/env python3
"""Decode the E-M10 (Mark I) v1.4 GUI images in block 01 (entries 0 and 69).

Each image is a 0x1C header (..., u32 size @+0x0C, u32 RAM ptr @+0x10) whose
last 4 bytes are the OSD descriptor: height-1 (10 bits), width-1 (10 bits),
then a type byte (low 3 bits). Pixel formats:
  type 3: little-endian 64-bit words, six 10-bit codes each in bits 0..59
          (top 4 bits unused); code = palette index << 2 | (run - 1). A final
          half word is zero-padded.
  type 1/2: nibble RLE, high nibble = colour, low nibble = run - 1; in type 1
          high nibble 1 is a transparent run of low + 17.
Usage: gui_images.py [OUTDIR]  -> one PNG per image plus contact sheets.
"""
import re, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANG = ROOT / 'unpacked/OLY_E_113_1400.dissected/01.main-lang.bin'
CODE = ROOT / 'unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin'
FLASH, CODE_BASE, PAL_DESC = 0x41500000, 0x7D991020, 0x7E56C30C
HEADER = re.compile(rb'(?s)....[\x00-\xff][\x00-\x03][\x01\x02\x04\x08\x10\x18\x20]\x00'
                    rb'\x00\x00\x00\x00....[\x00-\xff][\x00-\xff][\x00-\xff][\xa0-\xbf]\x00\x00\x00\x00')
STORES = (0, 69)

def desc(b):
    return ((b[1] >> 4) | (b[2] & 0x3F) << 4) + 1, (b[0] | (b[1] & 3) << 8) + 1, b[3] & 7

def records(blk):
    """Yield (entry, offset, width, height, type, data) for every image."""
    for e in STORES:
        a, size = struct.unpack_from('<2I', blk, e * 16)
        lo, hi = a - FLASH, a - FLASH + size
        heads = [m.start() for m in HEADER.finditer(blk, lo, hi)]
        for h, nxt in zip(heads, heads[1:] + [hi]):
            w, ht, t = desc(blk[h + 0x18:h + 0x1C])
            yield e, h, w, ht, t, blk[h + 0x1C:nxt]

def decode3(data, w, h):
    data = data + b'\0' * (-len(data) % 8)
    px, i = [], 0
    while len(px) < w * h:
        v = struct.unpack_from('<Q', data, i)[0]; i += 8
        for k in range(6):
            c = (v >> (10 * k)) & 0x3FF
            px += [c >> 2] * ((c & 3) + 1)
    return px[:w * h], i

def decode_rle(data, w, h, t):
    px, i = [], 0
    while len(px) < w * h:
        b = data[i]; i += 1
        px += [0] * ((b & 15) + 17) if t == 1 and b >> 4 == 1 else [b >> 4] * ((b & 15) + 1)
    return px[:w * h], i

def decode(w, h, t, data):
    return decode3(data, w, h)[0] if t == 3 else decode_rle(data, w, h, t)[0]

def palette(code, pid=2):
    u32 = lambda a: struct.unpack_from('<I', code, a - CODE_BASE)[0]
    p = u32(PAL_DESC + (pid - 1) * 0x408 + 4)
    return [u32(p + i * 4) for i in range(256)]

def image(w, h, px, pal):
    from PIL import Image
    im = Image.new('RGBA', (w, h))
    im.putdata([((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24) for c in (pal[i] for i in px)])
    return im

def main(out):
    from PIL import Image, ImageDraw
    out.mkdir(parents=True, exist_ok=True)
    blk, pal = LANG.read_bytes(), palette(CODE.read_bytes())
    small, n = [], 0
    for e, off, w, h, t, data in records(blk):
        im = image(w, h, decode(w, h, t, data), pal)
        name = f'{e:02d}_{off:07x}_{w}x{h}_t{t}.png'
        im.save(out / name)
        if w <= 96 and h <= 96:
            small.append((name, im))
        n += 1
    cell, cols = 104, 16
    for s in range(0, len(small), cols * 10):
        chunk = small[s:s + cols * 10]
        sheet = Image.new('RGBA', (cols * cell, ((len(chunk) + cols - 1) // cols) * (cell + 12)), (13, 24, 31, 255))
        dr = ImageDraw.Draw(sheet)
        for k, (name, im) in enumerate(chunk):
            x, y = (k % cols) * cell, (k // cols) * (cell + 12)
            sheet.alpha_composite(im, (x + (cell - im.width) // 2, y + (cell - im.height) // 2))
            dr.text((x + 2, y + cell), name[3:10], fill=(144, 140, 170, 255))
        sheet.save(out / f'sheet_{s // (cols * 10):02d}.png')
    print(f'{n} images, {len(small)} on {((len(small) + cols * 10 - 1) // (cols * 10))} sheets in {out}')

if __name__ == '__main__':
    main(Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'build/gui')
