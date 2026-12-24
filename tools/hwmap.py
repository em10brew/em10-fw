#!/usr/bin/env python3
"""Compare the peripherals two firmwares use, from their tools/mkdb.py databases.

  hwmap.py pages DB...                 registers named per 64 KiB page, one column per DB
  hwmap.py bases DB:IMG:BASE           peripheral base addresses held in tables, with their users
  hwmap.py move MATCH.db [PAGE...]     where A's registers went in B; PAGE (9e00) lists them
  hwmap.py irq DB:IMG:BASE REGFN...    IRQ, second argument (level or core) and handler of each
                                       constant registration through the functions REGFN, with
                                       the pages the handler touches
  hwmap.py uses MATCH.db               how many of the firmware addresses named by the plugin
                                       loader, patch.py and em10emu the match finds

MATCH.db comes from fwmatch.py build. pages and move only see addresses written
as immediates. A driver that adds offsets to a base from a table looks absent
there (the Mark III's SD host does), so check bases before calling a block gone.
"""
import bisect, collections, glob, os, re, sqlite3, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REG = re.compile(r'(?<![\w.])(-?\d{8,}|0x9[0-9a-f]{7}\b)')
IRQ_BLOCKS = (0x9920, 0x9930, 0x99B0)   # one per core, touched by every handler


def opendb(p):
    return sqlite3.connect(f'file:{p}?mode=ro', uri=True)


def regs_in(ops):
    v = [int(x, 0) & 0xffffffff for x in REG.findall(ops)]
    return [x for x in v if 0x98000000 <= x < 0xA0000000]


def named(db):
    """{instruction address: first register it names}"""
    q = "select addr,ops from insn where mnem not in ('call','calls') and (ops like '%0x9%' or ops like '%-1%')"
    return {a: r[0] for a, o in db.execute(q) for r in [regs_in(o)] if r}


class Fw:
    def __init__(self, spec):
        db, img, base = spec.split(':')
        self.db, self.img, self.base = opendb(db), open(img, 'rb').read(), int(base, 16)
        self.funcs = self.db.execute('select addr,end from func order by addr').fetchall()
        self.starts = [a for a, _ in self.funcs]

    def inside(self, a): return self.base <= a < self.base + len(self.img)

    def func(self, a):
        i = bisect.bisect_right(self.starts, a) - 1
        return self.funcs[max(i, 0)]


def pages(paths):
    sets = [set(named(opendb(p)).values()) for p in paths]
    count = [collections.Counter(v >> 16 for v in s) for s in sets]
    print('page  regs in each | same address as in the first')
    for g in sorted(set().union(*count)):
        n = [c[g] for c in count]
        if max(n) < 3: continue
        print(f'{g:04x} ', *(f'{x:4}' for x in n), '|',
              *(f'{sum(v >> 16 == g for v in sets[0] & s):4}' for s in sets[1:]))


def bases(spec):
    f = Fw(spec)
    users = collections.defaultdict(set)
    for a, o in f.db.execute("select addr,ops from insn where ops glob '*[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]*'"):
        for x in re.findall(r'(?<![\w.])(-?\d{8,}|0x[0-9a-f]{8})\b', o):
            users[int(x, 0) & 0xffffffff].add(f.func(a)[0])
    o = -f.base & 3
    for i in range(o, len(f.img) - 4, 4):
        v = int.from_bytes(f.img[i:i + 4], 'little')
        a = f.base + i
        if 0x98000000 <= v < 0xA0000000 and not v & 0xfff and a in users:
            print(f'{a:#x}: {v:#x}  used by {len(users[a])} functions,', *(hex(x) for x in sorted(users[a])[:4]))


def move(path, want):
    m = opendb(path)
    spec = dict(m.execute('select k,v from meta'))
    here = lambda s: s.split(':')[0]
    A, B = named(opendb(here(spec['a']))), named(opendb(here(spec['b'])))
    pair = dict(m.execute('select a,b from pair'))
    to, lost = collections.defaultdict(collections.Counter), collections.Counter()
    for a, v in A.items():
        b = pair.get(a)
        if b is None: lost[v >> 16] += 1
        elif b in B: to[v][B[b]] += 1
    print('page  regs followed same-address | went to page:count | instructions with no match')
    for g, n in sorted(collections.Counter(v >> 16 for v in set(A.values())).items()):
        if n < 3: continue
        t = [(v, c.most_common(1)[0][0]) for v, c in to.items() if v >> 16 == g]
        p = collections.Counter(w >> 16 for _, w in t).most_common(5)
        print(f'{g:04x} {n:5} {len(t):5} {sum(v == w for v, w in t):5} |', *(f'{k:04x}:{x}' for k, x in p), '|', lost[g])
    for g in want:
        for v in sorted(to):
            if v >> 16 == int(g, 16): print(f'{v:08x} ->', *(f'{w:08x} x{n}' for w, n in to[v].most_common(3)))


