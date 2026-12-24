#!/usr/bin/env python3
"""splice.py [OUT] — write the open kernel into the camera's own firmware.

Takes openkernel/build/splice.elf (`make splice`) and a dissected v1.4
firmware and produces a dissected firmware whose block 00 is the camera's own
code with its kernel replaced:

  - the kernel's code, rodata and data go in the 0xFF padding at 0x7DC9E000,
    and the one flash read c_start makes before it releases the other two
    cores is stretched to cover that padding, because everything else the
    camera loads it loads from inside its own kernel, after the hand-off;
  - a five-byte `jmp` goes at every entry point of the stock kernel the
    camera's compiled code calls — into a thunk where the open kernel answers
    that call, into a trap stub where it does not yet;
  - and three more `jmp`s take the hand-off: c_start's own
    (0x7D9A008C, whose stock content is a jump into the kernel's per-core
    start) and the end of CPU1's and CPU2's boot paths.

Everything is checked rather than assumed: that each stub landed on the
address in its own name, that the hand-off points hold the instruction they
are expected to hold, and that nothing of the kernel's own image is written
over anything but 0xFF padding.

Nothing here touches unpacked/; output goes to patched/splice.dissected.
"""
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / 'unpacked/OLY_E_113_1400.dissected'
XML = ROOT / 'unpacked/OLY_E_113_1400.xml'
ELF = ROOT / 'openkernel/build/splice.elf'
READELF = ROOT / 'xbin/bin/mn10300-elf-readelf'
OBJCOPY = ROOT / 'xbin/bin/mn10300-elf-objcopy'

BASE = 0x7D991020          # load address of 00.main-code-01.bin
KLO, KHI = 0x7D9A0000, 0x7D9A9400          # the stock kernel's own code
PAD_LO, PAD_HI = 0x7DC9E000, 0x7DD00000    # the padding run the kernel lives in

# Getting the kernel's own code into RAM.
#
# `patch.py load-padding` stretches the first entry of the section table at
# 0x7D9988E8 so that c_start's copy covers the padding — but that copy does
# not run in c_start at all: the table is walked from inside the kernel, by
# the boot task the kernel's own start activates (the 0x21D800 read happens at
# t=3.2 ms, after the hand-off at 2.8 ms).  By then this kernel is the kernel,
# and it has to already be in RAM.
#
# What does run early is the one read c_start makes itself, of
# 0x7D9A0000..0x7DA70800 into the uncached alias, before it even releases CPU1
# and CPU2.  Its size is computed as `end + (-0x7D9A0000)`, and raising that
# constant stretches the read through the padding this kernel is linked into,
# leaving the end-of-code global the same instruction stores untouched.  It
# costs 3.5 MB of flash reading at boot instead of 0.8 MB.
EARLY_READ = (0x7D9911EE, '00 00 66 82', '00 f8 8e 82')   # 0xD0800 -> 0x360000
EARLY_READ_END = 0x7DD00000

# The camera's own irq_register (0x7D9C5AB8) stays in place in the splice, and
# one thing it does has to go: when it routes an IRQ to one core it **clears
# that IRQ's route on the other two**.  IRQ 120 is each core's own mailbox,
# which is how this kernel yields a core, and every core registers it for
# itself — so the first time the camera registered its own cross-core IRQ 120
# for CPU1, CPU0's and CPU2's yield stopped arriving and the boot wedged with
# BOOT_CPU1 and BOOT_CPU2 ready and never running.  The open kernel's own
# thunk for this call leaves the other cores alone for the same reason
# (notes/openkernel.md); here the two stores are nops.
IRQ_ROUTE_CLEAR = (0x7D9C5B99, 'f3 4e f3 4f', 'cb cb cb cb')

# The hand-off points and the stock instruction at each: `jmp` to the kernel's
# per-core start, which is what the splice replaces.
HANDOFF = {
    '.splice.cpu0': (0x7D9A008C, 0x7D9A2A84),
    '.splice.cpu1': (0x7D999448, 0x7D9A2A91),
    '.splice.cpu2': (0x7D999844, 0x7D9A2A9F),
}


def jmp(at, to):
    """`jmp d32`: 0xDC and a displacement from the instruction's address."""
    return bytes([0xDC]) + struct.pack('<i', to - at)


