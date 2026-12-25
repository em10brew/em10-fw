# E-M10 Mark II (firmware 1.4, model 1200)

**There is nothing here to flash, and a modified image should not be flashed
yet.** Nothing here has run on a Mark II. On the
Mark I a bad flash can be undone because the updater that starts with OK held
is in the second boot stage (`firmup.md`), below flash 0x40300000 and outside
the update BIN. Whether the Mark II has the same updater, reached the same
way, is **unknown**: that part of its flash is not in its BIN and nobody has
read it here. The strings of the main firmware's own updater (`DCOLYMP`,
`api_firmup_*`) are in block 00 on both, and prove nothing about the boot
stage: a build that does not start cannot use them. "What an owner would have
to dump first" below comes before any talk of a camera.

One finding points the wrong way. On the Mark I, OK is input 3 of the power
controller, which the boot stage can read before anything else runs. On the
Mark II, OK is a plain GPIO key (pin 0x10), and input 3 is the lens mount
switch. If its boot stage has an updater, it cannot look for OK the way the
Mark I's does.

State, **emulator only**: stock 1.4 boots in em10emu to the shooting screen, the
menu, playback and a finished picture. A test port of the plugin loader does
too, with plugins running. It isn't published, because nobody knows how to
bring a Mark II back from a bad flash.

`tools/donor.sh em10mk2 OLY_E_120_1400_0000_0000.BIN` unpacks the firmware and
makes its database. Then:

    MARK1=disasm/fw.db:unpacked/OLY_E_113_1400.dissected/00.main-code-01.bin:7d991020
    MARK2=donors/em10mk2/fw.db:donors/em10mk2/fw.dissected/00.main-code-01.bin:60021020
    python3 tools/fwmatch.py build MAP.db $MARK1 $MARK2     # 80 s, 40 s when repeated
    python3 tools/fwmatch.py diff MAP.db 7de46534           # both sides of a function

## The match

`tools/fwmatch.py` masks each build's addresses, seeds on identical code,
names and strings, and spreads through calls, pointers, tables and neighbours.
It pairs 69,119 of the Mark I's 87,308 functions (its count is higher than
`fw.db`'s because it splits off functions only pointers reach). 18,233 are
identical but for addresses and unique on both sides.

`em10mk2-map.txt` has every address the loader, the plugins, `patch.py` and
`emu/` use, with how it was found and how sure it is. `read` means the code
was read on both sides; every hook and entry point the test
loader uses was checked that way or has an identical body. "sure" is the matcher's word only.

## What differs

- **Block 00 runs at 0x60021020**, not 0x7D991020, and data starts at 0x615Dxxxx.
- **Loading.** The Mark I's c_start reads block 00 by a table with ends in it.
  The Mark II's reads flash 0x4030F000 to 0x60030000 (0xF8800 bytes) and three
  pieces of data that go to 0x615DC540, 0x61610540 and 0x61618540, so a table
  linked at 0x601D0000 is patched in the image and used somewhere else. Tasks
  then bring in eight sections one by one: `{RAM, flash, RAM}` at 0x60026CD0,
  the end from the constants in sub_6004200D(section).
- **Padding is not loaded** here either. Section 4 ends at
  0x60DA5000 and section 5 starts at 0x60E10000.
- **RAM not loaded yet is watched.** After each section the unit at 0x99700000
  is set to the range from the next section to 0x61104000 (sub_60080B75). Code
  must not touch that range early: ask the firmware's mask of loaded sections
  (0xA1C18044, bit n - 1) and not the section itself.
  What the unit does on a hit was not traced.
- **Hooks can run before the loader is there**, since tasks and the idle loops
  of cpu1 and cpu2 run while sections load. A hook
  outside section 4 has to behave as stock until the section with its code is in.
- **The rec trace call** (0x604EFBB5) takes a number for the function's name,
  from the table at 0x606126C8.
- **Struct offsets**: rec context message 0x40 -> 0x44, shot parameters 0xB0 ->
  0xBC, "no face" 0xD3 -> 0xDF; in the shot parameters Picture Mode 0x46D3 ->
  0x482B, take mode 0x46BC -> 0x4814. The YCbCr (0x302) and raw (0x104-0x10D)
  source descriptors, the image job, the chroma table and the lens request
  have the Mark I's layout.
- **READ** (0x600224FB) is entered with a frame of 32, not 40. SYSDUMP builds
  that call by hand with 40 and the Mark I's address, so it must not run here.
