#!/usr/bin/env python3
"""Parse the objdump listing into disasm/fw.db (sqlite) for querying:
insn(addr,len,mnem,ops,imm), xref(src,dst,kind), str(addr,s), func(addr,...)."""
import os, re, sqlite3, sys
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
B = int(os.environ.get('FW_BASE', '0x7D991020'), 16)
img = Path(os.environ.get('FW_IMG', ROOT / 'unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin')).read_bytes()
END = B + len(img)
db = sqlite3.connect(os.environ.get('FW_DB', ROOT / 'disasm/fw.db'))
db.executescript('''
drop table if exists insn; drop table if exists xref; drop table if exists str;
create table insn(addr integer primary key, len int, mnem text, ops text, imm int);
create table xref(src int, dst int, kind text);
create table str(addr integer primary key, s text);
''')
line_re = re.compile(r'^([0-9a-f]{8}):\t((?:[0-9a-f]{2} )+)\s*\t(\S+)\s*(.*)$')
cont_re = re.compile(r'^([0-9a-f]{8}):\t((?:[0-9a-f]{2} )+)\s*$')
rows, xrefs = [], []
prev = None
for line in open(os.environ.get('FW_RAW', ROOT / 'disasm/main-code.raw.s')):
    m = line_re.match(line)
    if not m:
        c = cont_re.match(line)
        if c and prev is not None:
            prev[1] += len(c.group(2).split())
        continue
    a = int(m.group(1), 16); n = len(m.group(2).split()); mn = m.group(3); ops = m.group(4)
    if mn == 'break':
        prev = None; continue
    imm = None
    im = re.match(r'(-?\d+),', ops)
    if im: imm = int(im.group(1)) & 0xffffffff
    prev = [a, n, mn, ops, imm]
    rows.append(prev)
    if mn in ('call', 'calls', 'jmp') or mn.startswith('b') and mn not in ('btst','bset','bclr','break'):
        t = re.match(r'0x([0-9a-f]+)', ops)
        if t: xrefs.append((a, int(t.group(1), 16), mn))
    if mn == 'mov' and imm is not None and B <= imm < END:
        xrefs.append((a, imm, 'imm'))
db.executemany('insert into insn values(?,?,?,?,?)', rows)
db.executemany('insert into xref values(?,?,?)', xrefs)
for m in re.finditer(rb'(?<=\x00)[\x09\x0a\x0d\x20-\x7e]{2,}(?=\x00)', img):
    db.execute('insert into str values(?,?)', (B + m.start(), m.group().decode()))
db.execute('create index xd on xref(dst)'); db.execute('create index xs on xref(src)')
db.commit()
print(len(rows), 'insns', len(xrefs), 'xrefs')
