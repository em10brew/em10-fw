#!/usr/bin/env python3
"""Redraw the E-M10 (Mark I) v1.4 GUI chrome flat: cursor bars, popups, panel
cells, plates and frames as borderless squircles in the adabit palette.

The stock chrome is bitmaps: bevelled gradient bars with a light outline
(the cursor in every menu and list), dark boxes with a 1 px outline (value
popups), gradient cell grids (the Super Control Panel) and their lime
"selected" twins, square button badges. Each image keeps its size and its
place in the store and is re-encoded in its own bytes, so nothing moves and
no code changes:

  upper-layer images (type 3) are painted in the opaque entries below 128 of
  the palette their screen loads (9 the menus, 45 the Super Control Panel,
  48 the mode guides), nearest colour per pixel, edges blended over base:
  the display controller reads only an index's low 7 bits, so the entries
  above 127 a palette has are out of reach;
  panel-layer images (type 2, 16 colours) stay in the codes every panel
  palette has: 0 clear, 1-3 the see-through plate at 33/53/73 %, 4 opaque.

Corners are superellipses (exponent 2**2.2, the house corner-shape). The one
outline left is the focus ring: 3 px of iris on the bar or cell that has the
cursor, which is also what tells it from a selection without focus.

Run after tools/tiles.py and tools/theme.py, on patched/.
"""
import sys
from collections import Counter
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gui_images as GI
import guistore as G
import theme

ROOT = Path(__file__).resolve().parent.parent
N = 2 ** 2.2                # superellipse exponent
SS = 4                      # samples per pixel and axis
RING = 3


def cover(w, h, box, r, grow=0.0):
    """Coverage (h x w floats, 0..1) of the superellipse-cornered rectangle
    box = (x0, y0, x1, y1), x1/y1 exclusive, shrunk by -grow on every side."""
    x0, y0, x1, y1 = (box[0] - grow, box[1] - grow, box[2] + grow, box[3] + grow)
    r = max(0.5, min(r + grow, (x1 - x0) / 2, (y1 - y0) / 2))
    xs = (np.arange(w * SS) + 0.5) / SS
    ys = (np.arange(h * SS) + 0.5) / SS
    dx = np.maximum(np.maximum(x0 + r - xs, xs - (x1 - r)), 0) / r
    dy = np.maximum(np.maximum(y0 + r - ys, ys - (y1 - r)), 0) / r
    inside = (dx[None, :] ** N + dy[:, None] ** N) <= 1
    inside &= ((xs >= x0) & (xs <= x1))[None, :] & ((ys >= y0) & (ys <= y1))[:, None]
    return inside.reshape(h, SS, w, SS).mean(axis=(1, 3))


class Paint:
    """Straight-alpha RGBA canvas; shapes are laid over each other by coverage."""

    def __init__(self, w, h):
        self.rgb = np.zeros((h, w, 3))
        self.a = np.zeros((h, w))

    def over(self, cov, rgb, alpha=1.0):
        s = cov * alpha
        out = s + self.a * (1 - s)
        nz = out > 0
        mixed = (np.asarray(rgb, float)[None, None, :] * s[..., None] + self.rgb * (self.a * (1 - s))[..., None])
        self.rgb[nz] = mixed[nz] / out[nz][:, None]
        self.a = out

    def pick(self, cands):
        """Nearest candidate {index: (r, g, b, a)} per pixel, compared premultiplied."""
        idx = np.array(list(cands))
        c = np.array([cands[i] for i in idx], float)
        cp = np.concatenate([c[:, :3] * c[:, 3:4] / 255, c[:, 3:4]], axis=1)
        px = np.concatenate([self.rgb * self.a[..., None], self.a[..., None] * 255], axis=2)
        d = ((px[:, :, None, :] - cp[None, None, :, :]) ** 2).sum(axis=3)
        return idx[d.argmin(axis=2)].ravel().tolist()

    def pick_over(self, pid, bg='base'):
        """Index per pixel from palette pid's inks: clear where the shapes
        cover under an eighth, else the nearest ink to the shapes laid over bg."""
        ink = inks(pid)
        idx = np.array(list(ink))
        c = np.array([ink[i][:3] for i in idx], float)
        a = self.a[..., None]
        px = self.rgb * a + np.asarray(T[bg], float)[None, None, :] * (1 - a)
        d = ((px[:, :, None, :] - c[None, None, :, :]) ** 2).sum(axis=3)
        out = idx[d.argmin(axis=2)]
        out[self.a < 0.125] = 0
        return out.ravel().tolist()


