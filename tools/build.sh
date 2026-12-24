#!/bin/sh
# build.sh NAME [PATCH…] — patch.py, the adabit image tools, pack to
# patched/OLY_E_113_1400_NAME.BIN, then re-unpack it and compare every block.
# Run from a checkout or a copy of one (all paths are relative to the root).
set -eu
cd "$(dirname "$0")/.."
name=$1; shift
export WINEPREFIX="$PWD/.wine" WINEDEBUG=-all
python3 tools/patch.py "$@"
for t in theme font icons labels tiles chrome; do python3 tools/$t.py | tail -1; done
cd patched
cp ../build/oly_fw_manip.exe ../build/oly_models_*.xml .
wine oly_fw_manip.exe --pack --in OLY_E_113_1400.xml --out "OLY_E_113_1400_$name.BIN" | tail -1
rm -rf check && mkdir check && cp "OLY_E_113_1400_$name.BIN" oly_fw_manip.exe oly_models_*.xml check/
(cd check && wine oly_fw_manip.exe --unpack --in "OLY_E_113_1400_$name.BIN" --out chk.xml | tail -1)
for b in 00.main-code-01 01.main-lang 02.main-b106; do
	cmp "check/chk.dissected/$b.bin" "OLY_E_113_1400.dissected/$b.bin"
done
rm -rf check oly_fw_manip.exe oly_models_*.xml
sha256sum "OLY_E_113_1400_$name.BIN"