def irq(spec, fns):
    f = Fw(spec)

    def touched(a, depth, seen):
        c = collections.Counter()
        if a in seen or depth > 2 or not f.inside(a): return c
        seen.add(a)
        for i, mn, o in f.db.execute('select addr,mnem,ops from insn where addr>=? and addr<? order by addr',
                                     (a, min(f.func(a)[1], a + 0x600))).fetchall():
            c.update(v >> 12 for v in regs_in(o) if v >> 16 not in IRQ_BLOCKS)
            if mn == 'call': c.update(touched(int(o.split(',')[0], 16), depth + 1, seen))
            if mn in ('ret', 'retf', 'rets', 'rti') and depth == 0 and c: break
        return c

    out = []
    for fn in fns:
        for src, in f.db.execute("select src from xref where dst=? and kind like 'call%'", (int(fn, 16),)).fetchall():
            n = cpu = h = None
            for mn, o in f.db.execute('select mnem,ops from insn where addr<? order by addr desc limit 14', (src,)):
                if mn in ('ret', 'retf', 'rets', 'jmp'): break
                x = re.match(r'(-?\d+),([ad][0-3])$', o)
                v = 0 if mn == 'clr' else int(x[1]) & 0xffffffff if x and mn == 'mov' else None
                r = o if mn == 'clr' else x and x[2]
                if v is None: continue
                if f.inside(v): h = h or v
                elif r == 'd0' and v < 0x200 and n is None: n = v
                elif r == 'd1' and v < 0x200 and cpu is None: cpu = v
            if n is not None: out.append((n, src, cpu, h))
    print('irq  d1  handler     registered at  pages the handler touches')
    for n, src, cpu, h in sorted(out):
        p = touched(h, 0, set()).most_common(3) if h else []
        print(f'{n:3}  {"?" if cpu is None else cpu:2}  {hex(h) if h else "?":10}  {src:#x}    ', *(f'{k:x}000:{c}' for k, c in p))


def uses(path):
    m, fw = opendb(path), opendb(os.path.join(ROOT, 'disasm/fw.db'))
    ends = dict(fw.execute('select addr,end from func'))
    starts = sorted(ends)
    score = dict(m.execute('select a,score from func'))
    P = lambda *g: [x for y in g for x in glob.glob(os.path.join(ROOT, y))]
    for tag, files in (('loader', P('plugins/loader/*.[chS]', 'plugins/loader/*.ld', 'plugins/loader/mk1/*', 'plugins/sdk/*',
                                       '../em10-loader/loader/*.[chS]', '../em10-loader/loader/*.ld', '../em10-loader/sdk/*')),
                       ('patch.py', P('tools/patch.py')), ('em10emu', P('emu/*.[ch]'))):
        text = ''.join(open(x, errors='replace').read() for x in files if os.path.isfile(x))
        fs = set()
        for x in re.findall(r'0x(7[DdEe][0-9A-Fa-f]{6})\b', text):
            a = int(x, 16)
            f = starts[max(bisect.bisect_right(starts, a) - 1, 0)]
            if not f <= a < ends[f]: continue
            called, first, rets = fw.execute(
                'select (select ncallers from func where addr=?),(select mnem from insn where addr>=? order by addr limit 1),'
                "(select count(*) from insn where addr>=? and addr<? and mnem in ('ret','retf','rets','jmp'))",
                (f, f, f, ends[f])).fetchone()
            if rets and (called or first == 'movm'): fs.add(f)
        c = collections.Counter('not found' if f not in score else 'identical' if score[f] > .9999 else
                                '>=0.9' if score[f] >= .9 else '>=0.6' if score[f] >= .6 else 'weak' for f in fs)
        print(f'{tag:9} {len(fs):4} functions:', ', '.join(f'{k} {c[k]}' for k in ('identical', '>=0.9', '>=0.6', 'weak', 'not found')))


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) < 2 or a[0] not in ('pages', 'bases', 'move', 'irq', 'uses'): sys.exit(__doc__)
    if a[0] == 'pages': pages(a[1:])
    elif a[0] == 'bases': bases(a[1])
    elif a[0] == 'move': move(a[1], a[2:])
    elif a[0] == 'irq': irq(a[1], a[2:])
    else: uses(a[1])
