#!/usr/bin/env python3
"""Recolour the E-M10 (Mark I) v1.4 GUI palettes with the adabit palette.

The GUI draws indexed bitmaps through 57 palettes (ids 1..57, picked per
screen by SetPalette). Each is a 0x408-byte rodata record: 256 ARGB words,
then an 8-byte descriptor {count, data ptr}. The .data table at 0x6045e020
points at the descriptors. Only colours are rewritten; alpha is kept, so
translucent overlays stay translucent. Palette 1 is the stock Windows 256
system palette and saturated colours outside the scheme families (icon art)
are left alone.

Run after tools/patch.py (which refreshes patched/ from unpacked/). Refuses to
run unless the palette region in patched/ still matches stock.
"""
import colorsys, struct, sys
from pathlib import Path

BASE = 0x7D991020
FIRST_DESC = 0x7E56C30C     # descriptor of palette 1
RECORD = 0x408
IDS = range(1, 58)
SKIP = {1}                  # system palette
ROOT = Path(__file__).resolve().parent.parent
STOCK = ROOT / 'unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin'
CODE = ROOT / 'patched/OLY_E_113_1400.dissected/00.main-code-01.bin'

hexrgb = lambda h: tuple(int(h[i:i+2], 16) for i in (1, 3, 5))
# adabit dark tokens (web/tokens.css)
T = {k: hexrgb(v) for k, v in dict(
    base='#0d181f', surface='#1f1d2e', overlay='#26233a', hl_med='#403d52',
    hl_high='#524f67', muted='#8683a3', subtle='#908caa', text='#e0def4',
    love='#eb6f92', gold='#f6c177', rose='#ebbcba', pine='#3e8fb0', foam='#9ccfd8',
    iris='#c4a7e7').items()}

# source luminance -> grey ramp stop
RAMP = [(0.00, 'base'), (0.10, 'surface'), (0.18, 'overlay'), (0.30, 'hl_med'),
        (0.40, 'hl_high'), (0.60, 'muted'), (0.70, 'subtle'), (1.00, 'text')]

def mix(a, b, t):
    return tuple(round(x + (y - x) * t) for x, y in zip(a, b))

def ramp(l):
    for (l0, k0), (l1, k1) in zip(RAMP, RAMP[1:]):
        if l <= l1:
            return mix(T[k0], T[k1], (l - l0) / (l1 - l0))
    return T['text']

def deep(l):
    # dark background ramp that brightens into iris instead of grey
    stops = [(0.00, T['base']), (0.08, T['surface']), (0.15, T['overlay']),
             (0.30, T['hl_high']), (0.50, mix(T['hl_high'], T['iris'], 0.5)), (0.70, T['iris'])]
    for (l0, c0), (l1, c1) in zip(stops, stops[1:]):
        if l <= l1:
            return mix(c0, c1, (l - l0) / (l1 - l0))
    return T['iris']

def accent(name, v):
    # brightest family member lands on the accent, darker ones sink toward base
    return mix(T['base'], T[name], v)

def recolour(rgb):
    r, g, b = (c / 255 for c in rgb)
    h, s, v = colorsys.rgb_to_hsv(r, g, b)
    h *= 360
    if s < 0.18:
        return ramp(0.2126 * r + 0.7152 * g + 0.0722 * b)
    if 200 <= h <= 240 and s < 0.5:          # blue-grey cursor/selection bars
        return accent('iris', v)
    if 10 <= h < 40 and s > 0.6:             # Olympus orange highlight
        return accent('love', v)
    if 50 <= h < 105 and s > 0.25:           # lime: Olympus's "selected" (highlighted icons,
        return accent('iris', v)             # live control, values), the house focus colour
    if 115 <= h < 150 and s > 0.8:           # OSD green (AF confirm etc.)
        return accent('foam', v)
    if 235 <= h <= 245 and s > 0.9:          # pure OSD blue
        return accent('pine', v)
    if 195 <= h <= 240 and s >= 0.45:        # navy/blue menu background gradient
        return deep(0.2126 * r + 0.7152 * g + 0.0722 * b)
    if s > 0.35 and v > 0.12:                # everything else colourful, incl. the
        for lo, hi, name in ((345, 360, 'love'), (0, 18, 'love'), (18, 70, 'gold'),   # "selected"
                             (70, 200, 'foam'), (200, 255, 'pine'), (255, 300, 'iris'),  # gradients
                             (300, 345, 'rose')):
            if lo <= h < hi:
                return accent(name, v)
    return None

# Indices 128-255 are no use to redrawn art: the display controller reads
# only an index's low 7 bits (the firmware calls the upper layer its
# "128Color Layer"), so 128 + k shows entry k. adabit46 put token colours
# there and the camera drew them as whatever sat 128 lower. chrome.py picks
# from the entries below 128 of the palette each screen loads instead.
T['hl_low'] = hexrgb('#21202e')


