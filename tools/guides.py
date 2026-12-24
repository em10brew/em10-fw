#!/usr/bin/env python3
"""Redraw the SCN and ART mode-guide pictures in the adabit palette.

The guides' backgrounds are 640x480 JPEGs in the factory picture block at
flash 0x46560000 (not in the update BIN): a lavender column, title band and
gradient with the sample photos laid on it as white-bordered prints. This
takes them from a camera's flash dump (plugins/sysdump's SD_Fnn.BIN), keeps
the prints and rebuilds the rest: base background, surface panels where the
column, the title and the SCN description sit (the OSD draws the icons and
text on those), no outlines. patch.py guide-pictures puts the results in
block 01 and points the picture table at them.

    guides.py [DUMP_DIR]     -> build/guides/NNN.jpg, preview in patched/

The pictures are shown stretched to 720x480, so shapes are drawn with
corners 1.125 times narrower than tall. A print is whatever the backdrop's
flood fill does not reach: the fill passes smooth bluish pixels (the
gradient, its sheen, the prints' shadows) and stops at the prints' white or
grey borders, so a blue sky inside a print stays a sky.
"""
import io
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

sys.path.insert(0, str(Path(__file__).resolve().parent))
import theme

ROOT = Path(__file__).resolve().parent.parent
DUMP = ROOT / 'patched/card-test26/results'
OUT = ROOT / 'build/guides'
PICT = 0x46560000           # the screen-picture block (pict_addr in the firmware's log)
# entry numbers of the guides, by layout: SCN sample, SCN description,
# ART sample, ART sample under the variant column
LAYOUTS = {'scn': range(50, 74), 'desc': range(97, 121), 'art': range(144, 179), 'artsub': range(213, 247)}
SX = 720 / 640              # horizontal stretch on screen
N = 2 ** 2.2
T = {k: np.array(v, float) for k, v in theme.T.items()}

# regions of the stock layout, 640x480 picture pixels
CONTENT = (114, 56, 640, 421)     # inside the stock separator lines
COLUMN = (6, 58, 100, 422)
TITLE = (112, 6, 634, 48)
DESC = (140, 190, 606, 416)
SUBCOL = (12, 64, 169, 416)
SUBEDGE = 182                     # the artsub photos start here, right of the column's stock frame


def pictures(dump=DUMP):
    """{entry: JPEG bytes} of the screen-picture block, from SD_Fnn.BIN records."""
    flash = {}
    for f in sorted(Path(dump).glob('SD_F*.BIN')):
        b, o = f.read_bytes(), 0
        while o + 16 <= len(b):
            magic, addr, n, status = struct.unpack_from('<4I', b, o)
            o += 16
            if magic != 0x504D4453:
                break
            if not status:
                flash[addr] = b[o:o + n]
                o += n
    def read(addr, n):
        for a, d in flash.items():
            if a <= addr and addr + n <= a + len(d):
                return d[addr - a:addr - a + n]
        out = bytearray()
        while n:
            a = max(k for k in flash if k <= addr)
            d = flash[a][addr - a:addr - a + n]
            assert d, f'{addr:#x} not in the dump'
            out += d
            addr += len(d)
            n -= len(d)
        return bytes(out)
    head = read(PICT, 0x20)
    assert head[:4] == b'OE\x110' and struct.unpack_from('<I', head, 8)[0] == PICT, 'no picture block in the dump'
    count = struct.unpack_from('<I', read(PICT + 0x14, 4))[0]
    out = {}
    for i in range(count):
        addr, n = struct.unpack_from('<2I', read(PICT + 0x20 + 16 * i, 8))
        if n:
            out[i] = read(addr, n)
    return out


