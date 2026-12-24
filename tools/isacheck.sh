#!/bin/bash
# isacheck.sh FILE.elf — fail if FILE holds an instruction the camera's
# MN103S core lacks: anything that disassembles differently as plain MN10300
# than as AM33-2 (extended registers, post-increment, LIW pairs, FPU).
# em10emu models AM33-2 and would run those without complaint.
set -eu
od="$(dirname "$0")/../xbin/bin/mn10300-elf-objdump"
d=$(diff <("$od" -d -m mn10300 "$1" | tail -n +4) <("$od" -d -m am33-2 "$1" | tail -n +4) || true)
[ -z "$d" ] && exit 0
echo "$1: AM33-only instructions:" >&2
echo "$d" | grep '^>' | head -20 >&2
exit 1