T = theme.T
MENU, SCP, GUIDE = 9, 45, 48
# entries the firmware rewrites while a screen is up (seen in the emulator)
RUNTIME = {MENU: {1, 2, 3, 84, 85, 87, 89, 90, 91, 98, 99, 101, 102, 103},
           SCP: {28, 29, 30, 37, 38, 39}, GUIDE: {28, 29, 30}}
_inks = {}


def inks(pid):
    """{index: (r, g, b, a)} that art drawn through palette pid may use:
    the opaque entries 1-127 the firmware leaves alone."""
    if pid not in _inks:
        pal = GI.palette(theme.CODE.read_bytes(), pid)
        _inks[pid] = {i: ((w >> 16) & 255, (w >> 8) & 255, w & 255, w >> 24) for i, w in enumerate(pal[:128])
                      if i and w >> 24 == 0xFF and i not in RUNTIME.get(pid, ())}
    return _inks[pid]


PLATE = T['overlay']
# what the panel palettes hold in the codes all of them share
PANEL = {0: (0, 0, 0, 0), 1: (*PLATE, 0x55), 2: (*PLATE, 0x88), 3: (*PLATE, 0xBB), 4: (*T['base'], 0xFF)}


def bbox(px, w, h, skip=(0,)):
    a = np.array(px).reshape(h, w)
    m = ~np.isin(a, skip)
    ys, xs = np.nonzero(m)
    return int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1


def components(mask):
    """Bounding boxes of the 4-connected regions of a boolean array."""
    h, w = mask.shape
    seen = np.zeros_like(mask)
    out = []
    for y0 in range(h):
        for x0 in range(w):
            if not mask[y0, x0] or seen[y0, x0]:
                continue
            stack, box = [(y0, x0)], [x0, y0, x0, y0]
            seen[y0, x0] = True
            while stack:
                y, x = stack.pop()
                box = [min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y)]
                for yy, xx in ((y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)):
                    if 0 <= yy < h and 0 <= xx < w and mask[yy, xx] and not seen[yy, xx]:
                        seen[yy, xx] = True
                        stack.append((yy, xx))
            out.append((box[0], box[1], box[2] + 1, box[3] + 1))
    return out


# ---- the families: test(codes, type, w, h, px) and draw(px, w, h) -> px ----

CURSOR = {39, 50, 51, 52, 53, 54, 55, 56, 57, 105, 109, 111}
CURSOR_LIT = {37, 39, 40, 41, 42, 43, 44, 48, 49, 107, 111, 113}


def bar(fill, ring, pid=MENU):
    def draw(px, w, h):
        box = bbox(px, w, h)
        r = min(16, (box[3] - box[1]) / 2 - 2)
        p = Paint(w, h)
        p.over(cover(w, h, box, r), T[ring])
        p.over(cover(w, h, box, r, -RING), T[fill])
        return p.pick_over(pid)
    return draw


def plate(code, edge, r, own=(), bleed=False):
    """A see-through panel-layer plate in `code`, its edge stepped through the
    fainter codes; the stock outline and shadow ring go. With bleed the plate
    runs to the image's sides, which saves the two margin runs of each row."""
    def draw(px, w, h):
        box = bbox(px, w, h)
        if bleed:
            box = (0, box[1], w, box[3])
        cands = {c: PANEL[c] for c in (0, *edge, code) if c in PANEL}
        cands.update(own)
        p = Paint(w, h)
        p.over(cover(w, h, box, min(r, (box[3] - box[1]) / 2 - 1)), cands[code][:3], cands[code][3] / 255)
        return p.pick(cands)
    return draw


def plates(code, edge, radii, own=()):
    """The same plate from the roundest down: these images are stored with
    no byte to spare, and every corner row costs a run or two more."""
    return [plate(code, e, r, own, b) for r in radii for b in (False, True) for e in (edge, edge[-1:])]


def title(fill, pid=SCP):
    """The title band across the top of a panel: opaque, so a new title
    still covers the old one, with the panel's top corners."""
    def draw(px, w, h):
        p = Paint(w, h)
        p.over(cover(w, h, (0, 0, w, h + 40), 16), T[fill])
        return p.pick_over(pid)
    return draw


def recode(code):
    def draw(px, w, h):
        return [code if v else 0 for v in px]
    return draw


