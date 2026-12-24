#!/usr/bin/env python3
"""ksurface.py — the stock kernel's call surface: every entry point in its own
code that the rest of the firmware calls, with what a thunk for it has to
match.

The open kernel replaces the kernel's code, so every one of these addresses
has to answer — `openkernel/abi/` is where they are implemented and
`notes/openkernel.md` tracks which. For each entry point this prints:

  addr  callers  frames            class  args
  - callers: how many call sites outside the kernel's own code reach it
  - frames: the `[regs],imm` its call sites specify, which a thunk must repeat
    exactly, because the call instruction does the saving and the `ret` undoes
    it (one frame per entry point, or the entry point is being read wrong)
  - class: which control-block table the function indexes off the kernel block
    (+0xCC tasks, and one per class above that), so a nameless entry point at
    least declares what kind of object it works on
  - args: the argument registers its call sites load, as a hint at the shape

Usage: ksurface.py [--all] [--traps] [ADDR…]
  --all     every entry point, not just the ones with external callers
  --traps   write openkernel/abi/traps.S and traps.ld: a trap stub for every
            entry point that has no thunk yet, which logs the call and its
            arguments and returns E_OK, so a spliced boot names the calls it
            wants instead of them being guessed
"""
import os
import re
import sqlite3
import sys

DB = os.environ.get('FW_DB', os.path.join(os.path.dirname(__file__), '..',
                                          'disasm', 'fw.db'))
KLO, KHI = 0x7D9A0000, 0x7D9A9400          # the kernel's own code in block 00
KBLK = 0x8FF00004                          # pointers to the per-core kernel blocks

# What is already implemented, from openkernel/abi/abi.S.
KNOWN = {
    0x7D9A06D3: 'acre_tsk', 0x7D9A0C1D: 'clr_flg', 0x7D9A173B: 'dly_tsk',
    0x7D9A19CA: 'exd_tsk', 0x7D9A19D2: 'ext_tsk', 0x7D9A682B: 'set_flg', 0x7D9A6935: 'sig_sem',
    0x7D9A7BA0: 'trcv_mbf', 0x7D9A7F81: 'tsnd_mbf', 0x7D9A8156: 'twai_sem',
    0x47001E45: 'twai_flg', 0x47001A05: 'iset_flg', 0x47001B0A: 'sns_ctx',
    0x7D9C5AB8: 'irq_register', 0x7D9A07DD: 'act_tsk', 0x7D9A0A18: 'chg_pri',
    0x7D9A236F: 'isig_tim', 0x7D9A8314: 'wai_flg', 0x7D9A8454: 'wai_sem',
    0x7D9A1C14: 'get_tid', 0x7D9A0127: 'acre_dtq', 0x7D9A79D4: 'trcv_dtq',
    0x7D9A16D7: 'dis_dsp', 0x7D9A17C7: 'ena_dsp', 0x7D9A6CAE: 'sns_dsp',
    0x7D9A01E1: 'acre_flg',
    0x7D9A0635: 'acre_sem',
    0x7D9A0259: 'acre_mbf',
    0x7D9A12F3: 'del_mbf',
    0x7D9A1447: 'del_sem',
    0x7D9A16CE: 'del_tsk',
    0x7D9A1C58: 'get_tim',
    0x7D9A24D4: 'iwup_tsk',
    0x7D9A228E: 'isig_sem', 0x7D9A2226: 'isig_sem',
    0x7D9A77BB: 'sus_tsk',
    0x7D9A8540: 'wup_tsk',
    0x7D9A2122: 'ipsnd_dtq',
}

# Entry points the kernel keeps in on-chip SRAM (0x47001000 onwards, copied
# there from 0x7E9DA800 before the kernel starts).  Only these three are
# reached from outside the kernel's own code: the other SRAM routines — the
# lock/unlock pair at 0x47001B7F/0x47001BFE among them — are called by the
# kernel itself and go away with it.  `irq_register` is firmware code rather
# than the kernel's, so it is listed here too rather than being scanned for.
EXTRA = (0x47001A05, 0x47001B0A, 0x47001E45, 0x7D9C5AB8)

