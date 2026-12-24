#!/usr/bin/env python3
"""Swap the E-M10 (Mark I) v1.4 symbolic GUI icons for Google Material Symbols.

Only icons with a real Material equivalent are touched; Olympus lettering
(ISO, ART, WB, flash values, quality marks) stays. Each replacement keeps the
original's size and palette slots: the most common non-shadow index is the
fill (its +1 neighbour, when the original uses it, becomes the anti-aliasing
shade) and slots 16/17/18 (black at three opacities) draw the outline, so the
palette theme still applies. Images are re-encoded as type 3 in place (see
gui_images.py); runs never cross a row, as in the stock data. Live-view
readout digits are redrawn in Space Mono Bold the same way.

Needs build/material (npm @material-symbols/svg-400) and resvg. Run after
tools/patch.py, on patched/.
"""
import io, subprocess, struct, sys
from collections import Counter
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gui_images as G

ROOT = Path(__file__).resolve().parent.parent
STOCK = ROOT / 'unpacked/OLY_E_113_1400.dissected/01.main-lang.bin'
LANG = ROOT / 'patched/OLY_E_113_1400.dissected/01.main-lang.bin'
MATERIAL = ROOT / 'build/material/package'
STYLE = 'outlined'          # or rounded / sharp
TTF = Path.home() / '.local/share/fonts/adabit/SpaceMono-Bold.ttf'
SHADOW = (16, 17, 18)

TABS = ['photo_camera:1', 'photo_camera:2', 'smart_display', 'settings', 'desktop_windows', 'build']
ICONS = {
    # menu tabs, three colour states
    **dict(zip((0xa8919c, 0xa897a4, 0xa89dc8, 0xa8a36c, 0xa8a9e0, 0xa8af90), TABS)),
    **dict(zip((0xa8b584, 0xa8bb90, 0xa8c1b0, 0xa8c784, 0xa8ce30, 0xa8d440), TABS)),
    **dict(zip((0xa8da4c, 0xa8e0d8, 0xa8e78c, 0xa8ee08, 0xa8f568, 0xa8fbdc), TABS)),
    # white balance
    0x38f65c: 'wb_sunny', 0xa0ff14: 'wb_sunny', 0xcb3a18: 'wb_sunny', 0xcb2d84: 'wb_sunny',
    0x38fb58: 'cloud', 0xa1024c: 'cloud', 0xcb2fa4: 'cloud',
    0x38fff8: 'wb_incandescent', 0xa104e8: 'wb_incandescent', 0xcb31bc: 'wb_incandescent',
    0x3904ac: 'wb_iridescent', 0xa107e0: 'wb_iridescent', 0xcb33d4: 'wb_iridescent',
    0x38ebf8: 'wb_shade', 0xa11850: 'wb_shade', 0xcb3604: 'wb_shade',
    0xcb381c: 'thermostat',
    # flash / status
    0x38b968: 'flash_on', 0x39095c: 'flash_on', 0x39f3d4: 'flash_on',
    0x064e18: 'flash_on', 0xa63a98: 'flash_on',
    0x065158: 'visibility', 0x38bdec: 'visibility',
    0x39952c: 'sentiment_satisfied', 0x985928: 'sentiment_satisfied', 0xca0d34: 'sentiment_satisfied',
    0xa6d890: 'wifi', 0xcb66a8: 'bluetooth', 0xa2c79c: 'mic',
    0xa6a2b0: 'schedule', 0xa69720: 'music_note', 0xa69934: 'print',
    0xa6ec50: 'share', 0xcbf0ec: 'camera', 0xa6cc50: 'sd_card', 0xc8fe64: 'sd_card',
    0xcbb164: 'search', 0xcbf328: 'search',
    0xa69488: 'check', 0xc1108c: 'check',
    0xa6e2e8: 'videocam', 0xcc02e0: 'videocam',
    # playback
    0xcb4a38: 'close', 0xcb4c7c: 'play_arrow', 0xcb50e4: 'pause', 0xcb5320: 'volume_up',
    0xcb55bc: 'volume_off', 0xcb589c: 'fast_forward', 0xcb5fb8: 'fast_rewind',
    0xca474c: 'rotate_right', 0xca48fc: 'rotate_left',
}

# Live-view readout glyphs (shutter, aperture, EV, counter) are images too.
# Digits are matched against this hand-labelled white 20x35 set; symbols are
# labelled by hand from build/gui sheets.
DIGIT_REF = {0x16610: '0', 0x167fc: '1', 0x169ac: '2', 0x16b74: '3', 0x16d38: '4',
             0x16f10: '5', 0x170d0: '6', 0x172b0: '7', 0x17458: '8', 0x1764c: '9'}
