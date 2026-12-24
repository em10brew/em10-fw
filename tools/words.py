#!/usr/bin/env python3
"""words.py ADDR N [cols] — dump N u32 words from ADDR, annotating string/function/code pointers."""
import os, sqlite3, struct, sys, bisect
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
db = sqlite3.connect(os.environ.get('FW_DB', ROOT + '/disasm/fw.db'))
B = int(os.environ.get('FW_BASE','0x7D991020'),16)
img = open(os.environ.get('FW_IMG', ROOT + '/unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin'),'rb').read()
names = dict(db.execute('select addr, coalesce(name, printf("sub_%x",addr)) from func'))
try: names.update(dict(db.execute('select addr,name from label')))
except sqlite3.OperationalError: pass
a = int(sys.argv[1], 16); n = int(sys.argv[2]); cols = int(sys.argv[3]) if len(sys.argv) > 3 else 1
def ann(v):
    r = db.execute('select s from str where addr=?', (v,)).fetchone()
    if r: return '"' + r[0][:40].replace('\n', '\\n') + '"'
    if v in names: return names[v]
    if B <= v < B + len(img):
        if db.execute('select 1 from insn where addr=?', (v,)).fetchone(): return f'code_{v:x}'
        return f'&{v:x}'
    return f'{v:#x}' if v > 0xffff else str(v)
for i in range(0, n, cols):
    ws = struct.unpack_from(f'<{cols}I', img, a - B + i*4)
    print(f'{a+i*4:08x}: ' + '  '.join(ann(v) for v in ws))