# Addresses the scan finds that are not service calls:
SKIP = {
    # c_start's hand-off: a bare `jmp` into the kernel's own per-core start.
    # The splice patches this one instruction, so it must not get a trap.
    0x7D9A008C: 'the kernel start (c_start hands off here)',
    # a `call` decoded out of the static object tables around 0x7D9AC700,
    # which are data: its one caller is at 0x7D9AC630, inside them.
    0x7D9A6289: 'a call decoded out of the static object tables',
}
# The control-block table offset in the kernel block, per class.  The 14
# tables at +0xCC..+0x100 are the µITRON 4.0 object classes in the spec's own
# order, which the known calls confirm: tsk at +0xCC (acre_tsk), sem at +0xD0
# (sig_sem, twai_sem), flg at +0xD4 (set_flg, clr_flg) and mbf at +0xE8
# (tsnd_mbf, trcv_mbf) all land where that order puts them.
CLASS = {0xCC: 'tsk', 0xD0: 'sem', 0xD4: 'flg', 0xD8: 'dtq', 0xDC: 'pdq',
         0xE0: 'mbx', 0xE4: 'mtx', 0xE8: 'mbf', 0xEC: 'por', 0xF0: 'mpf',
         0xF4: 'mpl', 0xF8: 'cyc', 0xFC: 'alm', 0x100: 'isr'}

db = sqlite3.connect(DB)


def func_end(addr):
    r = db.execute('select end from func where addr=?', (addr,)).fetchone()
    return r[0] if r and r[0] else addr + 0x200


def body(addr):
    return db.execute('select addr,mnem,ops from insn where addr >= ? and addr < ?'
                      ' order by addr', (addr, func_end(addr))).fetchall()


def klass(addr):
    """Which control-block table the function indexes, if it indexes one."""
    seen = []
    for _, mnem, ops in body(addr):
        if not mnem.startswith('mov'):
            continue
        for m in re.finditer(r'\((\d+),a\d\)', ops or ''):
            off = int(m.group(1))
            if off in CLASS and CLASS[off] not in seen:
                seen.append(CLASS[off])
    return '|'.join(seen)


def arg_regs(callers, dst):
    """Which argument registers the call sites load just before the call."""
    regs = set()
    for src in callers:
        rows = db.execute('select mnem,ops from insn where addr < ? and addr > ?'
                          ' order by addr desc limit 8', (src, src - 40)).fetchall()
        for mnem, ops in rows:
            if not mnem.startswith('mov'):
                continue
            m = re.match(r'.*,([da]\d)$', ops or '')
            if m:
                regs.add(m.group(1))
    return ','.join(sorted(regs))


TRAPS_S = """/* Generated by tools/ksurface.py --traps — do not edit.
 *
 * A trap stub for every entry point of the stock kernel that the camera's own
 * code calls and this kernel does not answer yet (openkernel/abi/abi.S has
 * the ones it does).  Each stub is a five-byte `jmp` at the address the
 * camera calls, because the entry points are as little as eight bytes apart;
 * the body it jumps to packs the stock convention's arguments and the call
 * site into a block, hands it to abi_trap() to log, and returns E_OK with the
 * `ret [regs],imm` that address's call sites specify.
 *
 * So a spliced boot prints the calls the camera's software actually wants, in
 * the order it wants them, instead of them being guessed from the call graph.
 */

\t.macro TRAP addr, sym, regs, imm
\t.section .abi.trap.\\sym,"ax"
\t.global _trap_entry_\\sym
_trap_entry_\\sym:
\tjmp _trap_body_\\sym
\t.text
_trap_body_\\sym:
\tadd -40,sp
\tmov d0,(12,sp)
\tmov d1,(16,sp)
\tmov a0,(20,sp)
\tmov a1,(24,sp)
\tmov (\\imm+44,sp),d0\t\t/* the caller's first stack word: imm+4 */
\tmov d0,(28,sp)
\tmov (\\imm+40,sp),d0\t\t/* and its return address, at imm */
\tmov d0,(32,sp)
\tmov sp,a1
\tadd 12,a1
\tmov a1,d1\t\t\t/* &args */
\tmov \\addr,d0\t\t\t/* which entry point this is */
\tcall _abi_trap,[],0
\tadd 40,sp
\tret [\\regs],\\imm
\t.endm

"""