def cover(w, h, box, r, ss=4):
    """Coverage of a superellipse-cornered box, corners r tall and r / SX wide."""
    x0, y0, x1, y1 = box
    rx, ry = r / SX, r
    xs = (np.arange(w * ss) + 0.5) / ss
    ys = (np.arange(h * ss) + 0.5) / ss
    dx = np.maximum(np.maximum(x0 + rx - xs, xs - (x1 - rx)), 0) / rx
    dy = np.maximum(np.maximum(y0 + ry - ys, ys - (y1 - ry)), 0) / ry
    m = (dx[None, :] ** N + dy[:, None] ** N) <= 1
    m &= ((xs >= x0) & (xs <= x1))[None, :] & ((ys >= y0) & (ys <= y1))[:, None]
    return m.reshape(h, ss, w, ss).mean(axis=(1, 3))


def smooth(a):
    """The picture blurred by a pixel, and the largest colour step from each
    pixel to a neighbour."""
    h, w, _ = a.shape
    s = np.asarray(Image.fromarray(a.astype(np.uint8)).filter(ImageFilter.GaussianBlur(1)), float)
    dx = np.abs(s[:, 1:] - s[:, :-1]).max(axis=2)
    dy = np.abs(s[1:] - s[:-1]).max(axis=2)
    step = np.zeros((h, w))
    step[:, 1:] = np.maximum(step[:, 1:], dx)
    step[:, :-1] = np.maximum(step[:, :-1], dx)
    step[1:] = np.maximum(step[1:], dy)
    step[:-1] = np.maximum(step[:-1], dy)
    return s, step


def model(pics):
    """The empty backdrop, per pixel: the median over every guide picture
    in which that pixel looks like backdrop (light, bluish, smooth). The
    prints sit in different places from one composition to the next, so
    nearly every pixel is backdrop somewhere; where none is, NaN."""
    acc = []
    for j in pics:
        s, step = smooth(np.asarray(Image.open(io.BytesIO(j)).convert('RGB'), float))
        ok = (s[..., 2] - s[..., 0] >= 10) & (step < 6) & (s.mean(axis=2) > 140)
        acc.append(np.where(ok[..., None], s, np.nan))
    return np.nanmedian(np.stack(acc), axis=0)


def backdrop(a, bg):
    """Boolean mask of the stock backdrop inside CONTENT: the pixels within a
    few levels of the empty backdrop at the same place, then the prints'
    shadows next to them (bluish, darker than the backdrop, smooth)."""
    h, w, _ = a.shape
    s, step = smooth(a)
    x0, y0, x1, y1 = CONTENT
    inside = np.zeros((h, w), bool)
    inside[y0:y1, x0:x1] = True
    with np.errstate(invalid='ignore'):
        reach = inside & (np.abs(s - bg).max(axis=2) < 13)
        shade = inside & (s[..., 2] - s[..., 0] >= 8) & (s.mean(axis=2) < bg.mean(axis=2)) & (step < 12)
    for _ in range(10):
        grow = reach.copy()
        grow[1:] |= reach[:-1]
        grow[:-1] |= reach[1:]
        grow[:, 1:] |= reach[:, :-1]
        grow[:, :-1] |= reach[:, 1:]
        reach = reach | (grow & shade)
    # specks: a print's own pixels that happen to match the backdrop
    open_ = np.asarray(Image.fromarray((reach * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(5))
                       .filter(ImageFilter.MaxFilter(5))) > 0
    return open_ | (reach & ~np.asarray(Image.fromarray((~reach * 255).astype(np.uint8))
                                         .filter(ImageFilter.MaxFilter(3)), bool))


def grow(seed, mask):
    """Morphological reconstruction: seed grown 4-connected inside mask."""
    out = seed & mask
    while True:
        g = out.copy()
        g[1:] |= out[:-1]
        g[:-1] |= out[1:]
        g[:, 1:] |= out[:, :-1]
        g[:, :-1] |= out[:, 1:]
        g &= mask
        if (g == out).all():
            return out
        out = g


def erode(m, k):
    return np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(k))) > 0


