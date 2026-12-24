#!/bin/bash
# Boot the open kernel in em10emu.  The emulator wants a dissected firmware
# directory, so build one whose block 00 is this kernel; blocks 01 and 02 are
# the camera's (nothing reads them here) and the BIN is only read for its
# block headers.  EMU_FULLLOAD loads the whole image the way the SoC's loader
# would, and EMU_NO_HLE turns off the stand-ins for firmware routines, whose
# addresses this kernel's own code occupies.
set -eu
cd "$(dirname "$0")"
SECONDS_=${1:-2}
make -s
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cp build/kernel.bin "$d/00.main-code-01.bin"
ln -s "$PWD/../unpacked/OLY_E_113_1400.dissected/01.main-lang.bin" "$d/"
ln -s "$PWD/../unpacked/OLY_E_113_1400.dissected/02.main-b106.bin" "$d/"
EMU_FULLLOAD=1 EMU_NO_HLE=1 EMU_MISALIGN=stop \
	../emu/em10emu -s "$SECONDS_" -N "$d/nand.img" \
	"$d" ../orig/OLY_E_113_1400_0000_0000.BIN
