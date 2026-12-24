# The card updater (`[firmup]`) in the second boot stage

Everything here is read out of `patched/card-test26/results/SD_BOOT.BIN`, the
flash dump of 0x40000000-0x40300000 taken from the camera in test 26 — the
second boot stage is not in the update BIN, so this is the only copy. Working
disassembly: the stage is flash 0x40020000, 0x31800 bytes, loaded at
**0x7D9A0000**:

```
dd if=patched/card-test26/results/SD_BOOT.BIN of=stage2.bin bs=1 \
   skip=$((0x20000)) count=$((0x31800))
mn10300-elf-objdump -D -b binary -m mn10300 --adjust-vma=0x7D9A0000 stage2.bin >stage2.s
FW_BASE=0x7D9A0000 FW_IMG=stage2.bin FW_RAW=stage2.s FW_DB=boot2.db tools/mkdb.py
FW_BASE=0x7D9A0000 FW_DB=boot2.db tools/funcs.py      # 1196 functions
```

The base is certain three ways over: `mov imm32` string operands resolve at it
(1151 instruction-aligned internal pointers vs 704 for the next candidate),
stage 1 writes 0x7D9A0020/0048/0050/0058/0060/0068/0070 into the interrupt
vector registers, and stage 1's loader call reads flash 0x40020000 to
**0xBD9A0000**, the uncached alias of 0x7D9A0000.

## The first stage, in two pieces

Flash 0x40000000, 0x7400 bytes, is one image with two load addresses:

- **0x0000-0x1000 → on-chip RAM 0x47001000.** The mask ROM copies this much
  and jumps to 0x47001000, whose first instruction jumps to +0x10. It programs
  the clocks, the interrupt vector registers (with 0x7D9A0020/0048…0070, the
  second stage's handlers) and the group levels, brings up DRAM (0x47001CDB,
  the controller at 0x99E00000), then DMAs the rest of the image out of NAND
  with its own raw page loader at 0x47001400 — pages 2 up, 2048 bytes each,
  through the Denali indexed window — and finally calls `boot_select`.
- **0x1000-0x7400 → DRAM 0x7D971400.** The shared library: the logical flash
  read, printf and the UART, timers, the LED, and `boot_select` itself. Both
  the bootstrap and the second stage call into it, which is why the second
  stage has ~44 call targets in 0x7D971xxx-0x7D976xxx. Disassemble it at
  0x7D971400, not as a continuation of the on-chip part.

`0x7D971C18` is the flash read everything before block 00 uses
(a0 rom, a1 dst, d1 size). It strips the window bits (`& 0x0FFFFFFF`), divides
by 512, and splits two volumes: below 0x300000 is **volume 0** (the boot
region, 0x1800 sectors), at or above it **volume 1** with 0x1800 subtracted,
so volume 1 sector 0 is flash 0x40300000, block 00. Below that sits a sector
translation layer over NAND with its own tables and bad-block map, which is
not worked out.

## How the updater is reached

`boot_select`, 0x7D9760C7, called from the bootstrap at 0x470011D4:

```
call 0x7D9761CC      ; (0x98E00064) & 0x80000000   -> key group 0 input 3 = OK
bne  normal_boot     ; bit 31 set = OK not held
call 0x7D975C66      ; bit 9 of (0x98E00000), and clears it
beq  normal_boot     ; set -> skip the updater
                     ; else 0x7D971C18: flash 0x40020000, 0x40000 bytes, to
                     ; 0xBD9A0000, then into the second stage at 0x7D976132
normal_boot:         ; 0x7D971C18: flash 0x40300000, 0xF000 bytes, to
                     ; 0xBD991000, then 0x7D976460: mov 0x7D991020,a0; jmp (a0)
```

The second stage is never entered at its own 0x7D9A0008; the library calls its
init functions (0x7D9CAAC9, 0x7D9CACED, 0x7D9BCBF3, 0x7D9B72DE, 0x7D9BB17A …)
one after another from 0x7D976132.

