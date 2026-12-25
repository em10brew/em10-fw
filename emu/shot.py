#!/usr/bin/env python3
"""Render the GUI's OSD from an em10emu core as PNG (em10emu -w shows it live).

python3 shot.py CORE OUT.png [-a ADDR [W H STRIDE]] [-p N]

The GUI draws three 8-bit layers, each double-buffered on 800x600 canvases
with a 896-byte stride, the one shown being the one the display controller's
layer register names: a status layer (0x3d86aa00, the battery gauge;
palette layer 0), the text and icon layer (0x3d65da00 / 0x3d6e0e00,
the OSD driver's 256-colour palette, layer 2 of the shadows at 0x7E76515C:
R, G, B, alpha >> 3) over the panel layer (0x3d764200 / 0x3d7e7600, the
32-colour palette of layer 1), which shows through the upper layer's
transparent indices; the display controller uses only an index's low 7 bits
(the firmware's "128Color Layer"), so 128-255 show as 0-127. Both are composited over a grey checkerboard that
stands for the picture. -a renders one canvas alone (a physical address the
DMA engine uses, 0x2xxxxxxx-0x3xxxxxxx, or a CPU address) through the upper
layer's palette, or with -p N through the firmware's palette N
(tools/gui_images.py)."""
import sys
from pathlib import Path
from PIL import Image
from core import Core

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import gui_images as G

LAYER_PAL = 0x7E76515C
LAYER_PAL_MK2 = 0x60F2F95C     # E-M10 Mark II, whose block 00 runs at 0x60021020
DCON = 0xFFFFF000       # the display controller's registers, a page em10emu -m adds
UPPER, LOWER, STATUS = 0x3d65da00, 0x3d764200, 0x3d86aa00


def cpu_addr(a):
    if 0x20000000 <= a < 0x40000000:
        return a + 0x40000000
    return a


def shadow(c, layer, n):
    b = c.read(c.u32((LAYER_PAL if c.u32(0x7D991020) else LAYER_PAL_MK2) + 4 * layer), 4 * n)
    pal = [(b[i], b[i + 1], b[i + 2], b[i + 3] * 255 // 31) for i in range(0, 4 * n, 4)]
    if n > 128:                 # the hardware drops bit 7 of the index
        return pal[:128] * 2
    return pal + [(0, 0, 0, 0)] * (256 - n)


def canvas(c, a, pal, w=800, h=600, stride=896):
    a = cpu_addr(a)
    img = Image.new("RGBA", (w, h))
    img.putdata([pal[i] for y in range(h) for i in c.read(a + y * stride, w)])
    return img


def scanned(c, reg, default):
    """The canvas the display controller scans out for a layer (+0x044
    status, +0x048 lower, +0x04C upper; the GUI flips each between its two
    canvases), or the first canvas when the core has no controller page."""
    try:
        a = c.u32(DCON + reg)
    except Exception:
        return default
    return a & 0x3fffffff if a else default


def plane(c):
    """The picture plane (Y0 Cb Y1 Cr, 1600 bytes to a row) the display
    controller scans out under the OSD; None when nothing has written it."""
    on = c.u32(DCON + 0x30)       # bit 5: the plane at +0x38 (playback), bit 4: at +0x3C (backgrounds)
    a = c.u32(DCON + 0x38) if on & 0x20 else c.u32(DCON + 0x3c) if on & 0x10 else 0
    pw, ph = c.u32(DCON + 0xa4) & 0xfff, c.u32(DCON + 0xac) & 0xfff
    if not a or not pw or not ph or pw > 800:
        return None
    d = c.read(0x60000000 | (a & 0x1fffffff), 1600 * ph)
    if not any(d):
        return None
    rows = [d[y * 1600:y * 1600 + 2 * pw] for y in range(ph)]
    ycc = bytearray()
    for r in rows:
        for x in range(0, 2 * pw, 4):
            if r[x:x + 4] == b"\0\0\0\0":      # never written: black, as the camera clears it
                ycc += b"\x00\x80\x80\x00\x80\x80"
            else:
                ycc += bytes((r[x], r[x + 1], r[x + 3], r[x + 2], r[x + 1], r[x + 3]))
    return Image.frombytes("YCbCr", (pw, ph), bytes(ycc)).convert("RGB")


def main():
    args = sys.argv[1:]
    pid, addr = 0, None
    if '-p' in args:
        i = args.index('-p'); pid = int(args[i + 1]); del args[i:i + 2]
    if '-a' in args:
        i = args.index('-a'); addr = [int(x, 0) for x in args[i + 1:i + 5]]; del args[i:]
    c = Core(args[0])
    if addr:
        pal = shadow(c, 2, 256)
        if pid:
            pal = [((v >> 16) & 255, (v >> 8) & 255, v & 255, v >> 24) for v in G.palette(G.CODE.read_bytes(), pid)]
        layers = [canvas(c, addr[0], pal, *addr[1:4])]
    else:
        layers = [canvas(c, scanned(c, 0x44, STATUS), shadow(c, 0, 32)),
                  canvas(c, scanned(c, 0x48, LOWER), shadow(c, 1, 32)),
                  canvas(c, scanned(c, 0x4c, UPPER), shadow(c, 2, 256))]
    w, h = layers[0].size
    bg = Image.new("RGBA", (w, h))
    bg.putdata([(96, 96, 96, 255) if (x // 8 + y // 8) & 1 else (64, 64, 64, 255) for y in range(h) for x in range(w)])
    pic = None if addr else plane(c)
    if pic:
        bg = pic.resize((w, h)).convert("RGBA")
    for img in layers:
        bg.alpha_composite(img)
    bg.convert("RGB").save(args[1])


main()
