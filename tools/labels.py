#!/usr/bin/env python3
"""Redraw the E-M10 (Mark I) v1.4 text-label GUI images in Space Mono Bold.

ISO / WB / flash-value / quality / drive-mode labels are bitmaps of Olympus
lettering. For each type-3 image in block 01 entries 0 and 69 that icons.py
left stock:
  1. OCR it with tesseract (high-confidence words only, a restricted charset);
  2. redraw each text line in Space Mono Bold at the original line's height,
     reusing the original palette slots (per-row fill colour, so the
     gradient "selected" variants keep their bands; 16/17/18 outline), or for
     inverted tiles (white plate, text cut out) the plate and the hole colour;
  3. OCR the redraw and keep it only if it reads back as the same text and
     fits the original's bytes.
Art-filter images (anything reading ART) are left alone.

Run after tools/icons.py, on patched/.
"""
import re, subprocess, sys, tempfile
from collections import Counter
from multiprocessing import Pool
from pathlib import Path
from PIL import Image, ImageFilter

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gui_images as G
import icons as I

ROOT = Path(__file__).resolve().parent.parent
SHADOW = (16, 17, 18)
CHARS = re.compile(r'^[A-Za-z0-9+\-./:± ]+$')
WHITELIST = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-./:'
SAFE_SINGLE = set('PASMGRBNC')

def vocabulary():
    """Every word the camera's labels may legitimately read as."""
    import json, struct as st
    blk = I.STOCK.read_bytes()
    a, size = st.unpack_from('<2I', blk, 8 * 16)            # entry 8: English strings
    text = blk[a - G.FLASH:a - G.FLASH + size].decode('utf-16le', 'replace')
    words = set()
    for s in text.split('\0'):
        s = re.sub(r'@A[0-9A-F]{3}@', ' ', s)
        words.update(w for w in re.split(r'[\s,()]+', s) if w)
    iso = [100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000, 1250, 1600, 2000, 2500,
           3200, 4000, 5000, 6400, 8000, 10000, 12800, 16000, 20000, 25600]
    words.update(map(str, iso))
    words.update(['ISO', 'ISO-A', 'AUTO', 'LOW', 'HI', 'LO', 'MID', 'ON', 'OFF', 'FULL', 'Auto'])
    words.update('1/' + f for f in '1 1.3 1.6 2 2.5 3 4 5 6 8 10 13 16 20 25 32 40 50 64 80 100 128'.split())
    for ev in ('0.3', '0.5', '0.7', '1.0', '1.3', '1.5', '1.7', '2.0', '2.3', '2.5', '2.7', '3.0'):
        words.update([ev, '+' + ev, '-' + ev, ev + 'EV'])
    words.update(['2F', '3F', '5F', '7F', '2STEP', '4STEP', '6STEP', 'STEP', '+RAW', 'RAW',
                  'LF', 'LN', 'MF', 'MN', 'SF', 'SN', 'LSF', 'MSF', 'SSF', 'LB', 'MB', 'SB',
                  '4:3', '16:9', '3:2', '1:1', '3:4', 'My1', 'My2', 'My3', 'My4', 'HDR1', 'HDR2',
                  'HDR', 'BKT', 'AE', 'FL', 'WB', 'FP', 'TTL', 'HP', 'RC', 'AEL', 'AFL', 'C-AF',
                  'S-AF', 'MF', 'TR', 'Tele', 'Wide', 'RESET', 'TIME', 'BULB', 'sRGB', 'Adobe',
                  'ch', 'Fn', 'Fn1', 'Fn2', 'Ye', 'Or', 'NORM', 'HIGH', 'STD', 'NF', 'CWB',
                  'INFO', 'FILE', 'OK', 'HOLD', 'REC', 'SSID', 'Password', 'URL', 'iAUTO',
                  'SCN', 'PENPAL', 'Level', 'TEST', 'LIVE', 'GUIDE', 'Off', 'On'])
    return words

VOCAB = None