So **OK held at power-on, and nothing else**. Bit 9 of 0x98E00000 is a latch
the loader reads and clears; no instruction in either boot stage or block 00
sets it with 0x98E00000 as an immediate (block 00 touches that register only in
its power-off at 0x7D9DB589), so it is most likely a hardware reset/wake cause.
Since a set bit 9 only *suppresses* the updater, there is no magic file, no key
combination and no parameter that reaches it, and no way for the running
firmware to ask for it.

The second stage runs its own tiny RTOS, 9 tasks (table at 0x7D9CFF48,
0x1C-byte entries `{entry, prio, stack, 0, id, 0, 0}`):

| entry | prio | stack | id | what |
|---|---|---|---|---|
| 0x7D9BC5E6 | 1 | 0x800 | 2 | timer/tick |
| 0x7D9BD885 | 0xC | 0x1000 | 3 | SD host |
| 0x7D9B4849 | 0xB | 0x800 | 4 | flashmem server |
| 0x7D9AAF42 | 0xB | 0xC00 | 5 | `F_E_FILEFGND` (FAT) |
| 0x7D9AB2AB | 0xB | 0x800 | 6 | — |
| 0x7D9B27CC | 8 | 0x800 | 7 | `file_mount`: scans the card |
| 0x7D9B2BA1 | 0xB | 0x800 | 8 | `[fupsrv]`: handles one request |
| 0x7D9CA70A | 4 | 0x400 | 9 | flag/LED |
| 0x7D9BB5CE | 0xB | 0x400 | 0 | `WDT_POST` |

## What it looks for on the card

`file_mount` (0x7D9B27CC) mounts the card and walks a 9-entry descriptor table
at **0x7D9C38D8** (0x1C bytes each: `{buf_offset, max_size, 0, 0, name_slot_ptr,
n_names, u16 type}`). Each entry points into a pointer array at 0x60000180 whose
entries are 11-byte FAT short names with `?` wildcards, stored at
0x7D9C3824-0x7D9C38D8, and the directory name is `"DCOLYMP    "` (0x7D9C3AED).
So the path is `/DCOLYMP/<pattern>`, matched on the raw 8.3 name:

| pattern | type | name | max size |
|---|---|---|---|
| `S113????.BIN` | 2 | TYPE_FIRMUP_SYS | 0x60000 |
| `E113????.BIN` + `G113`, `H113`, `W113` | 1 | TYPE_FIRMUP_SYS_IGAI | 0x5000000 |
| `A113????.BIN` | 0 | TYPE_LANG | 0x100000 |
| `M113????.BIN` | 5 | (falls to TYPE_DEFAULT) | 0x20000 |
| `V113????.BIN` | 0xA | TYPE_SOUND | 0x620000 |
| `T113????.BIN` | 0xF | TYPE_PIC | 0xE00000 |
| `DATE????.BIN` | 0xB | TYPE_FIRMUP_DATE | 0x4000000 |
| `I113????.BIN` | 0x12 | TYPE_PSES | 0x4000000 |
| `N113????.BIN` | 7 | (falls to TYPE_DEFAULT) | 0x2C40 |

`PICTURE1JPG` / `PICTURE2JPG` are in the name array (slots 14 and 15) but no
descriptor entry uses them in this build, so the second stage will not pick
them up; that path is block 00's updater, not this one.

`E113????.BIN` is the ordinary firmware (`IGAI` = 以外, "other than [system]"),
and the one ada flashes. Type codes index a 19-entry jump table at
**0x7D9C4440**; 5, 6, 7, 0xC, 0xD and 0x11 land on TYPE_DEFAULT (a no-op that
logs and moves on).

Not found, or no card, or no DCOLYMP: the server prints `exit`,
`Mu,Munen ze yo...`, `Card aru?`, `dcolymp aru?`, `BinaryFile aru?`, `JR?`
and then **boots block 00 normally** (0x7D9CA423 reads flash 0x40300000 to
0xBD991000 and jumps). Entering the updater by accident costs nothing.

## The container format

