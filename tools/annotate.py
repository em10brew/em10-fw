#!/usr/bin/env python3
"""Annotate an objdump listing of 00.main-code-01.bin: mov/call immediates that
point at a C string inside the image get the string as a trailing comment."""
import re, sys
B = 0x7D991020
img = open(sys.argv[1], 'rb').read()
def cstr(addr):
    o = addr - B
    if not (0 <= o < len(img)) or (o and img[o-1] not in (0,)):
        return None
    e = img.find(b'\0', o, o + 200)
    s = img[o:e]
    if e < 0 or len(s) < 4 or any(c < 0x20 and c not in (9, 10) or c > 0x7e for c in s):
        return None
    return s.decode().replace('\n', '\\n')
imm = re.compile(r'\tmov\t(-?\d+),')
out = open(sys.argv[3], 'w')
for line in open(sys.argv[2]):
    m = imm.search(line)
    if m:
        s = cstr(int(m.group(1)) & 0xffffffff)
        if s:
            line = line.rstrip('\n') + f'\t; "{s}"\n'
    out.write(line)