def ocr_line(ink, w, y0, y1):
    im = Image.new('L', (w + 12, y1 - y0 + 12), 255)
    for x, y in ink:
        if y0 <= y < y1:
            im.putpixel((x + 6, y - y0 + 6), 0)
    k = max(4, round(64 / (y1 - y0 + 12)))
    im = im.resize((im.width * k, im.height * k), Image.NEAREST).filter(ImageFilter.GaussianBlur(k / 3))
    with tempfile.NamedTemporaryFile(suffix='.png') as f:
        im.save(f.name)
        out = subprocess.run(['tesseract', f.name, '-', '--psm', '7', '-l', 'eng',
                              '-c', 'tessedit_char_whitelist=' + WHITELIST, 'tsv'],
                             capture_output=True, text=True).stdout
    words = []
    for row in out.splitlines()[1:]:
        p = row.split('\t')
        if len(p) < 12 or p[0] != '5' or not p[11].strip():
            continue
        if float(p[10]) < 85:
            return None
        words.append(p[11])
    return ' '.join(words) or None

def ocr(ink, w, h):
    """ink: set of (x, y) pixels -> list of text lines, or None if unsure."""
    global VOCAB
    VOCAB = VOCAB or vocabulary()
    lines = []
    for y0, y1 in bands(ink, w, h):
        t = ocr_line(ink, w, y0, y1)
        if not t or not CHARS.match(t) or any(word not in VOCAB for word in t.split()):
            return None
        lines.append(t)
    if len(lines) == 1 and len(lines[0]) == 1 and lines[0] not in SAFE_SINGLE:
        return None
    if lines in (['Ps'], ['Hi']):        # two letters in a small plate: Space Mono overlaps
        return None
    return lines

def bands(ink, w, h):
    rows = sorted({y for _, y in ink})
    out, start = [], rows[0]
    for a, b in zip(rows, rows[1:] + [None]):
        if b is None or b > a + 1:
            out.append((start, a + 1)); start = b
    return out

def holes(fill, w, h):
    """Non-fill pixels enclosed by the fill (an inverted tile's lettering)."""
    outside, stack = set(), [(x, y) for x in range(w) for y in (0, h - 1)] + \
                             [(x, y) for y in range(h) for x in (0, w - 1)]
    while stack:
        p = stack.pop()
        if p in outside or p in fill or not (0 <= p[0] < w and 0 <= p[1] < h):
            continue
        outside.add(p)
        x, y = p
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    return {(x, y) for x in range(w) for y in range(h)} - fill - outside

