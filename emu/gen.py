#!/usr/bin/env python3
"""Generate the AM33-2 decoder + semantics (isa.inc) from GDB's sim .igen files.

The .igen bodies are used verbatim; emu.h supplies the macros they expect
(State, PC, load_word, genericAdd, EXTEND8 …). Only entries tagged *am33_2
are kept. Bodies that model GDB's host-syscall shortcuts rather than the
hardware are replaced from OVERRIDES, and GDB's own bugs and stubs are
patched from FIXES and BODIES.
"""
import re
import sys
from pathlib import Path

ISA = Path(__file__).parent / "isa"
MODEL = "am33_2"

# GDB treats these as host syscalls / simulator stops. Hardware behaviour is
# routed to emu_trap() so the core decides what they mean.
OVERRIDES = {
    "trap": "PC = cia; nia = emu_trap(EMU_TRAP_TRAP, 0, cia, cia + 2);",
    "syscall": "PC = cia; nia = emu_trap(EMU_TRAP_SYSCALL, %s, cia, cia + 2);",
}

# mulqu (udfu01) imm8/imm16: the operand is zero-extended, as the .igen's own
# comment says, but its body sign-extends it. The firmware multiplies by
# record sizes this way (udfu01 184,d1), which went negative from 128 up.
FIXES = {
    "8.0xf9+4.0x1,01,2.DN0+8.IMM8:D1:::mulqu": ("EXTEND8 (IMM8)", "(IMM8 & 0xff)"),
    "8.0xfb+4.0x1,01,2.DN0+8.IMM16A+8.IMM16B:D2:::mulqu":
        ("EXTEND16 (FETCH16(IMM16A, IMM16B))", "(uint16_t)FETCH16(IMM16A, IMM16B)"),
    "8.0xfd+8.0xb9+4.RM2,4.RN0=RM2+8.IMM24A+8.IMM24B+8.IMM24C:D4b:::mulu":
        ("EXTEND24 (FETCH24 (IMM24A, IMM24B, IMM24C))", "(FETCH24 (IMM24A, IMM24B, IMM24C) & 0xffffff)"),
}

# bsch Dm,Dn (udf07) is a stub in GDB that only sets C. The firmware's slot
# allocator (0x7DE18704: not d0; clr d1; udf07 d0,d1; bcc +2; not d1) needs
# the bit number in Dn and C set when no bit is found; the search runs down
# from bit Dn - 1 (31 for 0), as GDB's AM33 form and Linux's __ilog2_u32 do.
FLOAT2 = """{
  union { uint32_t u; float f; } m, n;
  PC = cia;
  m.u = State.regs[REG_D0 + DM1]; n.u = State.regs[REG_D0 + DN0];
  n.f = n.f %s m.f;
  State.regs[REG_D0 + DN0] = n.u;
}"""

BODIES = {
    # The extension unit's float set (isa/em10.igen) sits on opcodes GDB gives
    # to the AM30 saturation pair and to the AM33-2 FPU: udf04/udf05 multiply
    # and divide; udf14 imm8 0x40 (F9 E0+n 40) converts an integer to float,
    # udf14 imm16 0x0080 (FB E0 80 00) a float to an integer, towards zero
    # and saturating (the library's unsigned conversion, 0x7DA841E1, tests
    # for 0x7FFFFFFF).
    "8.0xf6+4.0x4,2.DM1,2.DN0:D0:::sat16": FLOAT2 % "*",
    "8.0xf6+4.0x5,2.DM1,2.DN0:D0:::sat24": FLOAT2 % "/",
    "8.0xf9+4.0xe,2.0,1.Y,1.X+3.fm,1.0,3.fn,1.0:D1b:::fadd": """{
  union { uint32_t u; float f; } n;
  PC = cia;
  if (b[2] != 0x40) emu_abort(cia, "extension unit function f9 e%x %02x", b[1] & 3, b[2]);
  n.f = (float)(int32_t)State.regs[REG_D0 + (b[1] & 3)];
  State.regs[REG_D0 + (b[1] & 3)] = n.u;
}""",
    "8.0xfb+8.0xe0+3.fm1,1.0,3.fm2,1.0+3.fn,1.0,1.X,1.Y,1.Z,1.0:D2b:::fadd": """{
  union { uint32_t u; float f; } n;
  PC = cia;
  if (b[2] != 0x80 || b[3]) emu_abort(cia, "extension unit function fb e0 %02x %02x", b[2], b[3]);
  n.u = State.regs[REG_D0];
  State.regs[REG_D0] = n.f != n.f ? 0 : n.f >= 2147483648.0f ? 0x7fffffff
    : n.f <= -2147483648.0f ? 0x80000000 : (uint32_t)(int32_t)n.f;
}""",
    "8.0xf6+4.0x7,2.DM1,2.DN0:D0:::bsch": """{
  uint32_t v = State.regs[REG_D0 + DM1];
  int i = (int)((State.regs[REG_D0 + DN0] - 1) & 0x1f);

  PC = cia;
  while (i >= 0 && !(v >> i & 1)) i--;
  PSW &= ~(PSW_C);
  if (i < 0) PSW |= PSW_C;
  else State.regs[REG_D0 + DN0] = i;
}""",
}


