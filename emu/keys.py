#!/usr/bin/env python3
"""Boot the firmware in em10emu, press keys, save a screenshot.

python3 keys.py "m d d d d r" out.png [DISSECTED BIN]

Keys are the debug shell's `app key` names (o OK, u d l r, m MENU, i INFO,
q, e, …), pressed a second apart once the shooting screen is up. The default
firmware is the stock one; pass patched/OLY_E_113_1400.dissected and a
patched BIN to look at a build. EMU_DUMP=dir in the environment boots it as
the camera that dump came from (emu/README.md)."""
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
STATE = HERE.parent / "emu-state"
T0, STEP, SETTLE = 10.5, 1.0, 1.5


def main():
    keys, out = sys.argv[1].split(), sys.argv[2]
    dis = sys.argv[3] if len(sys.argv) > 3 else str(HERE.parent / "unpacked/OLY_E_113_1400.dissected")
    fw = sys.argv[4] if len(sys.argv) > 4 else str(HERE.parent / "orig/OLY_E_113_1400_0000_0000.BIN")
    script = STATE / "keys.txt"
    script.write_text("10 :\n" + "".join(f"{T0 + i * STEP:.1f} app key {k}\n" for i, k in enumerate(keys)))
    end = T0 + len(keys) * STEP + SETTLE
    core = STATE / "core.keys"
    log = subprocess.run([str(HERE / "em10emu"), "-s", f"{end:.1f}", "-i", str(script), "-m", str(core),
                          "-N", str(STATE / "nand.img"), dis, fw],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace").stdout
    (STATE / "keys.log").write_text(log)
    for line in log.splitlines():
        if "abort" in line or "] cam 0A" in line or "damage" in line:
            print(line)
    subprocess.run([sys.executable, str(HERE / "shot.py"), str(core), out], check=True)


main()