def remap(fill, glyph, r, box=None, pid=MENU):
    """A plate in `fill` behind the image's own marks: the codes in glyph
    keep their pixels and take the named token (the arrow on a scroll
    button, the label on a guide button)."""
    def draw(px, w, h):
        b = box or bbox(px, w, h)
        p = Paint(w, h)
        p.over(cover(w, h, b, min(r, (b[3] - b[1]) / 2)), T[fill])
        a = np.array(px).reshape(h, w)
        for code, name in glyph.items():
            p.over((a == code).astype(float) * cover(w, h, b, r), T[name])
        return p.pick_over(pid)
    return draw


def tiles(fill, ring=None, gap=(16,), pid=SCP):
    """A cell grid: every region between the separator lines becomes its own
    tile and the lines go clear, so the backdrop shows as the gap."""
    def draw(px, w, h):
        a = np.array(px).reshape(h, w)
        p = Paint(w, h)
        for box in components(~np.isin(a, (0, *gap))):
            if box[2] - box[0] < 12 or box[3] - box[1] < 12:
                continue
            box = (box[0] + 1, box[1] + 1, box[2] - 1, box[3] - 1)
            if ring:
                p.over(cover(w, h, box, 10), T[ring])
                p.over(cover(w, h, box, 10, -RING), T[fill])
            else:
                p.over(cover(w, h, box, 10), T[fill])
        return p.pick_over(pid)
    return draw


def family(codes, t, w, h, px):
    c = set(codes) - {0}
    if t & 7 == 3:
        if c <= CURSOR and 56 in c and 111 in c and len(c) >= 8:
            return 'cursor', [bar('hl_med', 'iris')]
        if c <= CURSOR_LIT and 111 in c and 113 in c:
            return 'cursor, lit', [bar('hl_high', 'iris')]
        if 16 in c and len(c & set(range(56, 69))) >= 6 and not c - {16, *range(56, 69)}:
            return 'cells', [tiles('surface')]
        if 0 not in codes and 16 in c and len(c & set(range(69, 115))) >= 8 and not c - {16, 17, *range(56, 115)}:
            return 'cell, selected', [tiles('hl_med', 'iris')]
        if c == {4, 59, 60, 61, 77, 79} and (w, h) == (120, 54):
            return 'guide arrow', [remap('surface', {4: 'text', 77: 'muted', 79: 'muted'}, 14, (7, 6, 113, 48),
                                         pid=GUIDE)]
        if {4, 16, 77, 81} <= c and not c - {4, 5, 6, 16, 77, 78, 79, 80, 81} and h == 54:
            return 'guide button', [remap('surface', {4: 'text', 16: 'base', 5: 'muted', 6: 'muted'}, 14,
                                          (12, 3, w - 12, 33), pid=GUIDE)]
        if c == {16, 17, 61} and w == 8:
            return 'scroll track', [remap('hl_low', {}, 4, (2, 0, 6, h))]
        if c == {16, 17} and w >= 300 and h < 60:
            return 'panel title', [title('base')]
    else:
        if c == {1, 3, 7} and px[0] == 1:
            return 'popup', plates(3, (1, 2), (20, 14))
        if c == {1, 2} and min(w, h) >= 24:
            return 'readout plate', plates(2, (1,), (12, 10, 8, 6, 4))
        if c == {5} and w >= 300 and h >= 150:
            return 'panel backdrop', [recode(4)]
        if c == {8, 10}:
            pal8 = {8: (*T['hl_high'], 0x99), 10: (*T['hl_high'], 0x66)}
            return 'selection', plates(8, (10,), (16, 14, 12, 10, 8, 6), pal8)
    return None


# ---- the 2-bit button badges (type 1, drawn through a 4-colour map) ----
# Codes run 0 clear, 1 and 2 the edge steps, 3 the plate; the letters are
# holes in the plate. Every plate in the set, the per-language "Back MENU"
# labels included, gets the house corners; the letters stay, Space Mono at
# this size read worse than the stock condensed face.
def plate_boxes(a):
    """Badge plates in a 2-bit image: a row at least 20 px wide that is
    nonzero and mostly 3 (the plate's top edge), down to the last row in
    which both its side columns are still plate."""
    h, w = a.shape
    out = []
    for y0 in range(h):
        x = 0
        while x < w:
            if not a[y0, x]:
                x += 1
                continue
            x1 = x
            while x1 < w and a[y0, x1]:
                x1 += 1
            run = a[y0, x:x1]
            if x1 - x >= 20 and (run == 3).mean() > 0.8 and \
                    not any(b[0] <= x < b[2] and b[1] <= y0 < b[3] for b in out):
                y1 = y0
                while y1 < h and a[y1, x] and a[y1, x1 - 1]:
                    y1 += 1
                if y1 - y0 >= 14:
                    out.append((x, y0, x1, y1))
            x = x1
    return out