TRAPS_LD = """/* Generated by tools/ksurface.py --traps — do not edit.
 *
 * Where each trap stub goes: the address the camera's compiled code calls
 * that service call at.  tools/splice.py checks every one of these against
 * the address in its own name as it writes the image. */
"""

SRAM_LO, SRAM_IMG = 0x47001000, 0x7E9DA800   # the kernel's on-chip SRAM, and
                                             # the block 00 bytes it is copied from

def traps(rows):
    """Write openkernel/abi/traps.S and traps.ld for the unanswered rows."""
    here = os.path.dirname(os.path.abspath(__file__))
    out = os.path.join(here, '..', 'openkernel', 'abi')
    s, ld = [TRAPS_S], []
    n = 0
    for dst, _o, _t, frames, cls, _r in rows:
        if dst in KNOWN or dst in SKIP:
            continue
        if len(frames) != 1:
            print('%08x: %d frames, no trap' % (dst, len(frames)), file=sys.stderr)
            continue
        regs, imm = frames[0].rsplit(',', 1)
        sym = '%08x' % dst
        s.append('\tTRAP 0x%08X, %s, "%s", %s\t/* %s */\n'
                 % (dst, sym, regs.strip('[]'), imm, cls or '?'))
        sec = '\t.abi.trap.%s 0x%08X : { KEEP(*(.abi.trap.%s)) }\n' % (sym, dst, sym)
        if SRAM_LO <= dst < SRAM_LO + 0x1000:
            sec = sec[:-2] + ' AT(0x%08X) }\n' % (SRAM_IMG + dst - SRAM_LO)
        ld.append((dst, sec))
        n += 1
    with open(os.path.join(out, 'traps.S'), 'w') as f:
        f.write(''.join(s))
    with open(os.path.join(out, 'traps.ld'), 'w') as f:   # by address, as ld reads it
        f.write(TRAPS_LD + ''.join(sec for _, sec in sorted(ld)))
    print('%s/traps.S, %s/traps.ld: %d trap stubs' % (out, out, n))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('-')]
    want_all = '--all' in sys.argv
    as_traps = '--traps' in sys.argv

    if args:
        targets = [int(a, 16) for a in args]
    else:
        targets = [a for (a,) in db.execute(
            'select distinct dst from xref where kind like "%call%"'
            ' and dst >= ? and dst < ? order by dst', (KLO, KHI))]
        targets += [a for a in EXTRA if a not in targets]

    rows = []
    for dst in targets:
        callers = [s for (s,) in db.execute(
            'select src from xref where dst=? and kind like "%call%"', (dst,))]
        outside = [s for s in callers if not (KLO <= s < KHI)]
        if not outside and not want_all:
            continue
        frames = set()
        for src in callers:
            r = db.execute('select ops from insn where addr=?', (src,)).fetchone()
            if r and r[0] and ',' in r[0]:
                frames.add(r[0].split(',', 1)[1])
        rows.append((dst, len(outside), len(callers), sorted(frames),
                     klass(dst), arg_regs(outside[:6], dst)))

    rows.sort(key=lambda r: -r[1])
    if as_traps:
        traps(rows)
        return

    print('%-10s %7s %7s  %-22s %-8s %s' %
          ('addr', 'extern', 'total', 'frame', 'class', 'args / name'))
    for dst, o, t, frames, cls, regs in rows:
        f = frames[0] if len(frames) == 1 else ('%d frames!' % len(frames)
                                                if frames else '-')
        note = KNOWN.get(dst) or SKIP.get(dst) or regs
        print('%08x %7d %7d  %-22s %-8s %s' %
              (dst, o, t, f, cls or '-', note))
    sites = sum(r[1] for r in rows)
    done = sum(r[1] for r in rows if r[0] in KNOWN)
    print('\n%d entry points, %d answered, %d not service calls, %d left'
          % (len(rows), sum(1 for r in rows if r[0] in KNOWN),
             sum(1 for r in rows if r[0] in SKIP),
             sum(1 for r in rows if r[0] not in KNOWN and r[0] not in SKIP)))
    print('%d of the %d call sites outside the kernel reach a call that is '
          'answered (%d%%)' % (done, sites, 100 * done / sites))


main()
