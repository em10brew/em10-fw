#!/bin/sh
# Rebuild everything that isn't in git: firmware, unpacker run, MN10300 binutils,
# the annotated listing. Needs wine, gcc, curl, xz, python3 (+numpy for base finding).
set -eu
cd "$(dirname "$0")"
M=http://xdel.ru/downloads/olympus-firmware
FW=OLY_E_113_1400_0000_0000.BIN
export WINEPREFIX="$PWD/.wine" WINEDEBUG=-all

mkdir -p orig build unpacked disasm xbin
[ -f orig/$FW ] || { curl -sS -o orig/$FW.lzma $M/original/em10/$FW.lzma; xz -dk --format=lzma orig/$FW.lzma; }
echo "84d81b2dbd80ea2e94ec70e35acbba0e3193ccee8b51db14976fd0d9c4e3590c  orig/$FW" | sha256sum -c

# the tool looks for its model tables in the cwd
cp tools/oly_fw_tools/oly_fw_tools/bin/oly_fw_manip.exe tools/oly_fw_tools/oly_fw_tools/bin/*.xml build/
(cd unpacked && cp ../build/oly_fw_manip.exe ../build/oly_models_*.xml . && cp ../orig/$FW . &&
 wine oly_fw_manip.exe --unpack --in $FW --out OLY_E_113_1400.xml && rm -f $FW oly_fw_manip.exe oly_models_*.xml)

if [ ! -x xbin/bin/mn10300-elf-objdump ]; then
  mkdir -p xbin/src && cd xbin/src
  curl -sSL https://ftp.gnu.org/gnu/binutils/binutils-2.45.tar.xz | tar xJ
  mkdir build && cd build
  ../binutils-2.45/configure --target=mn10300-elf --prefix="$OLDPWD/.." --disable-nls --disable-werror \
    --disable-gdb --disable-sim --disable-gprofng >/dev/null
  make -j"$(nproc)" >/dev/null && make install >/dev/null
  cd ../../.. && rm -rf xbin/src
fi

C=unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin
xbin/bin/mn10300-elf-objdump -D -b binary -m am33-2 --adjust-vma=0x7D991020 $C > disasm/main-code.raw.s
python3 tools/annotate.py $C disasm/main-code.raw.s disasm/main-code.s
