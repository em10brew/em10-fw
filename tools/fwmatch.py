#!/usr/bin/env python3
"""Find what one firmware's addresses became in another build or model.

  fwmatch.py build OUT.db A.db:A.bin:BASE B.db:B.bin:BASE   match the two
  fwmatch.py find OUT.db ADDR...                            where ADDR went
  fwmatch.py diff OUT.db ADDR [BEFORE AFTER | ADDR2]        both sides of the code
                                                            there (ADDR2: pair it with this)
  fwmatch.py stats OUT.db

A.db and B.db are tools/mkdb.py databases with tools/funcs.py's functions.
OUT.db holds addresses and scores only. The parsed databases are kept next to
it as OUT.db.a and OUT.db.b and the alignments as OUT.db.align, which makes
the next run quick; delete them after changing a firmware database.

Every function becomes a sequence of instructions with the build's own
addresses masked: `fine` keeps immediates and offsets, `coarse` only the
mnemonic, registers and operand shape. Seeds are functions whose fine
sequence, debug name or set of strings is unique on both sides. A matched
pair is aligned instruction by instruction, and each aligned pair of
addresses votes for one more match: a call target or a pointer to a function
for that function, anything else for a piece of data. Matched tables are
walked word by word and vote the same way. The functions between two matched
neighbours are aligned in order. This repeats until nothing new comes.

Scores: a function's is the share of instructions, of the longer side, that
align with the same fine form (1.0 = identical but for addresses). `votes`
is how many aligned references agree and `against` how many point elsewhere.
"""
import array, bisect, collections, difflib, math, multiprocessing, os, pickle, re, sqlite3, struct, sys, time

NUM = re.compile(r'(?<![\w.])(-?\d{4,}|0x[0-9a-f]+)')
ENDS = {'ret', 'retf', 'rets', 'rti', 'jmp', 'bra'}


def addressy(v):
    """Could this be an address that a different link moves? The peripherals
    (0x9.......) and the CPU page are the same on every model."""
    return 0x40000000 <= v < 0x90000000 or 0xA0000000 <= v < 0xC0000000


class Fw:
    def __init__(self, spec):
        db, img, base = spec.split(':')
        self.base, self.img = int(base, 16), open(img, 'rb').read()
        self.end = self.base + len(self.img)
        c = sqlite3.connect(f'file:{db}?mode=ro', uri=True)
        self.addr, self.fine, self.coarse = array.array('I'), array.array('I'), array.array('I')
        self.ref, self.kind = array.array('I'), bytearray()
        flow = bytearray()          # 1 ends a function, 2 conditional branch
        tgt = array.array('I')
        memo = {}
        for a, mn, ops in c.execute('select addr,mnem,ops from insn order by addr'):
            m = memo.get((mn, ops))
            if m is None:
                ref, kind, t = 0, 0, 0
                branch = mn in ('call', 'calls', 'jmp') or mn[0] == 'b' and mn not in ('btst', 'bset', 'bclr')
                def rep(x):
                    nonlocal ref, kind, t
                    s = x.group(1)
                    v = int(s, 0) & 0xffffffff
                    if branch and s.startswith('0x'):
                        if mn in ('call', 'calls', 'jmp'):
                            ref, kind = v, 1 if mn != 'jmp' else 2
                        t = v
                        return '@'
                    if addressy(v):
                        ref, kind = v, 3
                        return '@'
                    return s
                f = mn + ' ' + NUM.sub(rep, ops)
                g = re.sub(r'(?<![\w.])-?(0x[0-9a-f]+|\d+)', '#', f).replace('@', '#')
                fl = (1 if mn in ENDS else 2 if branch and mn[0] == 'b' else 0)
                m = (hash(f) & 0xffffffff, hash(g) & 0xffffffff, ref, kind, fl, t)
                if len(memo) < 3000000: memo[(mn, ops)] = m
            self.addr.append(a); self.fine.append(m[0]); self.coarse.append(m[1])
            self.ref.append(m[2]); self.kind.append(m[3]); flow.append(m[4]); tgt.append(m[5])
        del memo
        self.strs = dict(c.execute('select addr,s from str'))
        rows = c.execute('select addr,name from func order by addr').fetchall()
        self.name = {a: n for a, n in rows if n}
        self.funcs = {}             # start address -> (first insn, end insn)
        starts = [a for a, _ in rows]
        for i, s in enumerate(starts):
            nxt = starts[i + 1] if i + 1 < len(starts) else s
            k, stop = self.at(s), self.at(nxt)
            # up to the last return no forward branch jumps over; what follows
            # before the next known start is a function only pointers reach
            while k < stop:
                far, j, table = 0, k, False
                while j < stop:
                    if flow[j] and tgt[j]:
                        if flow[j] == 2 or self.kind[j] == 0 or tgt[j] < nxt:
                            if tgt[j] > far and tgt[j] < nxt: far = tgt[j]
                    if flow[j] == 1:
                        n = self.addr[j + 1] if j + 1 < stop else nxt
                        if tgt[j] == 0 and self.is_jmpreg(j): table = True
                        # past a switch's jump only a prologue starts a function
                        if far < n and (not table or n < nxt and self.prologue(n)): j += 1; break
                    j += 1
                if j - k < 4000: self.funcs[self.addr[k]] = (k, j)
                k = j
        self.starts = sorted(self.funcs)
        self.pos = {a: i for i, a in enumerate(self.starts)}

    def is_jmpreg(self, j):
        o = self.addr[j] - self.base
        return self.img[o] == 0xF0 and self.img[o + 1] & 0xFC == 0xF4

    def prologue(self, a):
        o = a - self.base               # movm [..],(sp) or add -n,sp
        return self.img[o] == 0xCF or self.img[o:o + 2] == b'\xf8\xfe' and self.img[o + 2] > 0x7f

    def at(self, a):
        return bisect.bisect_left(self.addr, a)

    def owner(self, a):
        i = bisect.bisect_right(self.starts, a) - 1
        if i < 0: return None
        f = self.starts[i]
        k, j = self.funcs[f]
        return f if a <= self.addr[j - 1] else None

    def word(self, a):
        return struct.unpack_from('<I', self.img, a - self.base)[0]

    def inside(self, a):
        return self.base <= a < self.end


