#!/usr/bin/env python3
"""Swap the E-M10 (Mark I) v1.4 scene-mode pictogram tiles for Material Symbols.

The scene icons are inverted tiles: a plate in the fill colour with the
pictogram cut out in the hole colour. One 54x54 set is labelled by hand; every
other tile is matched to it by the shape of its cut-out and only replaced on a
confident match. The plate keeps its stock shape; the old cut-out is closed
and the Material glyph is cut in its place, in the same hole colour.

Run after tools/labels.py, on patched/.
"""
import sys
from collections import Counter
from pathlib import Path
import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gui_images as G
import icons as I
import labels as L

REF = {0x44f98: 'face_2', 0x4553c: 'face_3', 0x45ab8: 'landscape', 0x45fd8: 'mode_night',
       0x4655c: 'bedtime', 0x46af8: 'directions_run', 0x47070: 'candle', 0x47614: 'wb_twilight',
       0x47b70: 'celebration', 0x481bc: 'description', 0x487a8: 'ac_unit', 0x492cc: 'panorama',
       0x49d70: 'nature_people', 0x4a2cc: 'child_care', 0x4b430: 'back_hand',
       0x4ba54: 'local_florist', 0x4bfd8: 'emoji_nature'}

def cutout(px, w, h):
    fill = {(i % w, i // w) for i, p in enumerate(px) if p and p not in L.SHADOW}
    if not fill:
        return None
    xs, ys = [x for x, _ in fill], [y for _, y in fill]
    ink = L.holes(fill, w, h)            # scene pictograms can cover most of the plate
    if len(ink) < 20 or len(fill) / ((max(xs) - min(xs) + 1) * (max(ys) - min(ys) + 1)) < 0.3:
        return None
    m = np.zeros((h, w), bool)
    for x, y in ink:
        m[y, x] = True
    ys, xs = np.nonzero(m)
    c = m[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    return ink, np.array(Image.fromarray((c * 255).astype('uint8')).resize((24, 24), Image.BILINEAR)) > 127

def render(px, w, h, ink, name):
    solid = {(i % w, i // w) for i, p in enumerate(px) if p}
    plate = solid | L.holes(solid, w, h)
    # interior = plate pixels at least 2 px from its edge: wipe it clean, so
    # no anti-aliasing from the old pictogram survives
    inner = {(x, y) for x, y in plate
             if all((x + dx, y + dy) in plate for dx in (-2, 0, 2) for dy in (-2, 0, 2))}
    fill = [(x, y) for x, y in plate if px[y * w + x] and px[y * w + x] not in L.SHADOW]
    xs, ys = [x for x, _ in fill], [y for _, y in fill]
    x0, x1, y0, y1 = min(xs), max(xs) + 1, min(ys), max(ys) + 1
    hole = Counter(px[y * w + x] for x, y in ink).most_common(1)[0][0]
    out = list(px)
    plate_fill = Counter(px[y * w + x] for x, y in fill).most_common(1)[0][0]
    for x, y in inner:
        row = Counter(px[y * w + xx] for xx in range(w) if px[y * w + xx] not in (0,) + L.SHADOW)
        out[y * w + x] = row.most_common(1)[0][0] if row else plate_fill
    m = 0.16                                            # keep clear of the plate edge
    bw, bh = x1 - x0, y1 - y0
    svg_w, svg_h = round(bw * (1 - 2 * m)), round(bh * (1 - 2 * m))
    g = I.icon_mask(name, svg_w, svg_h, fill=True)     # solid, like the stock silhouettes
    gx, gy = x0 + (bw - g.width) // 2, y0 + (bh - g.height) // 2
    for y in range(g.height):
        for x in range(g.width):
            if g.getpixel((x, y)) >= 110 and (gx + x, gy + y) in inner:
                out[(gy + y) * w + gx + x] = hole
    return out

def main():
    stock = I.STOCK.read_bytes()
    blk = bytearray(I.LANG.read_bytes())
    recs = {off: (w, h, t, data) for e, off, w, h, t, data in G.records(stock)}
    ref = {}
    for off, name in REF.items():
        w, h, t, data = recs[off]
        ref[name] = cutout(G.decode(w, h, t, data), w, h)[1]
    done, sheet = 0, []
    for off, (w, h, t, data) in recs.items():
        if t != 3 or w < 24 or h < 24 or w > 80 or h > 80:
            continue
        if blk[off + 0x1C:off + 0x1C + len(data)] != data:
            continue
        px = G.decode(w, h, t, data)
        got = cutout(px, w, h)
        if not got:
            continue
        ink, m = got
        sc = sorted(((np.logical_and(m, v).sum() / max(1, np.logical_or(m, v).sum()), n)
                     for n, v in ref.items()), reverse=True)
        if sc[0][0] < 0.75 or sc[0][0] - sc[1][0] < 0.15 or not 0.8 <= w / h <= 1.25:
            continue
        new = render(px, w, h, ink, sc[0][1])
        enc = I.encode3(new, w, h)
        if len(enc) > len(data):
            continue
        assert G.decode3(enc, w, h)[0] == new
        blk[off + 0x1C:off + 0x1C + len(data)] = enc.ljust(len(data), b'\0')
        sheet.append((px, new, w, h, sc[0][1]))
        done += 1
    I.LANG.write_bytes(blk)
    print(f'Material scene tiles: {done} replaced')
    L.preview(sheet, I.ROOT / 'patched/tiles-preview.png')

if __name__ == '__main__':
    main()
