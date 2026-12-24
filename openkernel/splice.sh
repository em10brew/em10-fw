#!/bin/bash
# Build the spliced firmware and boot it in em10emu: this kernel under the
# camera's own software, with a trap stub at every service call it does not
# answer yet, so the boot says which ones it wants.
#
# The stand-ins stay on (no EMU_NO_HLE, unlike run.sh): the firmware's flash
# READ/WRITE/ERASE and the rest of the camera's own code are all still there —
# only its kernel is this one.
set -eu
cd "$(dirname "$0")"
SECONDS_=${1:-2}
make -s splice
python3 ../tools/splice.py
# Misaligned accesses are logged, not fatal: when a trapped call answers E_OK
# without doing anything, the camera's code goes on to use what it did not
# write, and that is information rather than a reason to stop.  Set
# EMU_MISALIGN=stop to stop at the first one.
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
# a scratch NAND, from the state the stock boot leaves if there is one
[ -f ../emu-state/nand.img ] && cp ../emu-state/nand.img "$d/nand.img"
../emu/em10emu -s "$SECONDS_" -N "$d/nand.img" \
	../patched/splice.dissected ../orig/OLY_E_113_1400_0000_0000.BIN