Verified both ways against the stock `OLY_E_113_1400_0000_0000.BIN`:
every check below passes on all three of its blocks, the payloads it yields are
byte-identical to oly_fw_manip's `unpacked/OLY_E_113_1400.dissected/*`, and
`tools/cardfw.py pack` rebuilds the 70 MB file byte-for-byte.

A file is a plain concatenation of up to **32** blocks, walked by
0x7D9BB948 as `next = cur + 0x40 + len`; the walk must land exactly on the end
of the file (else 0x3321, `TYPE_FIRMUP_SEARCH_ERROR` 0x3322). Each block is a
0x20-byte header, `len` bytes of payload and a 0x20-byte tail:

| off | field |
|---|---|
| +0x00 | `'O'` — or `"OLY"` when +0x16 is 1 (0x7D9BB998, "OLY or O jya Nai") |
| +0x01 | device letter, must be `'E'` 0x45 for the body |
| +0x02 | u16 **big-endian** model, must be **0x1130** |
| +0x04 | u32 0 |
| +0x08 | u32 LE destination flash address |
| +0x0C | u32 LE payload length `len`, a multiple of 16 |
| +0x10 | u16 version (0x1400 = 1.4), u16 0 |
| +0x14 | u8 section kind, u8 1, u8 magic variant, u8 0 |
| +0x18 | u32 0 |
| +0x20 | payload, `len` bytes, scrambled when +0x15 is 1 |
| +0x20+len | tail: header +0x00..+0x1C verbatim, then the u32 checksum |

Section kinds (0x7D9B2FA5's `... Gets` log lines, and the `+0x15` byte
oly_fw_manip prints as the high half of `flags`): 0 USR, 1 OSD, 2 PIC, 3 WAV,
4 FRAME, 5 ADJSLF, 6 RESCOM, 7 NOREXE, 8 C3D, 9 GUIDE, 0xA BEAUTY, 0xB GPS,
0xC PSES, 0xD LANG, 0xE LENS, 0xF FLASH. A stock body BIN is USR (block 00),
OSD (block 01) and RESCOM (block 02). Two blocks of the same kind is
`TOO MANY <kind> FIRM FOUND`.

**Scramble** (0x7D9B26EC, over the payload only). Per 16-byte group, each
4-byte quad is permuted — `out[i] = in[P[q][i]]` with
P = `(1,3,0,2) (2,0,3,1) (3,2,1,0) (1,2,0,3)` — and then every 32-bit word is
one's-complemented. `check_error_status` (0x7D9B3A51) descrambles in place
before checking anything else, logging `[firmup]DeSecramble`.

**Checksum** (0x7D9BB90A): the plain 32-bit little-endian word sum over the
*whole descrambled block*, header and tail included, must be **0**. The last
word of the tail is the only field free to absorb it. 0x7D9B262A also checks
that the tail's first 5 words equal the header's first 5 (0x3202), so +0x14,
+0x18 and the checksum word are the only bytes the echo does not pin down.
A bad sum reports 0x3210/0x3211/0x3212/0x3213 by device letter (A/E/L/F) and
logs `[firmup]...checksum_error`.

There is **no signature, no version comparison and no downgrade check** —
model 0x1130, the magic, a known kind byte, the tail echo and a zero word sum
are the whole of it.

## Writing

0x7D9B2FA5 runs in two phases: classify every block into a bitmask, then write
the kinds present in a fixed order, logging `TYPE_FIRMUP_WRITE_<kind>`:
LENS, FLASH, LANG, ADJSLF, FRAME, WAV, GPS, C3D, PSES, GUIDE, BEAUTY, PIC,
RESCOM, OSD, **USR**, NOREXE. Block 00 is written second-to-last, so a failure
in any other section leaves the running firmware intact.

Each write is dest = header +0x08, src = the start of the block,
len = **0x40 + len** — the whole block, header and tail included. The address
goes through 0x7D9B78D2 first: bit 30 must be set, and an address in
0x40000000-0x40FFFFFF or 0x60000000-0x7FFFFFFF is rewritten to
`(addr & 0x3FFFFFFF) | 0x80000000`, so block 00's 0x40300000 is written as
0x80300000 while block 01's 0x41500000 passes through unchanged. That is why the payload lands at
**addr + 0x20**: flash 0x40300020 → 0x7D991020 for block 00, flash 0x41500020
for block 01, exactly as `system.md` found from the other end.

