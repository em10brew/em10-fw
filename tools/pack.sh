#!/bin/sh
# pack.sh SRC NAME: pack SRC.xml + SRC.dissected (as oly_fw_manip unpacked or
# swaploader.py left them) into patched/OLY_E_113_1400_NAME.BIN, then unpack
# that again and compare every block.
set -eu
src=$(cd "$(dirname "$1")" && pwd)/$(basename "$1") name=$2
cd "$(dirname "$0")/.."
export WINEPREFIX="$PWD/.wine" WINEDEBUG=-all
t=$(mktemp -d "$PWD/patched/pack.XXXXXX")
cp build/oly_fw_manip.exe build/oly_models_*.xml "$t"
cp "$src.xml" "$t/"
cp -r "$src.dissected" "$t/"
out=OLY_E_113_1400_$name.BIN
cd "$t"
wine oly_fw_manip.exe --pack --in "$(basename "$src").xml" --out "$out" | tail -1
wine oly_fw_manip.exe --unpack --in "$out" --out chk.xml | tail -1
echo
for b in "$src.dissected"/*.bin; do cmp "$b" "chk.dissected/$(basename "$b")"; done
mv "$out" ..
echo "work files left in $t"
cd ..
sha256sum "$out"