- **On-chip RAM is per core.** All three start with their stack at 0x47000FFC and
  copy helpers to 0x47001000, so 0x47000000 has to be a different memory on each.
- **Pins and keys**: `inputs_mk2` in `emu/models.c`. Full press is pin 0x52, the
  sub-CPU's request and ready lines are 0x46 and 0x53. The battery is on scan
  bit 7 of the A/D converter, not 0. The mode dial's voltages run the other way.
- **Cards**: a FAT32 card's clusters must be at least the size in a table by
  capacity (0x6057AE95, table 0x6063009C): 16 KiB up to 1 GB, 32 KiB up to 32
  GB, 128 KiB and more above. With less the screen says the card cannot be used.
  The Mark I has no such test. A card formatted in the camera should pass.
- **The frame unit of IRQ 87** has the same registers, but the Mark II enables
  the interrupts of outputs a job does not have. Only the start bits say which
  outputs run.
- **Develop parameters**: white balance gains at +0x3DC and color matrix at
  +0x3FC of the job block (0x3D0 and 0x3E0 on the Mark I).
- The settings page's string ids moved by one or so ("Firmware" is 0x86).

## In em10emu

`emu/models.c` has each camera's addresses; the model word in the BIN's header
picks the row, and a Mark I file runs as before.

    ./em10emu -s 6 -N nand.img -m core ../donors/em10mk2/fw.dissected ../donors/OLY_E_120_1400_0000_0000.BIN
    python3 shot.py core screen.png; python3 rtos.py core -f

A card image needs a partition table and 32 KiB clusters:

    truncate -s 4G sd.img; printf 'label: dos\nstart=8192, type=c\n' | sfdisk sd.img
    mkfs.fat -F 32 -s 64 -h 8192 --offset 8192 sd.img 4190208; mmd -i sd.img@@4M ::/PLUGINS

Not modeled for it: a lens, movies, RAW files. `cpu1 pc=60085ee2` reads address 0
three times at start-up; why was not looked into.

## The boot stage: what stock 1.4 shows

c_start and the tasks after it, in em10emu, where nothing ran before them:

- **No hand-off block.** The Mark I's boot stage leaves flash areas and settings
  at 0x60000000. The Mark II never reads or writes 0x60000000-0x60021020. It
  reads the parameters (0x40060000, 0x60000 bytes) itself, compares the headers
  of the two bank pairs (0x400C0000 / 0x400E0000, 0x40100000 / 0x40120000) and
  picks one of each.
- **What must be in RAM at the jump to 0x60021020**: flash 0x40300020 to 0x4030F000,
  which c_start does not read itself, a stack, and working DRAM and NAND.
- Other flash it reads outside its BIN: 0x4005FC00, 0x40140000, 0x40220000,
  0x40280000 (settings, 0xBA00 bytes), 0x402E0000 (0x4000 bytes to 0x612AEF80),
  0x44660000, 0x46260000, 0x47560000.
- c_start keeps the register 0x98E00060 as the boot stage left it.

A dump must confirm: that there is a second stage at all and that it holds an
updater; how it is reached, as OK is not on the power controller; the file name
and model number it takes; what it erases, and whether that stays above
0x40300000; and how much of block 00 it loads and from where.

## What an owner would have to dump first

Reading, with the camera's stock firmware left alone:

1. Flash 0x40000000-0x40300000: the boot stages, parameter and settings banks.
   Without the second stage there is no telling whether OK held at power-on
   reaches an updater, what file name and model it takes, and what it erases.
   It also holds serial numbers and calibration: a private backup, not a file
   to post.
2. The 64 KiB the CPU reads at 0x40000000, the mask ROM.
3. Flash from 0x44560000 (after block 02) to its end: factory pictures and sounds.
4. The hand-off block at 0x60000000 and the flash READ log, for em10emu.

SYSDUMP does this on a Mark I, from a patched firmware. A Mark II may have a way
that flashes nothing: stock 1.4 has the same `PARAMDT` importer and Wi-Fi shell
start as the Mark I (the no-flash route in em10-exploit), and in em10emu it reads
the file and starts them.

| | Mark I | Mark II |
|---|---|---|
| CSV importer | 0x7DE87A33 | 0x6054C1D9 |
| test of 0xF971 at start-up | 0x7DA88235 | 0x60075E70 |
| shell start | 0x7E712E61 | 0x60E444AA |

Whether it works on a camera is not known. The shell's flash command also
writes and erases, so don't try to read flash with it from a guess. If you have a
Mark II and want to help, ask first in an issue.
