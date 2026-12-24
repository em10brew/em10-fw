#!/usr/bin/env python3
"""show.py ADDR [N|-fn]  — print N insns from ADDR (or the whole function with -fn)
with hex immediates, string refs and function names. ADDR may be a func name."""
import os, re, sqlite3, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
db = sqlite3.connect(os.environ.get('FW_DB', ROOT + '/disasm/fw.db'))
strs = {}
names = dict(db.execute('select addr, coalesce(name, printf("sub_%x",addr)) from func'))
try: names.update(dict(db.execute('select addr,name from label')))
except sqlite3.OperationalError: pass
def sname(v):
    r = db.execute('select s from str where addr=?', (v,)).fetchone()
    return r[0] if r else None
def hexify(ops):
    def rep(m):
        v = int(m.group(0)); u = v & 0xffffffff
        return hex(u) if abs(v) >= 10 else m.group(0)
    return re.sub(r'(?<![\w.])-?\d+(?![\w])', rep, ops)
def fmt(a, n, mn, ops):
    o = hexify(ops); cmt = []
    for t in re.findall(r'0x[0-9a-f]+', o):
        v = int(t, 16)
        if v in names: cmt.append(names[v])
        s = sname(v)
        if s: cmt.append('"' + s[:70].replace('\n','\\n') + '"')
    return f'{a:08x}  {mn:7s} {o}' + (('   ; ' + ' | '.join(cmt)) if cmt else '')
arg = sys.argv[1]
if re.fullmatch(r'(0x)?[0-9a-fA-F]{8}', arg): a = int(arg, 16)
else: a = db.execute('select addr from func where name=? or name like ?', (arg, arg)).fetchone()[0]
mode = sys.argv[2] if len(sys.argv) > 2 else '-fn'
if mode == '-fn':
    r = db.execute('select addr,end from func where addr<=? order by addr desc limit 1', (a,)).fetchone()
    if r and r[0] == a: lo, hi = r
    else: lo, hi = a, a + 0x200
    print(f'== {names.get(lo, hex(lo))} @ {lo:#x}  callers: ' +
          ', '.join(names.get(s2, hex(s2)) for (s2,) in db.execute(
          "select f.addr from xref x join func f on f.addr=(select addr from func where addr<=x.src order by addr desc limit 1) where x.dst=? and x.kind in ('call','calls') limit 8", (lo,))))
    q = db.execute('select addr,len,mnem,ops from insn where addr>=? and addr<? order by addr', (lo, min(hi, lo+0x2000)))
else:
    q = db.execute('select addr,len,mnem,ops from insn where addr>=? order by addr limit ?', (a, int(mode)))
for row in q: print(fmt(row[0], row[1], row[2], row[3]))