def sections():
    """[(name, lma, bytes)] for every allocatable section of splice.elf."""
    rd = lambda *a: subprocess.run([READELF, *a, str(ELF)], capture_output=True,
                                   check=True, text=True).stdout
    # the LOAD segments, which are what carry a section's load address: .data
    # is linked at the uncached alias of its own load address
    segs = []
    for line in rd('-lW').splitlines():
        f = line.split()
        if len(f) > 5 and f[0] == 'LOAD':
            segs.append((int(f[2], 16), int(f[3], 16), int(f[5], 16)))

    def lma_of(vma):
        for vaddr, paddr, size in segs:
            if vaddr <= vma < vaddr + size:
                return vma - vaddr + paddr
        sys.exit('%#x is in no LOAD segment' % vma)

    out = []
    # `[ 9] name` and `[90] name` split differently, so match rather than split
    row = re.compile(r'^\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-f]+)\s+'
                     r'([0-9a-f]+)\s+([0-9a-f]+)')
    for line in rd('-SW').splitlines():
        m = row.match(line)
        if not m:
            continue
        name, kind, vma, size = m.group(1), m.group(2), int(m.group(3), 16), \
                                int(m.group(5), 16)
        if kind != 'PROGBITS' or size == 0:
            continue
        blob = ROOT / 'openkernel/build/.section.bin'
        subprocess.run([OBJCOPY, '-O', 'binary', '--only-section', name,
                        '--set-section-flags', '%s=alloc,load' % name,
                        str(ELF), str(blob)], check=True)
        data = blob.read_bytes()
        blob.unlink()
        if len(data) != size:
            sys.exit('%s: %d bytes out of the image, %d in it'
                     % (name, len(data), size))
        out.append((name, lma_of(vma), data))
    return out


def main(outdir):
    if not ELF.exists():
        sys.exit('%s: run `make splice` in openkernel/ first' % ELF)
    out = Path(outdir)
    out.mkdir(parents=True, exist_ok=True)
    for f in SRC.iterdir():
        shutil.copy(f, out / f.name)
    (ROOT / 'patched/OLY_E_113_1400.xml').write_text(XML.read_text())
    code = out / '00.main-code-01.bin'
    img = bytearray(code.read_bytes())

    def put(addr, data, what):
        o = addr - BASE
        if o < 0 or o + len(data) > len(img):
            sys.exit('%s: %#x is outside block 00' % (what, addr))
        img[o:o + len(data)] = data

    def expect(addr, want, what):
        o = addr - BASE
        got = bytes(img[o:o + len(want)])
        if got != want:
            sys.exit('%s: expected %s at %#x, found %s'
                     % (what, want.hex(' '), addr, got.hex(' ')))

    # c_start's own flash read, stretched over the padding the kernel is in
    addr, old, new = EARLY_READ
    expect(addr, bytes.fromhex(old), 'early-read')
    put(addr, bytes.fromhex(new), 'early-read')
    print('early-read:   %#x %s -> %s  (c_start loads through %#x)'
          % (addr, old, new, EARLY_READ_END))

    addr, old, new = IRQ_ROUTE_CLEAR
    expect(addr, bytes.fromhex(old), 'irq-route-clear')
    put(addr, bytes.fromhex(new), 'irq-route-clear')
    print('irq-route:    %#x %s -> %s  (it no longer clears the other cores)'
          % (addr, old, new))

    nstub = npad = 0
    for name, lma, data in sections():
        if name in HANDOFF:
            at, to = HANDOFF[name]
            if lma != at:
                sys.exit('%s: linked at %#x, not %#x' % (name, lma, at))
            expect(at, jmp(at, to), name)           # the stock hand-off
            put(at, data, name)
            print('%-13s %#x  %s -> this kernel' % (name, at, data.hex(' ')))
            continue
        if KLO <= lma < KHI:
            # over the stock kernel's own code: a thunk, a trap stub, or the
            # wait the secondary cores need before .text is loaded.  The
            # generated traps carry the address they belong at in their name
            if name.startswith('.abi.trap.'):
                want = int(name.rsplit('.', 1)[1], 16)
                if lma != want:
                    sys.exit('%s: linked at %#x, not at the address in its '
                             'name' % (name, lma))
            if lma + len(data) > KHI:
                sys.exit('%s at %#x runs past the stock kernel\'s code'
                         % (name, lma))
            put(lma, data, name)
            nstub += 1
            if not name.startswith('.abi.'):
                print('%-13s %#x..%#x  %d bytes'
                      % (name, lma, lma + len(data), len(data)))
            continue
        # the kernel's own image, which may only go over padding, and has to
        # be inside what the stretched early read brings in
        if not (PAD_LO <= lma and lma + len(data) <= min(PAD_HI, EARLY_READ_END)):
            sys.exit('%s: %#x..%#x is outside the padding run'
                     % (name, lma, lma + len(data)))
        expect(lma, b'\xff' * len(data), name + ' (padding)')
        put(lma, data, name)
        print('%-13s %#x..%#x  %d bytes' % (name, lma, lma + len(data),
                                            len(data)))
        npad += 1

    code.write_bytes(img)
    print('%d stubs at the stock kernel\'s entry points, %d sections in the '
          'padding\n%s' % (nstub, npad, out))


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else ROOT / 'patched/splice.dissected')