def read_entries():
    text = (ISA / "mn10300.igen").read_text()
    text = text.replace(":include::am33:am33.igen", (ISA / "am33.igen").read_text())
    text = text.replace(":include::am33-2:am33-2.igen", "")
    text = text.replace(":include::am33_2:am33-2.igen", (ISA / "am33-2.igen").read_text())
    text += "\n" + (ISA / "em10.igen").read_text()
    lines = text.split("\n")
    i, insns, funcs = 0, [], []
    while i < len(lines):
        ln = lines[i]
        if ln.startswith(":function:"):
            _, _, _, _, rtype, name, args = ln.split(":", 6)
            body, i = grab_body(lines, i + 1)
            funcs.append((rtype, name, args, body))
            continue
        if re.match(r"^[0-9]", ln):
            pat, fmt, _, _, mnem = ln.split(":")
            i += 1
            models = []
            while i < len(lines) and not lines[i].startswith("{"):
                s = lines[i].strip()
                if s.startswith("*"):
                    models.append(s[1:])
                i += 1
            body, i = grab_body(lines, i)
            if not models or MODEL in models:
                insns.append(dict(pat=pat, fmt=fmt, mnem=mnem, body=body, line=ln))
            continue
        i += 1
    return insns, funcs


def grab_body(lines, i):
    while not lines[i].startswith("{"):
        i += 1
    out = []
    depth = 0
    while True:
        ln = lines[i]
        out.append(ln)
        depth += ln.count("{") - ln.count("}")  # bodies have no braces in strings
        i += 1
        if depth == 0 and ln.startswith("}"):
            return "\n".join(out), i


def parse_pattern(pat):
    """-> (nbytes, mask[], value[], fields{name:(byte,shift,width)}, constraints[])"""
    words = pat.split("+")
    mask, val, fields, cons = [], [], {}, []
    for bi, w in enumerate(words):
        m = v = 0
        pos = 8
        for f in w.split(","):
            if "." in f:
                width, rest = f.split(".", 1)
                width = int(width)
            elif re.fullmatch(r"[01]+", f):
                width, rest = len(f), "0b" + f
            else:
                width, rest = pos, f
            pos -= width
            if rest == "0x":  # mn10300.igen writes one nibble as "4.0x"
                rest = "0"
            cmp = re.match(r"([A-Za-z_][A-Za-z0-9_]*)([=!])([A-Za-z_][A-Za-z0-9_]*)$", rest)
            if cmp:
                rest = cmp.group(1)
                cons.append((cmp.group(1), cmp.group(2), cmp.group(3)))
            if re.match(r"^(0x[0-9a-fA-F]+|0b[01]+|[0-9]+)$", rest):
                c = int(rest, 0) if not re.fullmatch(r"0[0-9]+", rest) else int(rest, 10)
                fm = ((1 << width) - 1) << pos
                m |= fm
                v |= (c << pos) & fm
            else:
                assert rest not in fields, (pat, rest)
                fields[rest] = (bi, pos, width)
        assert pos == 0, (pat, w, pos)
        mask.append(m)
        val.append(v)
    return len(words), mask, val, fields, cons


