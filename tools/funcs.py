#!/usr/bin/env python3
"""Derive functions (call targets), assign insns, collect referenced strings,
guess names from identifier-like strings and source file names."""
import os, re, sqlite3, bisect
from collections import defaultdict, Counter
db = sqlite3.connect(os.environ.get('FW_DB', 'disasm/fw.db'))
B = int(os.environ.get('FW_BASE', '0x7D991020'), 16)
starts = sorted({d for (d,) in db.execute("select distinct dst from xref where kind in ('call','calls')")})
starts = [s for s in starts if db.execute('select 1 from insn where addr=?', (s,)).fetchone()]
# prologue-detected functions (reached only through pointers): movm push right
# after a return/branch or a padding gap
prev = None
extra = set()
for a, n, mn, ops in db.execute('select addr,len,mnem,ops from insn order by addr'):
    if mn == 'movm' and ops.endswith(',(sp)') and prev is not None and (
            prev[2] in ('ret','retf','rets','rti','jmp','bra') or prev[0] + prev[1] != a):
        extra.add(a)
    prev = (a, n, mn)
starts = sorted(set(starts) | extra)
strs = dict(db.execute('select addr,s from str'))
fstr = defaultdict(list)
ncall = Counter(d for (d,) in db.execute("select dst from xref where kind in ('call','calls')"))
for src, dst in db.execute("select src,dst from xref where kind='imm'"):
    if dst in strs:
        i = bisect.bisect_right(starts, src) - 1
        if i >= 0: fstr[starts[i]].append(strs[dst])
# a log string that starts with an identifier that looks like a C/C++ function
# name: has '_' or an inner capital (camelCase), >= 8 chars
ident = re.compile(r'^\s*[\[<(]?(?:ASSERT\s+|ERR\s*|ERROR\s*)?([A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)?)\s*(?:\(\)|\(|\s*:|\]|>| start| end| in| out|$)')
def fnlike(t):
    return len(t) >= 8 and ('_' in t.strip('_') or re.search(r'[a-z][A-Z]', t)) and not t.isupper()
cfile = re.compile(r'([A-Za-z0-9_]+\.(?:c|cpp|cxx|h))\b')
db.executescript('drop table if exists func; create table func(addr integer primary key, end int, name text, file text, ncallers int, nstr int);')
rows = []
for i, s in enumerate(starts):
    e = starts[i+1] if i+1 < len(starts) else s
    L = fstr.get(s, [])
    names = Counter(); files = Counter()
    for t in L:
        m = ident.match(t)
        if m and fnlike(m.group(1)): names[m.group(1)] += 1
        for f in cfile.findall(t): files[f] += 1
    rows.append((s, e, names.most_common(1)[0][0] if names else None,
                 files.most_common(1)[0][0] if files else None, ncall[s], len(L)))
db.executemany('insert into func values(?,?,?,?,?,?)', rows)
db.commit()
n = len(rows); named = sum(1 for r in rows if r[2]); filed = sum(1 for r in rows if r[3])
print(n, 'funcs', named, 'named', filed, 'with file')