def load(job):
    spec, keep = job
    if os.path.exists(keep):
        with open(keep, 'rb') as f: return pickle.load(f)
    F = Fw(spec)
    with open(keep, 'wb') as f: pickle.dump(F, f, 5)
    return F


CACHE, SIDES, JOBS = {}, [], 4


def _align(pair):
    return pair, align(*SIDES, *pair)


def ahead(pairs):
    """Fill CACHE for these pairs, on JOBS processes when there are many."""
    todo = [p for p in set(pairs) if p not in CACHE]
    if len(todo) < 400:
        for p in todo: align(*SIDES, *p)
        return
    todo.sort(key=lambda p: SIDES[0].funcs[p[0]][0] * 40503 % 65521)
    with multiprocessing.get_context('fork').Pool(JOBS) as pool:
        CACHE.update(pool.imap_unordered(_align, todo, 64))


def align(A, B, fa, fb):
    """(range if identical, else None; [(insn a, insn b)]; score)"""
    got = CACHE.get((fa, fb))
    if got is not None: return got
    (i, j), (k, l) = A.funcs[fa], B.funcs[fb]
    n, m = j - i, l - k
    if n == m and A.fine[i:j] == B.fine[k:l]:
        r = (range(n), None, 1.0)
    elif max(n, m) > 3 * min(n, m) + 12:
        r = (None, None, 0.0)
    else:
        ca, cb = A.coarse[i:j].tolist(), B.coarse[k:l].tolist()
        # most pairs differ in one place: only what is between the common
        # start and the common end goes through the slow comparison
        h = t = 0
        while h < min(n, m) and ca[h] == cb[h]: h += 1
        while t < min(n, m) - h and ca[n - 1 - t] == cb[m - 1 - t]: t += 1
        pairs, x, y = [(z, z) for z in range(h)], h, h
        ca, cb = ca[h:n - t], cb[h:m - t]
        blocks = [(p + h, q + h, s) for p, q, s in
                  difflib.SequenceMatcher(None, ca, cb, False).get_matching_blocks()[:-1]] + [(n - t, m - t, t)]
        for p, q, s in blocks:
            if p - x == q - y: pairs += [(x + t, y + t) for t in range(p - x)]
            pairs += [(p + t, q + t) for t in range(s)]
            x, y = p + s, q + s
        same = sum(A.fine[i + p] == B.fine[k + q] for p, q in pairs)
        r = (None, pairs, same / max(n, m))
    CACHE[(fa, fb)] = r
    return r