def pockets(mask):
    """The 4-connected regions of mask, as a list of (ys, xs) index arrays:
    every pixel takes the smallest label of its neighbours until none
    changes."""
    h, w = mask.shape
    big = h * w
    lab = np.where(mask, np.arange(big).reshape(h, w), big)
    while True:
        m = lab.copy()
        m[1:] = np.minimum(m[1:], lab[:-1])
        m[:-1] = np.minimum(m[:-1], lab[1:])
        m[:, 1:] = np.minimum(m[:, 1:], lab[:, :-1])
        m[:, :-1] = np.minimum(m[:, :-1], lab[:, 1:])
        m = np.where(mask, m, big)
        if (m == lab).all():
            break
        lab = m
    return [np.nonzero(lab == v) for v in np.unique(lab[mask])]


def prints(a, bg):
    """The prints: what is not backdrop, without slivers thinner than 9 px
    (rims, the stock glass edges). A pocket of backdrop colour shut in by
    the prints is a real gap when white print borders ring it, and part of
    a photo (a pale sky, a white curtain) when the photo does, when it is
    under 600 px, or when it is grainy: the stock backdrop is a clean
    gradient, and a white horse can ring a patch of sky as a border would."""
    h, w, _ = a.shape
    x0, y0, x1, y1 = CONTENT
    inside = np.zeros((h, w), bool)
    inside[y0:y1, x0:x1] = True
    keep = ~backdrop(a, bg) & inside
    keep = grow(erode(keep, 9), keep)
    free = inside & ~keep
    border = np.zeros((h, w), bool)
    border[y0:y1, x0:x1] = True
    border[y0 + 1:y1 - 1, x0 + 1:x1 - 1] = False
    open_ = grow(border | erode(free, 61), free)
    white = (a.min(axis=2) > 195) & (a.max(axis=2) - a.min(axis=2) < 30)
    _, step = smooth(a)
    for ys, xs in pockets(free & ~open_):
        m = np.zeros((h, w), bool)
        m[ys, xs] = True
        ring = (np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(5))) > 0) & ~m
        if len(ys) < 600 or white[ring].mean() < 0.5 or step[ys, xs].mean() > 1.0:
            free[ys, xs] = False
    free = fringe(a, free, inside)
    keep = inside & ~free
    return grow(erode(keep, 9), keep)


def fringe(a, free, inside):
    """The backdrop grown up to 24 px through smooth bluish pixels: the
    prints' shadows and the stretches of backdrop the model has never seen
    bare (the ART prints sit in the same place in every picture), then the
    bluish line round each print's border. The white borders stop it, a pixel
    wider than they are so a JPEG gap in one does not let it into a pale sky."""
    s, step = smooth(a)
    white = (a.min(axis=2) > 185) & (a.max(axis=2) - a.min(axis=2) < 22)
    wall = np.asarray(Image.fromarray(white.astype(np.uint8) * 255).filter(ImageFilter.MaxFilter(3)), bool)
    shade = inside & (s[..., 2] - s[..., 0] >= 15) & (step < 12) & ~wall
    for _ in range(24):
        g = free.copy()
        g[1:] |= free[:-1]
        g[:-1] |= free[1:]
        g[:, 1:] |= free[:, :-1]
        g[:, :-1] |= free[:, 1:]
        free = free | (g & shade)
    near = np.asarray(Image.fromarray(free.astype(np.uint8) * 255).filter(ImageFilter.MaxFilter(5)), bool)
    return free | (inside & near & (a[..., 2] - a[..., 0] >= 15) & ~white)