`write_flash_bank_error` (0x7D9B44EF) dispatches on a mode: 0 normal
erase+write+verify, 1 and 8 the firmware write, 2/3/4/5/6 bank, mode-bank and
data variants. Before each one it stores a code into the u16 at **0x600001CC**
(0x7D9CA854), and the **flash access guard** (0x7D9CA866) reads it back:

- code class 0x1xx (0x101 firmware write, 0x109 when the destination is
  0x80000000) → **anything may be written**;
- otherwise only 0x40060000-0x40300000 (the parameter and settings banks) and
  0x47360000-0x47980000 (the sounds), plus their 0x8xxxxxxx aliases;
- anything else prints `[FLSH]Flash Access Guard Error!!!` with mode/dst/src/
  len/sender and hangs forever.

The guard is a RAM variable, not a hardware lock, and the updater itself turns
it off. So **nothing stops a crafted card image from writing the boot stages**.
Tried in em10emu: a one-block image with addr 0x40000000 and a 0x20000-byte
payload is accepted, the destination translates to 0x80000000 so the write runs
in mode 0x109, the guard passes it, `TYPE_FIRMUP_WRITE_USR` erases and writes
over the first stage, and the updater reports `Seikou`. On a camera that is the
brick, with only the 2 KiB mask ROM below it. `tools/cardfw.py`
refuses to verify or pack such an image.

The window bits don't matter to the write. The erase (0x7D971B8C) and the program
(0x7D9B40D3) both strip the address to its low 28 bits, like the read, so
0x00000000, 0x50000000 and 0x80000000 are the first stage as well. A check on
`addr < 0x40300000` alone misses those. `'L'` and `'F'` blocks never get there:
the writer routes them by device letter to a message queue (0x7D9B3B11,
0x7D9B3AFD), whatever their kind byte or address says.

`S113????.BIN` is the supported way to replace the boot region: a raw
0x60000-byte image, no block header, with `"BO"` at offset 0x5FFF8 (the
`BOOT` string at 0x7D9C43E3) and a zero 32-bit word sum over the whole
0x60000. 0x7D9CA563 verifies it, writes it to flash 0x80000000 and reads it
back to 0xBD43F800 to compare. The path first reformats a flash volume
(`bml_format_status`, `FIRMUP_SYS_REFORMAT_ERROR`), so it is the dangerous one.

## What the camera shows

The LED blink period is the progress code (0x7D9CA61F): 1 → 0xFF, 2 → 0xFA,
3 → 0x64, 4 → 0x32 (the fast blink while writing), 5 → off.

- success: `Seikou` ×2, `Saikou`, `[firmup]SUCCESS_REBOOT`, `Owariyade`,
  LED off, then **power off** (0x7D9CA9F0: bit 1 of 0x98E00000, 0xFF to
  0x98E00048, magic 0x19721030 to 0x98E00044, key 0x20041001 to 0x98E000A4).
  It does not reboot into the new firmware; the camera switches itself off.
- failure: `Shippai` ×3, `[firmup]ERROR_REBOOT`, a sub-CPU beep
  (0x7D9B3B38 mode 2 = 5/10), LED off, same power off.

All of that goes to the UART console, which needs the board opened; from the
outside only the LED and the beep are visible.

## Tool

`tools/cardfw.py` is this format, implemented straight from the above:

```
tools/cardfw.py verify FILE        # every check the camera runs
tools/cardfw.py unpack FILE DIR    # blocks.txt + descrambled payloads
tools/cardfw.py pack DIR OUT       # rebuild, re-checksum, re-scramble
```

`verify` and `pack` refuse a file with any block whose write range, header and
tail included, touches flash below 0x40300000 through any address window or by
wrapping around. They name the block and its addresses, write nothing and exit 1.
`--allow-boot-write` does it anyway with a warning, for packing boot images on
purpose. `unpack` only warns. `'L'` and `'F'` blocks are exempt. `pack` always
writes a body header (`'E'`, model 0x1130), so it can't rebuild a lens file, and it
checks the address as a body one.

