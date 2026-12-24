#!/bin/sh
# donor.sh NAME BINFILE — unpack an OM-D firmware, find block-00 base, disassemble, build db
set -eu
cd "$(dirname "$0")/.."
N=$1; BIN=$2; D=donors/$N
export WINEPREFIX="$PWD/.wine" WINEDEBUG=-all
mkdir -p $D && cp build/oly_fw_manip.exe build/oly_models_*.xml $D/ && cp "$BIN" $D/fw.BIN
(cd $D && wine oly_fw_manip.exe --unpack --in fw.BIN --out fw.xml | tail -2 && rm -f fw.BIN oly_fw_manip.exe oly_models_*.xml)
C=$D/fw.dissected/00.main-code-01.bin
BASE=$(python3 tools/findbase.py $C | tee $D/base.txt | cut -d' ' -f1)
echo "base $BASE ($(cat $D/base.txt))"
xbin/bin/mn10300-elf-objdump -D -b binary -m am33-2 --adjust-vma=$BASE $C > $D/raw.s 2>/dev/null
FW_BASE=$BASE FW_IMG=$C FW_DB=$D/fw.db FW_RAW=$D/raw.s python3 tools/mkdb.py
FW_BASE=$BASE FW_DB=$D/fw.db python3 tools/funcs.py