def redraw(jpeg, layout, bg):
    a = np.asarray(Image.open(io.BytesIO(jpeg)).convert('RGB'), float)
    h, w, _ = a.shape
    keep = prints(a, bg)
    if layout in ('scn', 'desc'):
        # one upright print: the rectangle inside its grey frame, whose
        # edges are the outermost long neutral lines, so a sky as pale as
        # the backdrop cannot open a hole in it
        x0, y0, x1, y1 = CONTENT
        grey = (a.max(axis=2) - a.min(axis=2) < 16) & (a.min(axis=2) > 140)
        grey[:, :x0] = grey[:, x1:] = grey[:y0] = grey[y1 if layout == 'scn' else DESC[1] - 4:] = False
        def runs(m):
            best = np.zeros(m.shape[0], int)
            cur = np.zeros(m.shape[0], int)
            for x in range(m.shape[1]):
                cur = np.where(m[:, x], cur + 1, 0)
                best = np.maximum(best, cur)
            return best
        need = 120 if layout == 'scn' else 40
        rows, cols = np.nonzero(runs(grey) >= need)[0], np.nonzero(runs(grey.T) >= need * 3 // 4)[0]
        if len(rows) and len(cols):
            keep = np.zeros_like(keep)
            keep[rows.min():rows.max() + 1, cols.min():cols.max() + 1] = True
    if layout == 'desc':
        keep[DESC[1]:DESC[3], DESC[0]:DESC[2]] = False
    if layout == 'artsub':
        keep[:, :SUBEDGE] = False
    alpha = np.asarray(Image.fromarray((keep * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.6)), float) / 255
    out = T['base'][None, None, :] * np.ones((h, w, 1))
    out = out * (1 - alpha[..., None]) + a * alpha[..., None]
    def panel(box, r, colour, opacity=1.0):
        nonlocal out
        c = cover(w, h, box, r)[..., None] * opacity
        out = out * (1 - c) + T[colour][None, None, :] * c
    panel(COLUMN, 18, 'surface')
    panel(TITLE, 16, 'surface')
    if layout == 'desc':
        panel(DESC, 20, 'surface')
    if layout == 'artsub':
        panel(SUBCOL, 18, 'overlay')
    return Image.fromarray(np.clip(np.rint(out), 0, 255).astype(np.uint8))


def encode(im, limit):
    """Baseline 4:2:2 JPEG with the standard tables, like the stock pictures,
    no bigger than the picture it replaces (the reader checks the size
    against its buffer)."""
    for q in range(92, 40, -4):
        b = io.BytesIO()
        im.save(b, 'JPEG', quality=q, subsampling=1, optimize=False, progressive=False)
        if b.tell() <= limit:
            return b.getvalue(), q
    raise SystemExit('a guide picture does not fit in its stock size')


def main(dump=DUMP):
    pics = pictures(dump)
    OUT.mkdir(parents=True, exist_ok=True)
    sheet, total = [], 0
    common = model([pics[i] for e in LAYOUTS.values() for i in e if i in pics])
    for layout, entries in LAYOUTS.items():
        # each layout's own backdrop where its pictures show it, the shared
        # one under the prints that never move (the SCN samples)
        own = model([pics[i] for i in entries if i in pics])
        bg = np.where(np.isnan(own), common, own)
        for i in entries:
            if i not in pics:
                continue
            im = redraw(pics[i], layout, bg)
            data, q = encode(im, len(pics[i]))
            (OUT / f'{i:03d}.jpg').write_bytes(data)
            total += len(data)
            sheet.append((Image.open(io.BytesIO(pics[i])), im))
    print(f'guides: {len(sheet)} pictures, {total} bytes in {OUT.relative_to(ROOT)}')
    prev = Image.new('RGB', (2 * 320 + 8, 24 * 244), (255, 0, 255))
    step = max(1, len(sheet) // 24)
    for k, (old, new) in enumerate(sheet[::step][:24]):
        prev.paste(old.resize((320, 240)), (0, k * 244))
        prev.paste(new.resize((320, 240)), (328, k * 244))
    prev.save(ROOT / 'patched/guides-preview.png')
    print('preview: patched/guides-preview.png (stock left, redrawn right)')


if __name__ == '__main__':
    main(*sys.argv[1:2])