def badge(aa=True):
    def draw(px, w, h):
        a = np.array(px).reshape(h, w)
        for box in plate_boxes(a):
            cov = cover(w, h, box, 8)
            zone = cov < 0.999
            zone[box[1] + 8:box[3] - 8, :] = False
            zone[:, box[0] + 8:box[2] - 8] = False
            zone[:, :box[0]] = zone[:, box[2]:] = False
            zone[:box[1]] = zone[box[3]:] = False
            level = np.rint(cov[zone] * 3) if aa else np.where(cov[zone] >= 0.5, 3, 0)
            # a letter's hole reaching into a corner stays a hole
            a[zone] = np.minimum(level.astype(int), a[zone])
        return a.ravel().tolist()
    return draw


def restyle(stock, off):
    """(family, bytes or None when no variant fits, old pixels, new pixels)"""
    w, h, t, px, _ = G.decode(stock, off)
    fam = ('badge plate', [badge(), badge(aa=False)]) if t == 1 else family(Counter(px), t, w, h, px)
    if not fam:
        return None
    name, variants = fam
    for draw in variants:
        new = draw(px, w, h)
        enc = G.encode(new, w, h, t)
        if len(enc) <= G.room(stock, off):
            return name, enc, px, new
    return name, None, px, new


def main(lang=G.LANG):
    stock, blk = G.STOCK.read_bytes(), bytearray(Path(lang).read_bytes())
    done, sheet, skipped = Counter(), [], []
    for off in [o for _, o, *_ in G.walk(stock)] + list(G.walk1(stock)):
        if blk[off:off + 4 + G.room(stock, off)] != stock[off:off + 4 + G.room(stock, off)]:
            continue                            # an earlier tool redrew it
        res = restyle(stock, off)
        if not res:
            continue
        name, enc, old, new = res
        if enc is None:
            skipped.append((hex(off), name, '%dx%d' % G.decode(stock, off)[:2]))
            continue
        assert G.decode(bytes(blk[:off + 4]) + enc + bytes(16), off)[3] == new
        room = G.room(stock, off)
        blk[off + 4:off + 4 + room] = enc.ljust(room, b'\0')
        done[name] += 1
        sheet.append((name, off, old, new, *G.decode(stock, off)[:3]))
    Path(lang).write_bytes(blk)
    for s in skipped:
        print('  does not fit, left stock:', *s)
    preview(sheet)
    print('chrome: ' + ', '.join(f'{n} {k}' for k, n in sorted(done.items())) + f'; {len(skipped)} left stock')


def preview(items):
    """patched/chrome-preview.png: one image of each family, stock left,
    redrawn right, through the menu palettes (9 upper, 8 panel)."""
    import gui_images as GI
    code = (ROOT / 'patched/OLY_E_113_1400.dissected/00.main-code-01.bin').read_bytes()
    pals = {3: GI.palette(code, 9), 2: GI.palette(code, 8), 1: GI.palette(code, 9)}
    seen, rows = set(), []
    for name, off, old, new, w, h, t in items:
        if name in seen or w > 640:
            continue
        seen.add(name)
        pal = pals[t & 7 if t & 7 in pals else 3]
        mp = [0, 0x1B, 0x1A, 0x19] if t == 1 else None
        def im(px):
            out = Image.new('RGBA', (w, h))
            out.putdata([(lambda c: ((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24))(pal[mp[v] if mp else v])
                         if v else (0, 0, 0, 0) for v in px])
            return out
        rows.append((im(old), im(new)))
    W = max(a.width for a, _ in rows) * 2 + 24
    sheet = Image.new('RGBA', (W, sum(a.height + 8 for a, _ in rows)), (*T['base'], 255))
    y = 0
    for a, b in rows:
        sheet.alpha_composite(a, (4, y))
        sheet.alpha_composite(b, (W // 2 + 4, y))
        y += a.height + 8
    sheet.save(ROOT / 'patched/chrome-preview.png')


if __name__ == '__main__':
    main(*sys.argv[1:2])
