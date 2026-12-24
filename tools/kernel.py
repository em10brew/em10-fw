#!/usr/bin/env python3
"""kernel.py — the RTOS's static object configuration, read out of block 00.

  kernel.py tasks [CPU]   the task table: id, name, priority, stack, entry
  kernel.py names [CLASS] the object name registries (tsk/sem/flg/mbf)
  kernel.py scan          every name registry the image holds, with its bounds
  kernel.py check LOG…    compare the registries with `od <class> all` output
                          captured from the camera's shell or em10emu

The kernel keeps, per core, a table of static task parameters and a registry
of object names.  A registry entry is `{char name[24]; u16 id}` (26 bytes) and
its `id` is the kernel id the object gets at boot, so the registry alone names
everything a dump of the control blocks finds.  See notes/rtos.md.
"""
import os
import re
import struct
import sqlite3
import sys

IMG = os.environ.get('FW_IMG', os.path.join(os.path.dirname(__file__),
                     '..', 'unpacked', 'OLY_E_113_1400.dissected', '00.main-code-01.bin'))
DB = os.environ.get('FW_DB', os.path.join(os.path.dirname(__file__), '..', 'disasm', 'fw.db'))
BASE = 0x7D991020

# Static task parameters (the pointer at each core's kernel block +0x7C):
# `{u32 id; u32 tskatr; u32 flags; void *task; u32 itskpri; u32 stksz;
# void *stk}`, 0x1C per row, a zero id ending the table.  The id is the whole
# object id, cpu << 12 | local id, with bit 15 set for the "L" class tasks
# (the only ones given a stack of their own here).
TASK_TABLE = {0: 0x7D9A9330, 1: 0x7D9ACD5C, 2: 0x7D9AC700}
# Name registries per object class and core.  tsk and mbf are the bases the
# kernel's own id->name lookups load (0x7D9C8256, 0x7D9C82D0); sem and flg are
# the remaining runs, confirmed against `od sem/flg all`.
REGISTRY = {
    'tsk': {0: 0x7D9F0B88, 1: 0x7D9F1C86, 2: 0x7D9F200A},
    'sem': {0: 0x7D9F2208, 1: 0x7D9F2F28, 2: 0x7D9F3018},
    'flg': {0: 0x7D9F30CC, 1: 0x7D9F485A, 2: 0x7D9F4AB2},
    'mbf': {0: 0x7D9F4DDC, 1: 0x7D9F6876, 2: 0x7D9F6A92},
}
NAME_OK = re.compile(rb'[A-Za-z0-9_][A-Za-z0-9_./-]*\Z')


def image():
    return open(IMG, 'rb').read()


def entry(img, addr):
    """One registry entry at addr, or None if it is not one."""
    o = addr - BASE
    if o < 0 or o + 26 > len(img):
        return None
    nm, i = img[o:o + 24], struct.unpack_from('<H', img, o + 24)[0]
    k = nm.find(b'\0')
    if k < 0:
        k = 24                       # a name that fills the field, no terminator
    if k < 1 or any(b for b in nm[k:]) or not NAME_OK.match(nm[:k]):
        return None
    return nm[:k].decode(), i


def registry(img, addr, limit=4096):
    out = []
    while len(out) < limit:
        e = entry(img, addr + 26 * len(out))
        if e is None:
            return out
        out.append(e)
    return out


def symbols():
    db = sqlite3.connect(DB)
    nm = dict(db.execute('select addr, name from func where name is not null'))
    try:
        nm.update(dict(db.execute('select addr, name from label')))
    except sqlite3.OperationalError:
        pass
    return nm


def tasks(img, cpu):
    """[(id, name, class, atr, pri, stksz, stk, entry, exinf)] for one core."""
    names = {i: n for n, i in registry(img, REGISTRY['tsk'][cpu])}
    a, out = TASK_TABLE[cpu], []
    for k in range(512):
        oid, atr, exinf, ent, pri, stksz, stk = struct.unpack_from(
            '<7I', img, a - BASE + 0x1C * k)
        if not oid:
            break
        i = oid & 0xFFF
        assert (oid >> 12) & 7 == cpu, (cpu, hex(oid))
        out.append((i, names.get(i, '?'), 'L' if oid & 0x8000 else 'P',
                    atr, pri, stksz, stk, ent, exinf))
    return out


