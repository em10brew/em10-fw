#!/usr/bin/env python3
"""A raw frame for em10emu's sensor (EMU_RAW) from a picture or an ORF.

  rawframe.py PICTURE OUT.raw [--stops N]

The frame is the camera's format 0x107: 4640 x 3472 photosites, RGGB, 12 bits
packed ten to 16 bytes, black at 256. The picture (JPEG, PNG ...) is scaled and
cropped to 4608 x 3456 at (8, 8), where the firmware crops, made linear, taken
back through the colour matrix and white balance the firmware uses at start-up
and mosaicked, so that the emulator's picture looks like it. --stops changes
the light. An ORF's photosites are copied as they are (needs LibRaw's
unprocessed_raw), and its colours then depend on the white balance."""
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

MEM, ROWS, W, H, AT = 4640, 3472, 4608, 3456, 8
BLACK, WHITE = 256, 3600
# the emulated camera's gains and matrix (image job input +0x3D0, +0x3E0), over 128
GAIN = np.array([256, 128, 230]) / 128
MATRIX = np.array([[208, -72, -8], [-28, 176, -20], [9, -56, 175]]) / 128


def pack12(raw):
    v = raw.reshape(raw.shape[0], -1, 5, 2).astype(np.uint32)
    p0, p1 = v[..., 0], v[..., 1]
    out = np.zeros((*v.shape[:2], 16), np.uint8)
    out[:, :, :15] = np.stack([p0 & 0xff, p0 >> 8 | (p1 & 15) << 4, p1 >> 4], -1).reshape(*v.shape[:2], 15)
    return out.tobytes()


def from_picture(path, stops=0.0):
    im = Image.open(path).convert('RGB')
    s = max(W / im.width, H / im.height)
    im = im.resize((max(W, round(im.width * s)), max(H, round(im.height * s))), Image.BILINEAR)
    l, t = (im.width - W) // 2, (im.height - H) // 2
    a = np.asarray(im.crop((l, t, l + W, t + H)))
    v = np.arange(256) / 255
    lin = np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4).astype(np.float32)
    back = (np.linalg.inv(MATRIX) / GAIN[:, None] * 2 ** stops).astype(np.float32)
    raw = np.empty((H, W), np.float32)
    for dy, dx, c in ((0, 0, 0), (0, 1, 1), (1, 0, 1), (1, 1, 2)):
        raw[dy::2, dx::2] = lin[a[dy::2, dx::2]] @ back[c]
    raw = np.clip(np.rint(BLACK + raw * WHITE), 0, 4095).astype(np.uint16)
    return np.pad(raw, ((AT, ROWS - H - AT), (AT, MEM - W - AT)), mode='reflect')


def from_orf(path):
    with tempfile.TemporaryDirectory() as d:
        f = Path(d) / 'in.orf'
        f.write_bytes(Path(path).read_bytes())
        subprocess.run(['unprocessed_raw', '-T', str(f)], check=True, stdout=subprocess.DEVNULL)
        a = np.asarray(Image.open(next(Path(d).glob('*.tif*'))))
    out = np.full((ROWS, MEM), BLACK, np.uint16)
    h, w = min(ROWS, a.shape[0]), min(MEM, a.shape[1])
    out[:h, :w] = np.minimum(a[:h, :w], 4095)
    return out


def make(path, out, stops=0.0):
    raw = from_orf(path) if str(path).lower().endswith('.orf') else from_picture(path, stops)
    Path(out).write_bytes(pack12(raw))


if __name__ == '__main__':
    a = sys.argv[1:]
    stops = 0.0
    if '--stops' in a:
        i = a.index('--stops')
        stops = float(a[i + 1])
        del a[i:i + 2]
    if len(a) != 2:
        sys.exit(__doc__)
    make(a[0], a[1], stops)