# The panel layer's palettes (16 colours, under the upper layer) all start
# 0 clear, 1-4 black at 33/53/73/100 %: the popups, the readout plates and
# every other see-through panel are drawn in 1-3. Those become overlay, so a
# panel reads as a surface over the base background and as tinted glass over
# live view; 4, the opaque backgrounds, stays base.
def panel(old):
    return [w & 0xFFFFFF == 0 and (w >> 24) in (0x55, 0x88, 0xBB) for w in old[1:4]] == [True] * 3 \
        and old[4] == 0xFF000000


# Black text is for light grounds, and two of those go dark: the Super
# Control Panel's selected cell (palette 45 writes it in 37-39, black with
# two lime edge steps; chrome.py makes the cell hl_med) and the SCN/ART
# guides' description panel (48 writes it in 28-30, black at 250/130/60
# alpha; patch.py guide-pictures makes the panel surface). That text turns
# light, its edge steps blends towards the new ground.
GUIDE_HOOK = 0x7DB667D3
DARK_TEXT = {45: {37: ('text', 1.0), 38: ('text', 0.55), 39: ('text', 0.25)},
             48: {28: ('text', None), 29: ('text', None), 30: ('text', None)}}


def dark_text(pid, old, guides):
    """{index: ARGB} replacing a palette's black text, or {}."""
    if pid not in DARK_TEXT or (pid == 48 and not guides):
        return {}
    out = {}
    for i, (name, k) in DARK_TEXT[pid].items():
        if k is None:                           # keep the alpha steps
            rgb, a = T[name], old[i] >> 24
        else:                                   # opaque blend over the hl_med cell
            rgb, a = mix(T['hl_med'], T[name], k), 0xFF
        out[i] = a << 24 | rgb[0] << 16 | rgb[1] << 8 | rgb[2]
    return out


def palettes(img):
    u32 = lambda a: struct.unpack_from('<I', img, a - BASE)[0]
    for pid in IDS:
        desc = FIRST_DESC + (pid - 1) * RECORD
        n, data = u32(desc), u32(desc + 4)
        assert n == 256 and data == desc - 0x400, (pid, hex(n), hex(data))
        yield pid, data - BASE

def main():
    stock, img = STOCK.read_bytes(), bytearray(CODE.read_bytes())
    lo, hi = FIRST_DESC - 0x400 - BASE, FIRST_DESC + (len(IDS) - 1) * RECORD + 8 - BASE
    if img[lo:hi] != stock[lo:hi]:
        sys.exit('palette region in patched/ is not stock; rerun tools/patch.py first')
    before, after, changed = {}, {}, 0
    for pid, off in palettes(img):
        old = list(struct.unpack_from('<256I', img, off))
        new = old[:]
        if pid not in SKIP:
            for i, w in enumerate(old):
                if w == 0x01010101:          # unused-slot filler
                    continue
                rgb = recolour(((w >> 16) & 255, (w >> 8) & 255, w & 255))
                if rgb:
                    new[i] = (w & 0xFF000000) | rgb[0] << 16 | rgb[1] << 8 | rgb[2]
            if panel(old):
                for i in (1, 2, 3):
                    new[i] = (old[i] & 0xFF000000) | T['overlay'][0] << 16 | T['overlay'][1] << 8 | T['overlay'][2]
            for i, w in dark_text(pid, old, img[GUIDE_HOOK - BASE] == 0xDC).items():
                new[i] = w
        struct.pack_into('<256I', img, off, *new)
        changed += sum(a != b for a, b in zip(old, new))
        before[pid], after[pid] = old, new
    CODE.write_bytes(img)
    print(f'adabit theme: {changed} palette entries recoloured in {len(IDS) - len(SKIP)} palettes')
    preview(before, after, ROOT / 'patched/theme-preview.png')

def preview(before, after, path):
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        return
    c, ids = 6, [p for p in before if p not in SKIP]
    im = Image.new('RGB', (2 * 128 * c + 3 * c, len(ids) * (2 * c + 2)), T['base'])
    dr = ImageDraw.Draw(im)
    for row, pid in enumerate(ids):
        y = row * (2 * c + 2)
        for side, pal in enumerate((before[pid], after[pid])):
            x0 = side * (128 * c + 2 * c)
            for i, w in enumerate(pal[:256]):
                if w == 0x01010101 or (w >> 24) == 0:
                    continue
                x, yy = x0 + (i % 128) * c, y + (i // 128) * c
                dr.rectangle([x, yy, x + c - 1, yy + c - 1], fill=((w >> 16) & 255, (w >> 8) & 255, w & 255))
    im.save(path)
    print(f'preview: {path.relative_to(ROOT)} (stock left, themed right)')

if __name__ == '__main__':
    main()