DIGIT_SIZES = {(20, 35), (17, 28), (13, 22)}
SYMBOLS = {0x13868: 'x', 0x14bf8: 'x', 0x1781c: 'x', 0x179a0: 'F', 0x1a2e8: 'F',
           0x154a4: '.', 0x190bc: '.', 0x1a498: '.', 0x16070: ':', 0x16184: ':',
           0x191a4: '+', 0x1a7c8: '+', 0x192f8: '-', 0x1a6ac: '-'}

def glyph_shape(px, w, h):
    import numpy as np
    m = np.array([p not in (0,) + SHADOW for p in px]).reshape(h, w)
    ys, xs = np.nonzero(m)
    if not len(xs):
        return None
    c = m[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    return np.array(Image.fromarray((c * 255).astype('uint8')).resize((12, 20), Image.BILINEAR)) > 127

def digit_targets(recs):
    import numpy as np
    ref = {ch: glyph_shape(G.decode(*recs[o][1:4], recs[o][4]), *recs[o][1:3]) for o, ch in DIGIT_REF.items()}
    out = {}
    for off, (e, w, h, t, data) in recs.items():
        if e != 0 or t != 3 or (w, h) not in DIGIT_SIZES:
            continue
        m = glyph_shape(G.decode(w, h, t, data), w, h)
        if m is None:
            continue
        sc = sorted(((np.logical_and(m, v).sum() / max(1, np.logical_or(m, v).sum()), ch)
                     for ch, v in ref.items()), reverse=True)
        if sc[0][0] > 0.6 and sc[0][0] - sc[1][0] > 0.05:
            out[off] = 'text:' + sc[0][1]
    out.update({o: 'text:' + c for o, c in SYMBOLS.items()})
    return out

def encode3(px, w, h):
    codes = []
    for y in range(h):
        row, x = px[y * w:(y + 1) * w], 0
        while x < w:
            c, n = row[x], 1
            while x + n < w and n < 4 and row[x + n] == c:
                n += 1
            codes.append(c << 2 | (n - 1))
            x += n
    codes += [0] * (-len(codes) % 6)   # padding codes sit past w*h and are never drawn
    out = bytearray()
    for i in range(0, len(codes), 6):
        out += struct.pack('<Q', sum(c << (10 * k) for k, c in enumerate(codes[i:i + 6])))
    return bytes(out)

def icon_mask(name, w, h, fill=False):
    # outlined strokes fall to ~1 px in the smallest boxes; use the fill
    # variant there
    fill = fill or min(w, h) < 16
    svg = MATERIAL / STYLE / (f'{name}-fill.svg' if fill else f'{name}.svg')
    png = subprocess.run(['resvg', '-w', '1024', '-h', '1024', str(svg), '-c'],
                         capture_output=True, check=True).stdout
    m = Image.open(io.BytesIO(png)).getchannel('A')
    m = m.crop(m.getbbox())                    # drop the SVG's built-in padding
    k = min(w / m.width, h / m.height)
    return m.resize((max(1, round(m.width * k)), max(1, round(m.height * k))), Image.LANCZOS)

def text_mask(s, height):
    big = 200
    font = ImageFont.truetype(str(TTF), big)
    im = Image.new('L', (big * len(s) + 40, big * 2), 0)
    ImageDraw.Draw(im).text((20, big * 3 // 2), s, font=font, fill=255, anchor='ls')
    im = im.crop(im.getbbox())
    k = height / im.height if s not in '.-:+x' else height / big * 1.4
    return im.resize((max(1, round(im.width * k)), max(1, round(im.height * k))), Image.LANCZOS)

def compose(spec, w, h, box):
    """Coverage mask (L image, w x h) of the replacement inside box."""
    name, _, suffix = spec.partition(':')
    x0, y0, x1, y1 = box
    bw, bh = x1 - x0, y1 - y0
    canvas = Image.new('L', (w, h), 0)
    if name == 'text':
        # keep the original ink height; Space Mono is wider than the condensed
        # stock digits, so let it use the image's side margins, centred on
        # the original ink
        t = text_mask(suffix, bh)
        k = min(1, (w - 2) / t.width)
        t = t.resize((max(1, round(t.width * k)), max(1, round(t.height * k))), Image.LANCZOS)
        cx = (x0 + x1) // 2
        canvas.paste(t, (max(0, min(w - t.width, cx - t.width // 2)), y1 - t.height))
        return canvas
    gw = bw
    if suffix:
        t = text_mask(suffix, max(6, round(bh * 0.5)))
        gw = bw - t.width - 1
        canvas.paste(t, (x1 - t.width, y1 - t.height))
    if not suffix:
        # the stock ink box can be much narrower than the new glyph (a tall
        # wrench vs a diagonal one): let it grow to a square inside the image
        side = max(bw, bh)
        cx, cy, m = (x0 + x1) / 2, (y0 + y1) / 2, 2
        x0, x1 = max(m, round(cx - side / 2)), min(w - m, round(cx + side / 2))
        y0, y1 = max(m, round(cy - side / 2)), min(h - m, round(cy + side / 2))
        gw, bh = x1 - x0, y1 - y0
    g = icon_mask(name, gw, bh)
    canvas.paste(g, (x0 + (gw - g.width) // 2, y0 + (bh - g.height) // 2), g)
    return canvas

def restyle(px, w, h, spec, aa=True):
    used = Counter(p for p in px if p)
    fills = [i for i, _ in used.most_common() if i not in SHADOW]
    if not fills:
        return None
    f = fills[0]
    ink = [i for i, p in enumerate(px) if p]
    xs, ys = [i % w for i in ink], [i // w for i in ink]
    pad = 2 if 16 in used else 0               # leave room for the outline
    box = (min(xs) + pad, min(ys) + pad, max(xs) + 1 - pad, max(ys) + 1 - pad)
    if box[2] - box[0] < 4 or box[3] - box[1] < 4:
        return None
    cov = compose(spec, w, h, box)
    solid = cov.point(lambda v: 255 if v >= 80 else 0)
    ring1 = solid.filter(ImageFilter.MaxFilter(3))
    ring2 = ring1.filter(ImageFilter.MaxFilter(3))
    out = []
    for i in range(w * h):
        x, y = i % w, i // w
        v = cov.getpixel((x, y))
        if v >= 170 or (v >= 80 and (f + 1 not in used or not aa)):
            out.append(f)
        elif v >= 80:
            out.append(f + 1)
        elif 16 in used and ring1.getpixel((x, y)):
            out.append(16)
        elif aa and 18 in used and ring2.getpixel((x, y)):
            out.append(18)
        else:
            out.append(0)
    return out

def main():
    stock, blk = STOCK.read_bytes(), bytearray(LANG.read_bytes())
    recs = {off: (e, w, h, t, data) for e, off, w, h, t, data in G.records(stock)}
    done, skipped, sheet = 0, [], []
    targets = {**ICONS, **digit_targets(recs)}
    for off, spec in targets.items():
        if off not in recs:
            skipped.append((hex(off), 'no such image')); continue
        e, w, h, t, data = recs[off]
        start = off + 0x1C
        if t != 3 or blk[start:start + len(data)] != data:
            skipped.append((hex(off), 'not stock type 3')); continue
        old = G.decode(w, h, t, data)
        new = restyle(old, w, h, spec)
        if new is None:
            skipped.append((hex(off), 'no fill')); continue
        enc = encode3(new, w, h)
        if len(enc) > len(data):               # retry flat: no AA shade, one outline ring
            new = restyle(old, w, h, spec, aa=False)
            enc = encode3(new, w, h)
        if len(enc) > len(data):
            skipped.append((hex(off), f'{len(enc)} > {len(data)} bytes')); continue
        assert G.decode3(enc, w, h)[0] == new
        blk[start:start + len(data)] = enc.ljust(len(data), b'\0')
        sheet.append((old, new, w, h))
        done += 1
    LANG.write_bytes(blk)
    print(f'Material Symbols + Space Mono: {done} images replaced ({len(targets) - len(ICONS)} readout glyphs), {len(skipped)} skipped')
    for s in skipped:
        print('  skipped', *s)
    preview(sheet)

def preview(items):
    code = (ROOT / 'patched/OLY_E_113_1400.dissected/00.main-code-01.bin').read_bytes()
    pal = G.palette(code)
    cell = 72
    im = Image.new('RGBA', (cell * 2 * 8, cell * ((len(items) + 7) // 8)), (13, 24, 31, 255))
    for k, (old, new, w, h) in enumerate(items):
        x, y = (k % 8) * cell * 2, (k // 8) * cell
        for j, px in enumerate((old, new)):
            g = G.image(w, h, px, pal)
            g.thumbnail((cell - 4, cell - 4))
            im.alpha_composite(g, (x + j * cell + 2, y + 2))
    im.save(ROOT / 'patched/icons-preview.png')
    print('preview: patched/icons-preview.png (stock left, new right, themed palette 2)')

if __name__ == '__main__':
    main()