def pairs_of(A, B, fa, fb):
    ident, pairs, _ = align(A, B, fa, fb)
    if ident is not None: return ((x, x) for x in ident)
    return pairs or ()


def build(out, sa, sb):
    t0 = time.time()
    say = lambda *x: print(f'{time.time() - t0:6.0f}s', *x, flush=True)
    with multiprocessing.get_context('fork').Pool(2) as pool:
        A, B = pool.map(load, [(sa, out + '.a'), (sb, out + '.b')])
    SIDES[:] = A, B
    # alignments of an earlier run still hold for functions of the same extent
    ext = lambda p: (A.funcs.get(p[0]), B.funcs.get(p[1]))
    if os.path.exists(out + '.align'):
        with open(out + '.align', 'rb') as f:
            CACHE.update((p, r) for p, e, r in pickle.load(f) if e == ext(p))
    say(len(A.funcs), 'and', len(B.funcs), 'functions')
    fmap, back, how = {}, {}, {}
    dmap = {}
    size = lambda F, f: F.funcs[f][1] - F.funcs[f][0]

    def take(fa, fb, why):
        if fa in fmap or fb in back: return False
        fmap[fa], back[fb], how[fa] = fb, fa, why
        return True

    def unique(F, key):
        d = collections.defaultdict(list)
        for f in F.starts:
            k = key(F, f)
            if k is not None: d[k].append(f)
        return {k: v[0] for k, v in d.items() if len(v) == 1}

    def seed(key, why, least):
        ua, ub, n = unique(A, key), unique(B, key), 0
        ahead((fa, ub[k]) for k, fa in ua.items() if k in ub)
        for k, fa in ua.items():
            fb = ub.get(k)
            if fb and align(A, B, fa, fb)[2] >= least: n += take(fa, fb, why)
        say('seed', why, n)

    def refs(F, f):
        i, j = F.funcs[f]
        return [F.ref[k] for k in range(i, j) if F.kind[k]]

    def code(F, f):
        i, j = F.funcs[f]
        return F.fine[i:j].tobytes() if j - i >= 10 else None

    def code_strings(F, f):
        i, j = F.funcs[f]
        s = [F.strs[r] for r in refs(F, f) if r in F.strs]
        return (F.fine[i:j].tobytes(), *s) if s else None

    def strings(F, f):
        s = tuple(sorted({F.strs[r] for r in refs(F, f) if r in F.strs and len(F.strs[r]) >= 6}))
        return s or None

    seed(code_strings, 'code+strings', 0)
    seed(code, 'code', 0)
    seed(lambda F, f: F.name.get(f), 'name', .3)
    seed(strings, 'strings', .3)

    dvotes, fvotes = {}, {}
    def tally(table, a, b, w=1):
        table.setdefault(a, collections.Counter())[b] += w

    astr = {}
    for F, d in ((A, 0), (B, 1)):
        for a, s in F.strs.items():
            if len(s) >= 5: astr.setdefault(s, ([], []))[d].append(a)

    for turn in range(14):
        fvotes, dvotes = {}, {}
        for fa, fb in fmap.items():
            i, k = A.funcs[fa][0], B.funcs[fb][0]
            for p, q in pairs_of(A, B, fa, fb):
                ka, kb = A.kind[i + p], B.kind[k + q]
                if not ka or ka != kb: continue
                ra, rb = A.ref[i + p], B.ref[k + q]
                if (ra in A.funcs) != (rb in B.funcs): continue
                tally(fvotes if ra in A.funcs else dvotes, ra, rb)
        for s, (la, lb) in astr.items():
            if len(la) == len(lb) == 1: tally(dvotes, la[0], lb[0], 3)
        # tables: from a matched address up to the next one that is known
        known = sorted(a for a in dvotes if A.inside(a) and not a & 3)
        for n, a in enumerate(known):
            (b, v), = dvotes[a].most_common(1)
            if not B.inside(b) or b & 3 or a in A.strs: continue
            stop = min(known[n + 1] if n + 1 < len(known) else a + 4096, a + 4096, A.end - 3)
            miss = 0
            for x in range(a, stop, 4):
                y = x - a + b
                if y + 4 > B.end: break
                wa, wb = A.word(x), B.word(y)
                if A.inside(wa) and B.inside(wb):
                    if (wa in A.funcs) == (wb in B.funcs):
                        tally(fvotes if wa in A.funcs else dvotes, wa, wb)
                elif wa != wb and not (addressy(wa) and addressy(wb)):
                    miss += 1
                    if miss > 3: break
        new = 0
        rev = collections.defaultdict(collections.Counter)
        for a, c in fvotes.items():
            for b, v in c.items(): rev[b][a] += v
        ahead((a, b) for a, c in fvotes.items() if a not in fmap for b, _ in c.most_common(3) if b not in back)
        for a, c in sorted(fvotes.items(), key=lambda x: -max(x[1].values())):
            if a in fmap: continue
            for b, v in c.most_common(3):
                if b in back: continue
                s = align(A, B, a, b)[2]
                small = size(A, a) < 8
                lead = v * 2 > sum(c.values()) and v * 2 > sum(rev[b].values())
                if (lead and (s >= .35 or small and s >= .2 or v >= 4 and s >= .2)) or s >= .85 and not small:
                    new += take(a, b, 'refs')
                    break
        # runs of unmatched functions between matched neighbours
        near, gaps, prev = 0, [], None
        for i, a in enumerate(A.starts):
            if a not in fmap: continue
            if prev is not None and i - prev > 1:
                pb, qb = B.pos[fmap[A.starts[prev]]], B.pos[fmap[a]]
                ga = A.starts[prev + 1:i]
                gb = [b for b in B.starts[pb + 1:qb] if b not in back] if qb > pb else []
                if gb and len(ga) <= 40 and len(gb) <= 40: gaps.append((ga, gb))
            prev = i
        close = lambda x, y: size(A, x) <= 2 * size(B, y) + 4 and size(B, y) <= 2 * size(A, x) + 4
        ahead((x, y) for ga, gb in gaps
              for x, y in (zip(ga, gb) if len(ga) == len(gb) else ((x, y) for x in ga for y in gb if close(x, y))))
        for ga, gb in gaps:
            if len(ga) == len(gb):
                for x, y in zip(ga, gb):
                    if align(A, B, x, y)[2] >= (.5 if size(A, x) >= 8 else .7): near += take(x, y, 'order')
                continue
            for x in ga:
                best = sorted(((align(A, B, x, y)[2], y) for y in gb if y not in back and close(x, y)), reverse=True)[:2]
                if best and best[0][0] >= .7 and (len(best) == 1 or best[1][0] < best[0][0] - .1):
                    near += take(x, best[0][1], 'order')
        say('round', turn, 'by reference', new, 'by order', near, 'matched', len(fmap))
        if new + near < 5: break

    with open(out + '.align', 'wb') as f: pickle.dump([(p, ext(p), r) for p, r in CACHE.items()], f, 5)
    db = sqlite3.connect(out)
    db.executescript('''drop table if exists func; drop table if exists data; drop table if exists meta; drop table if exists pair;
        create table func(a integer primary key, b int, score real, votes int, against int, how text, insns int);
        create table data(a int, b int, votes int, primary key(a,b));
        create table pair(a integer primary key, b int, same int);
        create table meta(k text, v text);''')
    db.executemany('insert into meta values(?,?)', [('a', sa), ('b', sb)])
    for fa, fb in fmap.items():
        c = fvotes.get(fa, {})
        v = c.get(fb, 0) if c else 0
        db.execute('insert into func values(?,?,?,?,?,?,?)',
                   (fa, fb, align(A, B, fa, fb)[2], v, sum(c.values()) - v if c else 0, how[fa], size(A, fa)))
        i, k = A.funcs[fa][0], B.funcs[fb][0]
        db.executemany('insert or ignore into pair values(?,?,?)',
                       [(A.addr[i + p], B.addr[k + q], A.fine[i + p] == B.fine[k + q]) for p, q in pairs_of(A, B, fa, fb)])
    db.executemany('insert into data values(?,?,?)', [(a, b, v) for a, c in dvotes.items() for b, v in c.items()])
    db.commit()
    say('written')


