#!/usr/bin/env python3
"""sysdump.py DIR [-x OUT] — list what plugins/sysdump wrote to C:\\PLUGINS\\
(SD_RAM.BIN, SD_REGS.BIN, SD_ROM.BIN, SD_Fnn.BIN: records of 'SDMP', address,
length, status, data), and with -x write each run of adjacent records to
OUT/<address>.bin. SD_BOOT.BIN is not in records: it is flash
0x40000000-0x40300000 as it stands."""
import struct, sys
from pathlib import Path

STATUS = {0: 'read', 1: 'skipped'}


def records(path):
    d = path.read_bytes()
    o = 0
    while o + 16 <= len(d):
        magic, addr, n, status = struct.unpack_from('<4sIII', d, o)
        if magic != b'SDMP':
            sys.exit(f'{path}: no record at {o:#x}')
        o += 16
        data = d[o:o + n] if status == 0 else b''
        o += len(data)
        yield addr, n, status, data


def main():
    src = Path(sys.argv[1])
    out = Path(sys.argv[3]) if sys.argv[2:3] == ['-x'] else None
    for f in sorted(src.glob('SD_*.BIN')):
        if f.name == 'SD_BOOT.BIN':
            continue
        runs = []                        # [address, bytes, status]
        for addr, n, status, data in records(f):
            if runs and status == 0 and runs[-1][2] == 0 and runs[-1][0] + len(runs[-1][1]) == addr:
                runs[-1][1] += data
            else:
                runs.append([addr, bytearray(data), status])
        for addr, data, status in runs:
            what = STATUS.get(status, f'error {status:#x}')
            print(f'{f.name}  {addr:08x}  {len(data):8x}  {what}')
            if out and status == 0:
                out.mkdir(parents=True, exist_ok=True)
                (out / f'{addr:08x}.bin').write_bytes(data)


main()