def main(out):
    insns, funcs = read_entries()
    o = []
    o.append("/* generated by gen.py from GDB's sim/mn10300 *.igen — do not edit */")
    for rtype, name, args, body in funcs:
        o.append(f"static {rtype} {name}(int sd_, {args})\n{{\n  uint32_t cia = PC; (void)cia;\n{body}\n}}")
    decoded = []
    for n, ins in enumerate(insns):
        nb, mask, val, fields, cons = parse_pattern(ins["pat"])
        ins.update(n=n, nb=nb, mask=mask, val=val, fields=fields, cons=cons)
        decoded.append(ins)
        lets = []
        for name, (bi, sh, wd) in fields.items():
            lets.append(f"  const uint32_t {name} = (b[{bi}] >> {sh}) & 0x{(1 << wd) - 1:x}; (void){name};")
        body = ins["body"]
        if ins["line"] in BODIES:
            body = BODIES[ins["line"]]
        if ins["line"] in FIXES:
            old, new = FIXES[ins["line"]]
            assert old in body, ins["line"]
            body = body.replace(old, new)
        # setlb fills LIR from the instruction stream, not as a data access,
        # so it is exempt from the alignment check on load_word (emu.h)
        body = body.replace("load_word (State.regs[REG_PC] + 1)", "mem_rd (State.regs[REG_PC] + 1, 4)")
        if ins["mnem"] in OVERRIDES:
            ov = OVERRIDES[ins["mnem"]]
            if "%s" in ov:
                ov = ov % ("IMM4" if "IMM4" in fields else "0")
            body = "{\n  " + ov + "\n}"
        o.append(f"/* {ins['line']} */")
        o.append(f"static uint32_t I_{n}_{ins['mnem']}(const uint8_t *b, uint32_t cia)\n{{\n"
                 + "\n".join(lets)
                 + f"\n  uint32_t nia = cia + {nb};\n{body}\n  return nia;\n}}")
    # decoder: per first byte, candidates ordered by fixed-bit count
    o.append("static int isa_decode(const uint8_t *b, emu_insn_fn *fn)\n{\n  switch (b[0]) {")
    for first in range(256):
        cands = [d for d in decoded if (first & d["mask"][0]) == d["val"][0]]
        if not cands:
            continue
        cands.sort(key=lambda d: -sum(bin(m).count("1") for m in d["mask"]) - len(d["cons"]))
        o.append(f"  case 0x{first:02x}:")
        for d in cands:
            conds = [f"(b[{i}] & 0x{d['mask'][i]:02x}) == 0x{d['val'][i]:02x}"
                     for i in range(1, d["nb"]) if d["mask"][i]]
            for a, op, bname in d["cons"]:
                fa, fb = d["fields"][a], d["fields"][bname]
                ex = lambda f: f"((b[{f[0]}] >> {f[1]}) & 0x{(1 << f[2]) - 1:x})"
                conds.append(f"{ex(fa)} {'==' if op == '=' else '!='} {ex(fb)}")
            c = " && ".join(conds) if conds else "1"
            o.append(f"    if ({c}) {{ *fn = I_{d['n']}_{d['mnem']}; return {d['nb']}; }}")
        o.append("    break;")
    o.append("  }\n  return 0;\n}")
    o.append("static const char *isa_name(emu_insn_fn fn)\n{")
    for d in decoded:
        o.append(f"  if (fn == I_{d['n']}_{d['mnem']}) return \"{d['mnem']}\";")
    o.append("  return \"?\";\n}")
    Path(out).write_text("\n".join(o) + "\n")
    print(f"{len(decoded)} insns, {len(funcs)} helpers -> {out}", file=sys.stderr)


if __name__ == "__main__":
    main(sys.argv[1])