IMAGES = {}


def image(db, side):
    """(bytes, base, the four word lanes sorted, and where each sorted word sits)"""
    import numpy as np
    if side not in IMAGES:
        _, img, base = db.execute('select v from meta where k=?', (side,)).fetchone()[0].split(':')
        d = open(img, 'rb').read()
        lanes = []
        for s in range(4 if side == 'b' else 0):
            w = np.frombuffer(d[s:s + (len(d) - s) // 4 * 4], '<u4')
            o = np.argsort(w, kind='stable')
            lanes.append((w[o], o))
        IMAGES[side] = d, int(base, 16), lanes
    return IMAGES[side]


def content(db, a, words=24):
    """The places in B whose words are A's around `a`, its pointers followed
    through the map: [(share of the weight, address)], best first. A word
    counts 1 / log of how often it occurs, and one that is everywhere (zero,
    all ones) not at all."""
    import numpy as np
    A, base, _ = image(db, 'a')
    _, bbase, lanes = image(db, 'b')
    if not base <= a < base + len(A): return []
    best = collections.Counter()
    for back in (0, words // 2):
        lo, total, score = a - 4 * back, 0.0, collections.Counter()
        for k in range(words):
            o = lo + 4 * k - base
            if not 0 <= o <= len(A) - 4: continue
            w = struct.unpack_from('<I', A, o)[0]
            if base <= w < base + len(A) or addressy(w):
                r = db.execute('select b from pair where a=?', (w,)).fetchone() or \
                    db.execute('select b from data where a=? order by votes desc', (w,)).fetchone()
                if not r: continue
                w = r[0]
            spans = [np.searchsorted(v, np.uint32(w), 'left') for v, _ in lanes], \
                    [np.searchsorted(v, np.uint32(w), 'right') for v, _ in lanes]
            n = sum(int(h - l) for l, h in zip(*spans))
            if n > 20000: continue
            weight = 1 / (1 + math.log2(1 + n))
            total += weight
            for lane, (l, h) in enumerate(zip(*spans)):
                for i in lanes[lane][1][l:h].tolist(): score[bbase + lane + 4 * (i - k + back)] += weight
        if total > .4:
            for at, v in score.most_common(3): best[at] = max(best[at], v / total)
    return [(s, x) for x, s in best.most_common(3)]


def lookup(db, a):
    """(address, confidence 0-1, text) or None"""
    r = db.execute('select b,same from pair where a=?', (a,)).fetchone()
    if r:
        f = db.execute('select a,b,score,votes,against,how,insns from func where a<=? order by a desc limit 1', (a,)).fetchone()
        t = f'{f[5]}, score {f[2]:.2f} of {f[6]} insns, votes {f[3]}:{f[4]}'
        if a != f[0]: t += f', +{a - f[0]:#x} in {f[0]:#x} -> {f[1]:#x}' + ('' if r[1] else ', this insn differs')
        return r[0], f[2], t
    v = db.execute('select b,votes from data where a=? order by votes desc', (a,)).fetchall()
    if v:
        n = sum(x[1] for x in v)
        return v[0][0], v[0][1] / n, f'data, {v[0][1]} of {n} references agree'
    c = content(db, a)
    if c and c[0][0] >= .5 and (len(c) < 2 or c[1][0] < c[0][0] * .8):
        return c[0][1], c[0][0] * .95, f'content, {c[0][0]:.2f} of the words around it' + (f', next best {c[1][0]:.2f}' if len(c) > 1 else '')
    # between two known neighbours that moved by the same amount
    lo = db.execute('select a,b,max(votes) from data where a=(select max(a) from data where a<?)', (a,)).fetchone()
    hi = db.execute('select a,b,max(votes) from data where a=(select min(a) from data where a>?)', (a,)).fetchone()
    if lo and lo[0] and a - lo[0] < 0x4000:
        same = hi and hi[0] and hi[1] - hi[0] == lo[1] - lo[0]
        return (a + lo[1] - lo[0], .6 if same else .2,
                f'near {lo[0]:#x} -> {lo[1]:#x}' + (f', {hi[0]:#x} moved the same' if same else ', next one moved differently'))
    return None


def listing(spec, lo, hi=None, n=None):
    c = sqlite3.connect(f"file:{spec.split(':')[0]}?mode=ro", uri=True)
    q = 'select addr,mnem,ops from insn where addr>=? ' + ('and addr<? order by addr' if hi else 'order by addr limit ?')
    out = []
    for a, m, o in c.execute(q, (lo, hi or n)).fetchall():
        note = ''
        def rep(x):
            nonlocal note
            v = int(x.group(), 0) & 0xffffffff
            if v < 1 << 28: return x.group()
            r = c.execute('select name from func where addr=?', (v,)).fetchone()
            s = c.execute('select s from str where addr=?', (v,)).fetchone()
            note = f' ;{r[0]}' if r and r[0] else f' "{s[0][:30]!r}"' if s else ''
            return f'{v:#x}'
        t = re.sub(r'(?<![\w.])-?(?:\d{9,}|0x[0-9a-f]+)', rep, o)
        out.append((a, re.sub(r'(?<![\w.])-?(0x[0-9a-f]+|\d+)', '#', m + ' ' + t), f'{a:08x} {m} {t}{note}'))
    return out


def diff(db, a, args):
    """Both listings side by side: `=` the same, `~` other numbers, `<` `>` on one side only"""
    sa, sb = (db.execute('select v from meta where k=?', (k,)).fetchone()[0] for k in 'ab')
    f = db.execute('select a,b,insns from func where a<=? order by a desc limit 1', (a,)).fetchone()
    to = int(args[0], 16) if len(args) == 1 else None
    if to or not f or not lookup(db, a) or 'near' in lookup(db, a)[2]:
        to = to or lookup(db, a)[0]
        L, M = listing(sa, a, n=60), listing(sb, to, n=60)
    else:
        before, after = (int(x) for x in args) if args else (0, 0)
        b = lookup(db, a)[0]
        if args:
            L, M = listing(sa, max(f[0], a - 3 * before), n=before + after), listing(sb, max(f[1], b - 3 * before), n=before + after)
        else:
            top = db.execute('select max(b) from pair where a>=? and a<=?', (f[0], listing(sa, f[0], n=f[2])[-1][0])).fetchone()[0]
            L, M = listing(sa, f[0], n=f[2]), listing(sb, f[1], top + 1)
    x = y = 0
    for p, q, n in difflib.SequenceMatcher(None, [i[1] for i in L], [i[1] for i in M], False).get_matching_blocks():
        for i in range(x, p): print(f'< {L[i][2]}')
        for j in range(y, q): print(f'>{"":>58} {M[j][2]}')
        for i in range(n):
            l, m = L[p + i], M[q + i]
            print('=' if NUM.sub('', l[2][9:]) == NUM.sub('', m[2][9:]) else '~', f'{l[2]:<58.58} {m[2]}')
        x, y = p + n, q + n


if __name__ == '__main__':
    if len(sys.argv) < 3: sys.exit(__doc__)
    cmd, out = sys.argv[1:3]
    if cmd == 'build':
        if os.environ.get('PYTHONHASHSEED') != '0':
            os.execve(sys.executable, [sys.executable, *sys.argv], {**os.environ, 'PYTHONHASHSEED': '0'})
        build(out, *sys.argv[3:5])
    else:
        db = sqlite3.connect(f'file:{out}?mode=ro', uri=True)
        if cmd == 'diff':
            diff(db, int(sys.argv[3], 16), sys.argv[4:])
        elif cmd == 'find':
            for x in sys.argv[3:]:
                r = lookup(db, int(x, 16))
                print(x, '->', f'{r[0]:#x}  {r[1]:.2f}  {r[2]}' if r else 'nothing')
        else:
            for q in ('select how,count(*),round(avg(score),3) from func group by how',
                      'select cast(score*10 as int)/10.0 s,count(*) from func group by s',
                      'select count(distinct a) from data'):
                for r in db.execute(q): print(*r)
