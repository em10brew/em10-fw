#!/usr/bin/env python3
"""List RTOS tasks from an em10emu core: python3 rtos.py CORE [FW_BLOCK00] [-f]

TCB (0x78 bytes, table of pointers at per-CPU kernel block +0xCC, indexed by
id-1): +0x00/+0x04 wait queue links, +0x08 priority, +0x0A base priority,
+0x0C state (µITRON TTS_*: 1 run, 2 ready, 4 wait, 8 suspend, 0x10 dormant),
+0x0E wait type, +0x10 id, +0x18 saved sp, +0x4C entry, +0x50 initial
priority, +0x54 stack size, +0x58 stack.  Names come from the firmware's
static registry (`{char name[24]; u16 id}`, tools/kernel.py) and, for tasks
acre_tsk made at run time, from the kernel's dynamic table in RAM.
"""
import struct
import sys
from core import Core

TTW = {1: "slp", 2: "dly", 4: "sem", 8: "flg", 0x10: "sdtq", 0x20: "rdtq", 0x40: "mbx",
       0x80: "mtx", 0x100: "smbf", 0x200: "rmbf", 0x400: "cal", 0x800: "acp", 0x1000: "mpf", 0x2000: "mpl"}
STATE = {1: "RUN", 2: "RDY", 4: "WAI", 8: "SUS", 0xc: "WAS", 0x10: "DMT"}
KBLK = 0x8FF00004
# per firmware, by block 00's address: its end, the static task names, the
# dynamic table (+ 0x480 per core) and the file
MODELS = {
    0x7D991020: (0x7EBB0000, (0x7D9F0B88, 0x7D9F1C86, 0x7D9F200A), 0xA0A3E6D0,
                 "../unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin"),
    0x60021020: (0x61480FE0, (0x60095300, 0x60096368, 0x60096890), 0xA1BE33D0,
                 "../donors/em10mk2/fw.dissected/00.main-code-01.bin"),
}
CODE = 0x7D991020


def names(block, cpu):
    """id -> name from the static registry in block 00."""
    blk = open(block, "rb").read()
    a, out = MODELS[CODE][1][cpu] - CODE, {}
    while True:
        nm, i = blk[a:a + 24], struct.unpack_from("<H", blk, a + 24)[0]
        k = nm.find(b"\0")
        nm = nm[:24 if k < 0 else k]
        if not nm or any(c < 33 or c > 126 for c in nm):
            return out
        out.setdefault(i, nm.decode())
        a += 26


def dynamic(c, cpu):
    """id -> name for the tasks acre_tsk made at run time."""
    b, out = MODELS[CODE][2] + 0x480 * cpu, {}
    for k in range(64):
        nm = c.read(b + 0x12 * k, 16).split(b"\0")[0]
        if nm:
            out[c.u16(b + 0x12 * k + 0x10) & 0xFFF] = nm.decode("latin1")
    return out


def frames(c, t):
    """Return addresses on a waiting task's stack (saved SP at TCB +0x18)."""
    sp = c.u32(t + 0x18)
    out = []
    for i in range(128):
        v = c.u32(sp + 4 * i)
        if CODE <= v < MODELS[CODE][0]:
            out.append(v)
    return out


def main():
    global CODE
    c = Core(sys.argv[1])
    CODE = next((a for a in MODELS if c.read(MODELS[a][1][0], 8) == b"DBG_OUT\0"), CODE)
    block = (sys.argv[2] if len(sys.argv) > 2 and not sys.argv[2].startswith("-") else
             MODELS[CODE][3])
    deep = "-f" in sys.argv
    for cpu in range(3):
        blk = c.u32(KBLK + 4 * cpu)
        if not blk:
            continue
        tbl = c.u32(blk + 0xCC)
        nm = names(block, cpu)
        nm.update(dynamic(c, cpu))
        print(f"-- cpu{cpu}")
        for i in range(1, c.u16(c.u32(blk + 0x3C) + 2) + 1):
            t = c.u32(tbl + 4 * (i - 1))
            if not 0x60000000 <= c.norm(t) < 0x80000000:
                continue
            st, wt = c.u16(t + 0xC), c.u16(t + 0xE)
            ent = c.u32(t + 0x4C)
            if st in (0, 0x10) or not ent:
                continue
            print(f"{i:3d} {nm.get(i, '?'):24s} {STATE.get(st, hex(st)):4s} "
                  f"{TTW.get(wt, hex(wt)) if st & 4 else '':5s} obj={c.u32(t):08x} "
                  f"pri={c.u16(t + 8):3d} entry={ent:08x}")
            if deep and st & 4:
                print("      " + " ".join(f"{a:08x}" for a in frames(c, t)[:14]))


main()