It round-trips the stock BIN byte-for-byte and verifies the adabit builds, and
the camera's own code agrees with it: on the corrupt file below the firmware
printed `sum FFC30000` where `verify` says `word sum 0xffc30000, not 0`.
Because the updater writes only the kinds that are present, a card image may
hold a **single** block: packing just `00.usr.bin` gives a valid 19 MB
`E1131400.BIN` instead of 70 MB, which should write block 00 alone. Accepted by
every check in `verify`; **not yet tried on the camera**.

## Running it in em10emu

`EMU_BOOT=1` starts the emulator in the boot loader instead of at block 00's
entry: `hle_boot_load` does what the mask ROM does (the first 0x1000 bytes of
the flash image into on-chip RAM at 0x47001000) and programs the first 128
NAND data pages from the same image, so the bootstrap's own DMA loader finds
the library where the camera's does. It needs `EMU_DUMP` for the flash image,
since the boot stages are not in the BIN. Two stand-ins make it run
(`boothooks` in `emu/hle.c`, only consulted under EMU_BOOT because on-chip RAM
holds block 00's memcpy/memset helpers in a normal run):

- **0x47001CDB**, the DRAM bring-up: PHY training against a controller that is
  not modelled, and DRAM here is a host buffer.
- **0x7D971C18**, the logical flash read: served from the flash image, exactly
  as block 00's `READ` already is, because the sector translation layer is not
  modelled.
- **0x7D971B77** and **0x7D9B40BE**, erase and program, served into the same
  flash image. Those are the instructions *after* each routine's call to the
  access guard (0x7D9CA866), so the guard still runs and a destination it
  refuses still hangs the run the way it would on the camera; only the sector
  layer below is skipped. With them the firmware's own read-back check passes
  and the `erase_error_status : 0000FFD7` an earlier version logged is gone.

`EMU_FLASH_OUT=file` writes flash 0x40300000-0x44600000 at exit, which is how
to see what an update actually wrote.

Everything else is the camera's own code. New hardware models this needed:
the DRAM controller at 0x99E00000 (plain registers; +0x10 reads ready, and
drops its bit 0 for one read after a command goes to +0x04) and the NAND
block's own reset at 0x98D00158, which the first stage releases and then waits
for `INTR_RST_COMP` without touching `DEVICE_RESET`.

A card is an `EMU_SDIMG` raw FAT image, and **`EMU_PWRHELD=0x12`** is the OK
button held down with a card in (bit 3 clear = OK pressed, bit 2 clear =
card present, bits 1 and 4 = shutter up and no USB power):

```sh
truncate -s 64M card.img && mkfs.vfat -F 16 card.img
mmd -i card.img ::DCOLYMP
mcopy -i card.img E1131400.BIN ::DCOLYMP/E1131400.BIN
cd emu && EMU_BOOT=1 EMU_PWRHELD=0x12 EMU_SDIMG=../card.img \
  EMU_DUMP=../patched/card-test26/results \
  ./em10emu -s 3 -N /tmp/nand.img ../unpacked/OLY_E_113_1400.dissected \
  ../orig/OLY_E_113_1400_0000_0000.BIN
```

All three outcomes run, on the console the camera would print over UART:

- the single-block 19 MB `E1131400.BIN` that `cardfw.py pack` builds:
  `ld_img_st 00000E0C` five times (S113, A113, M113, V113, T113 absent) then
  `00000000`, `Binary file Hakken !!!!!`, `read file_size = 01200000`,
  `[fupsrv]Get request.`, `TYPE_FIRMUP_SYS_IGAI`, `DeSecramble`, `USR Gets`,
  `TYPE_FIRMUP_WRITE_USR`, `USR_FIRMUP_END`, `TYPE_FIRMUP_WRITE_OK`,
  `Time 000975D8` (0.62 s), `Seikou`, `Seikou`, `Saikou`, `Owariyade`. **The
  firmware accepting a card image built from scratch is the real check on the
  container format.** The write lands in the flash image
  (`boot ERASE rom 80300000 size 1200000`, then `boot WRITE … <- a0ca2800`,
  the card buffer) and the firmware's own read-back check passes.
- **the round trip**: `cardfw.py unpack` on `OLY_E_113_1400_adabit50.BIN`,
  `pack` of its USR block alone, that card through the updater, and
  `EMU_FLASH_OUT` afterwards holds adabit50's block 00 byte for byte at flash
  0x40300020, with the 0x20-byte header at 0x40300000 and the tail echo after
  it — the write side of the layout, confirmed.
- the stock 70 MB `OLY_E_113_1400_0000_0000.BIN` as `E1131400.BIN`: all three
  blocks found and descrambled (`USR Gets`, `OSD Gets`, `RESCOM Gets`) and then
  written in the documented order — `TYPE_FIRMUP_WRITE_RESCOM`, `_OSD`, `_USR`
  — `Time 001928B2` (1.65 s), `Seikou`. 18 s of host time.
- one byte of the payload flipped: `sum FFC30000`,
  `check_error_status : 00003211`, `checksum_error`, `usr_checksum_error`,
  `FIRMUP_CARD_USR_ERROR`, `Shippai` ×3, `Owariyade`.
- an empty card: nine `ld_img_st 00000E0C`, `exit`, `Mu,Munen ze yo...`,
  `Card aru?`, `dcolymp aru?`, `BinaryFile aru?`, `JR?`, and then the normal
  boot — block 00 is read and the firmware comes up (`CPU0!`, `CPU2!`).

### Lens firmware through the card updater

`OL102112.BIN` (M.Zuiko ED 14-42mm EZ v1.2, from OM System's Panasonic-body
lens pages) is **the same container**: magic `OL`, device letter `'L'`, model
**0x2110**, flash address 0xFFFC0000, `+0x15 = 0` so no scramble, tail echo
and a zero word sum. The model differs from the body's 0x1130 and that is
fine, because the `'L'` and `'F'` branches are the two the writer does not
model-check.

Tried both ways in em10emu:

- **left as `OL102112.BIN`** — never found. None of the twelve patterns match,
  so the run ends `Mu,Munen ze yo...` and boots block 00. The file name is a
  real gate.
- **renamed to `E1139999.BIN`** — found (`read file_size = 0003C040`), logged
  as `TYPE_FIRMUP_SYS_IGAI` from the descriptor, and then
  **`[firmup]...LENS Gets`** and **`TYPE_FIRMUP_WRITE_LENS`**. That line comes
  after the magic, letter, kind, tail-echo and checksum checks in
  `sub_7d9b2fa5`, so the camera's own code validated a 0x2110 lens file inside
  a body-named card file. The file name picks the file up; the header picks
  the device.

The write then fails. `TYPE_FIRMUP_WRITE_LENS` hands off through
`sub_7d9b3b11` to a message queue the second stage does not have:

```
[RTOS]ServiceCallErr = -17  / Message = OlyQeWr
[OlQe]Err..QueueWrite ID : 00000004
[RTOS]ServiceCallErr = -18  / Message = OlyQeRd
[firmup]...FIRMUP_CARD_USR_ERROR 00000F00     -> Shippai
```

That reads as a real limit rather than an emulator one: the second stage
carries the lens *strings* (`TYPE_LENS`, `LENS Gets`, `TOO MANY LENS FIRM
FOUND`) because `sub_7d9b2fa5` is shared code, but none of the lens protocol,
no lens task and no `LENS_FIRM_UP` — those are block 00's. So the recovery
loader recognises and routes a lens block and then has nothing to send it
with. Not conclusive, since em10emu has no lens on the mount and the queue
could in principle be created only when one is present.

`tools/cardfw.py` knows the device letters now (`DEVICE`), and skips the model
check for `'L'` and `'F'` as the firmware does, so it reads lens and flash-unit
files as well as body ones.

With OK up (no `EMU_PWRHELD`) the same run is an ordinary boot through the
real loader, which is also the way to exercise `boot_select` itself.