def cmd_tasks(argv):
    img, sym = image(), symbols()
    for cpu in ([int(argv[0])] if argv else (0, 1, 2)):
        ts = tasks(img, cpu)
        print(f'== cpu{cpu}: {len(ts)} static tasks, table {TASK_TABLE[cpu]:#x}')
        print(' id  name                      cls atr  pri  stack   stk        entry')
        for i, nm, cls, atr, pri, stksz, stk, ent, _x in ts:
            s = sym.get(ent, '')
            print(f'{i:3d}  {nm:24s}  {cls}  {atr:3d}  {pri:3d}  {stksz:#07x}  '
                  f'{stk and f"{stk:08x}" or "kernel  "}   {ent:08x} {s}')


def cmd_names(argv):
    img = image()
    for cls in (argv if argv else REGISTRY):
        for cpu, a in REGISTRY[cls].items():
            r = registry(img, a)
            print(f'== {cls}{cpu or ""}: {len(r)} names, registry {a:#x}')
            for nm, i in sorted(r, key=lambda e: e[1]):
                print(f'{i:4d}  {nm}')


def cmd_scan(argv):
    """Find every name registry in the image, not just the known ones."""
    img = image()
    a, known = BASE, {v for c in REGISTRY.values() for v in c.values()}
    while a < BASE + len(img) - 26:
        if entry(img, a) is None:
            a += 2
            continue
        r = registry(img, a)
        if len(r) >= 8:
            ids = [i for _, i in r]
            tag = ' '.join(f'{c}{n}' for c, m in REGISTRY.items() for n, v in m.items() if v == a)
            print(f'{a:08x} n={len(r):4d} ids {min(ids)}..{max(ids)}  '
                  f'{r[0][0]} .. {r[-1][0]}  {tag}')
        a += 26 * max(len(r), 1)


def cmd_check(argv):
    """Compare the registries with `od <class> all` output from the shell."""
    hdr = {'pri  bpri': 'tsk', 'semcnt': 'sem', 'IFLGPTN': 'flg',
           'dtqcnt': 'dtq', 'mpri': 'mbx', 'MBFSZ': 'mbf'}
    seen, cls = {}, None
    for path in argv:
        for line in open(path, errors='replace'):
            s = line.replace('[uart0]', '').rstrip()
            if 'id  Name' in s:
                cls = next((v for k, v in hdr.items() if k in s), None)
                continue
            m = cls and re.match(r'\s*(\d+)\s+([A-Za-z0-9_]+)\s+(\d)\s+[A-Za-z-]+\s', s)
            if m:
                seen.setdefault((cls, int(m.group(3))), {})[int(m.group(1))] = m.group(2)
    img, bad = image(), 0
    for (cls, cpu), d in sorted(seen.items()):
        if cls not in REGISTRY:
            print(f'{cls}{cpu}: {len(d)} objects, no registry decoded')
            continue
        r = {i: nm for nm, i in registry(img, REGISTRY[cls][cpu])}
        wrong = [(i, nm, r[i]) for i, nm in sorted(d.items())
                 if i in r and not r[i].startswith(nm)]
        dyn = [nm for i, nm in sorted(d.items()) if i not in r]
        bad += len(wrong)
        print(f'{cls}{cpu}: {len(d)} dumped, {len(r) - 1} named by the registry, '
              f'{len(wrong)} wrong' + (f' {wrong[:4]}' if wrong else '') +
              (f', {len(dyn)} made at run time: {" ".join(dyn)}' if dyn else ''))
    print('mismatches', bad)
    return 1 if bad else 0


CMDS = {'tasks': cmd_tasks, 'names': cmd_names, 'scan': cmd_scan, 'check': cmd_check}

if __name__ == '__main__':
    if len(sys.argv) < 2 or sys.argv[1] not in CMDS:
        sys.exit(__doc__)
    sys.exit(CMDS[sys.argv[1]](sys.argv[2:]))
