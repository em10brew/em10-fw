#!/usr/bin/env python3
"""Read an em10emu -m core: python3 core.py CORE ADDR [N] (dump N words), or import and use Core."""
import struct
import sys

CPU_SIZE = None


class Core:
    def __init__(self, path):
        d = open(path, "rb").read()
        assert d[:8] == b"EMCORE01"
        # cpu_t: regs[32], fpregs 32*4, id, running, halted, (pad) icount u64, irq_level, irq_group, vbase, sysreg[0x800] u16, (pad)
        csz = 32 * 4 + 32 * 4 + 4 * 3 + 4 + 8 + 4 * 3 + 0x1000 + 4
        self.cpus = []
        off = 8
        for i in range(3):
            regs = struct.unpack_from("<32I", d, off)
            self.cpus.append(dict(regs=regs, sysreg=d[off + csz - 0x1004: off + csz - 4]))
            off += csz
        self.pages = {}
        while off < len(d):
            a, = struct.unpack_from("<I", d, off)
            self.pages[a] = d[off + 4: off + 4 + 4096]
            off += 4100

    def norm(self, a):
        if 0xA0000000 <= a < 0xC0000000:
            return a - 0x40000000
        return a

    def read(self, a, n):
        out = bytearray()
        a = self.norm(a)
        while n > 0:
            p = a & ~0xfff
            o = a - p
            k = min(n, 4096 - o)
            out += self.pages.get(p, bytes(4096))[o:o + k]
            a += k
            n -= k
        return bytes(out)

    def u32(self, a):
        return struct.unpack("<I", self.read(a, 4))[0]

    def u16(self, a):
        return struct.unpack("<H", self.read(a, 2))[0]

    def cstr(self, a, n=128):
        return self.read(a, n).split(b"\0")[0].decode("latin1")


if __name__ == "__main__":
    c = Core(sys.argv[1])
    a = int(sys.argv[2], 16)
    n = int(sys.argv[3], 0) if len(sys.argv) > 3 else 16
    for i in range(n):
        print(f"{a + 4 * i:08x}: {c.u32(a + 4 * i):08x}")