def redraw(px, w, h, text, ink, tile, hole_idx):
    used = Counter(p for p in px if p)
    fills = [i for i, _ in used.most_common() if i not in SHADOW]
    row_fill = {}
    for y in range(h):
        c = Counter(px[y * w + x] for x in range(w) if px[y * w + x] not in (0,) + SHADOW)
        row_fill[y] = c.most_common(1)[0][0] if c else fills[0]
    bs = bands(ink, w, h)
    if len(bs) != len(text):
        return None
    cov = Image.new('L', (w, h), 0)
    for (y0, y1), line in zip(bs, text):
        xs = [x for x, y in ink if y0 <= y < y1]
        t = I.text_mask(line, y1 - y0)
        k = min(1, (w - 2) / t.width)
        if k < 0.75:                                # would have to shrink too far
            return None
        t = t.resize((max(1, round(t.width * k)), max(1, round(t.height * k))), Image.LANCZOS)
        cx = (min(xs) + max(xs) + 1) // 2
        cov.paste(t, (max(0, min(w - t.width, cx - t.width // 2)), y1 - t.height), t)
    out = list(px)
    if tile:
        for x, y in ink:                            # close the old holes
            out[y * w + x] = row_fill[y]
        for y in range(h):
            for x in range(w):
                if cov.getpixel((x, y)) >= 128 and out[y * w + x] not in (0,) + SHADOW:
                    out[y * w + x] = hole_idx
        return out
    solid = cov.point(lambda v: 255 if v >= 80 else 0)
    ring1 = solid.filter(ImageFilter.MaxFilter(3))
    for i in range(w * h):
        x, y = i % w, i // w
        v = cov.getpixel((x, y))
        if v >= 80:
            out[i] = row_fill[y]
        elif 16 in used and ring1.getpixel((x, y)):
            out[i] = 16
        else:
            out[i] = 0
    return out

def ink_of(px, w, h):
    fill = {(i % w, i // w) for i, p in enumerate(px) if p and p not in SHADOW}
    if not fill:
        return None
    xs, ys = [x for x, _ in fill], [y for _, y in fill]
    box = (max(xs) - min(xs) + 1) * (max(ys) - min(ys) + 1)
    hl = holes(fill, w, h)
    tile = len(fill) / box > 0.5 and len(hl) > 8
    return (hl if tile else fill), tile

def work(item):
    off, w, h, data = item
    px = G.decode(w, h, 3, data)
    got = ink_of(px, w, h)
    if not got:
        return off, None, 'no ink'
    ink, tile = got
    text = ocr(ink, w, h)
    if not text:
        return off, None, 'unread'
    if any('ART' in t.upper() for t in text):
        return off, None, 'art filter'
    hole_idx = Counter(px[y * w + x] for x, y in ink).most_common(1)[0][0] if tile else None
    new = redraw(px, w, h, text, ink, tile, hole_idx)
    if not new:
        return off, None, 'layout'
    enc = I.encode3(new, w, h)
    if len(enc) > len(data):
        return off, None, 'too big'
    got2 = ink_of(new, w, h)
    if not got2 or ocr(got2[0], w, h) != text:
        return off, None, 'readback'
    return off, (enc, new, px, text), 'ok'

def main():
    stock = I.STOCK.read_bytes()
    blk = bytearray(I.LANG.read_bytes())
    jobs = []
    for e, off, w, h, t, data in G.records(stock):
        if t != 3 or w < 10 or h < 8 or w * h > 160 * 120:
            continue
        if blk[off + 0x1C:off + 0x1C + len(data)] != data:   # already replaced
            continue
        jobs.append((off, w, h, data))
    with Pool() as pool:
        res = pool.map(work, jobs, chunksize=8)
    why = Counter(r[2] for r in res)
    sheet = []
    sizes = {o: (w, h, len(d)) for o, w, h, d in jobs}
    for off, got, _ in res:
        if got:
            enc, new, old, text = got
            n = sizes[off][2]
            blk[off + 0x1C:off + 0x1C + n] = enc.ljust(n, b'\0')
            sheet.append((old, new, *sizes[off][:2], ' / '.join(text)))
    I.LANG.write_bytes(blk)
    print(f'Space Mono labels: {why["ok"]} of {len(jobs)} redrawn;', dict(why))
    preview(sheet)

def preview(items, path=ROOT / 'patched/labels-preview.png'):
    from PIL import ImageDraw
    code = (ROOT / 'patched/OLY_E_113_1400.dissected/00.main-code-01.bin').read_bytes()
    pal = G.palette(code)
    cw, ch, cols = 280, 64, 6
    im = Image.new('RGBA', (cw * cols, ch * ((len(items) + cols - 1) // cols)), (13, 24, 31, 255))
    dr = ImageDraw.Draw(im)
    for k, (old, new, w, h, text) in enumerate(items):
        x, y = (k % cols) * cw, (k // cols) * ch
        for j, px in enumerate((old, new)):
            g = G.image(w, h, px, pal); g.thumbnail((cw // 2 - 6, ch - 14))
            im.alpha_composite(g, (x + j * (cw // 2), y + 2))
        dr.text((x + 2, y + ch - 12), text[:40], fill=(144, 140, 170, 255))
    im.save(path)
    print(f'preview: {path.relative_to(ROOT)} (stock left, new right)')

if __name__ == '__main__':
    main()
