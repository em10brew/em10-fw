# E-M10 Mark III (1.2) and Mark IV (1.1): groundwork

Read from the two update images only. Nobody has a flash dump of either body,
nothing here has run, in em10emu or on a camera. Each section keeps what was
**checked** in the code apart from what is **inferred**.

Short version:

- Same family: three MN103S cores running the same Matsushita-style kernel
  configuration, the same update container, no signature. The SoC is a newer
  one that the firmware calls **DC13**, with an added ARM Cortex-A9.
- The III and the IV have nearly the same hardware map, so a port to one is
  most of a port to the other. The Mark I is a generation away.
- The odd extra block is not a boot stage. It is the program of a separate chip
  Olympus calls **Luke**, sent over a serial link. Its address 0x40002800 is
  inside that chip, not in the camera's flash.
- The boot stages are in neither update image, so how these bodies recover from
  a bad flash is **not known**. That has to be settled before anyone flashes a
  modified image.

## Files and databases

| | III | IV |
|---|---|---|
| model, version | 0x1300, 1.2 | 0x1400, 1.1 |
| update file sha256 | `a2283338…3f94e1` | `73b42ea5…d212cd` |
| block 00 base | 0x60400020 (2208 of 3000 strings) | 0x60020020 (2158 of 3000) |
| functions / with a guessed name | 80,005 / 4,812 | 82,758 / 4,956 |

`donors/em10mk3` and `donors/em10mk4` hold the blocks, `raw.s` and `fw.db`,
made with the commands of `tools/donor.sh` from blocks that were already
unpacked. The bases are right: the entry code at base+0 is the Mark I's,
instruction for instruction, and it loads the vectors from its own section.

`FW_DB=donors/em10mk3/fw.db tools/show.py ADDR` disassembles a function.

## Matching functions

`tools/fwmatch.py`, functions of the left body found in the right one. "Same" is
identical apart from addresses. Its function count is higher than `fw.db`'s
because it also splits off code only pointers reach.

| from → to | functions | found | same | ≥ 0.9 | named | named, found | named, ≥ 0.6 |
|---|---|---|---|---|---|---|---|
| I → III | 87,252 | 55,208 (63%) | 33,197 (38%) | 41,060 (47%) | 4,822 | 3,139 | 2,595 |
| II → III | 94,593 | 68,915 (73%) | 44,393 (47%) | 53,916 (57%) | 4,940 | 3,755 | 3,350 |
| E-M5 II → III | 99,580 | 69,185 (69%) | 44,653 (45%) | 54,153 (54%) | 4,903 | 3,741 | 3,360 |
| E-M1 → III | 98,663 | 65,498 (66%) | 42,534 (43%) | 50,981 (52%) | 4,812 | 3,558 | 3,125 |
| I → IV | 87,252 | 50,627 (58%) | 26,463 (30%) | 34,506 (40%) | 4,822 | 2,914 | 2,317 |
| II → IV | 94,593 | 62,302 (66%) | 33,277 (35%) | 44,189 (47%) | 4,940 | 3,524 | 3,022 |
| E-M5 II → IV | 99,580 | 62,603 (63%) | 33,616 (34%) | 44,525 (45%) | 4,903 | 3,512 | 3,040 |
| E-M1 → IV | 98,663 | 60,211 (61%) | 32,703 (33%) | 42,884 (43%) | 4,812 | 3,351 | 2,872 |
| III → IV | 115,359 | 83,394 (72%) | 53,003 (46%) | 67,462 (58%) | 4,812 | 4,471 | 4,227 |

Go I → II → III → IV rather than straight from the Mark I. A match is a lead: a
score under about 0.6 needs reading, and `fwmatch.py find` answers "near …" with
a guess from the neighbours when it has no match.

```sh
S(){ echo donors/$1/fw.db:donors/$1/fw.dissected/00.main-code-01.bin:$(cut -d' ' -f1 donors/$1/base.txt); }
tools/fwmatch.py build OUT.db "$(S em10mk2)" "$(S em10mk3)"     # 2-7 min, about 1 GB of RAM
tools/fwmatch.py find OUT.db 7D9C5AB8
```

Some anchors (Mark I → III, IV), all scoring 0.82 or more unless noted:

| what | Mark I | III | IV |
|---|---|---|---|
| `irq_register` | 0x7D9C5AB8 | 0x60434ECE | 0x60054FCE |
| flash bank lookup | 0x7D9CB202 | 0x6043A068 | 0x6005B63B |
| `cw_setColorPalette` | 0x7E227055 | 0x6106083B | 0x60D0EC44 |
| `SetPalette` | 0x7E337F49 | 0x611DF35B | 0x60E947F5 |
| findfirst / findnext / findclose | 0x7DE9E823 / 8BE / 921 | 0x609DD275 / 314 / 37A | 0x606362AD / 34C / 3B2 |
| shell dispatch | 0x7DA84EB8 | 0x6056E84A | 0x6018E6FD |
| parameter getter (0.65) | 0x7D9D36C4 | 0x6043E3A8 | 0x6005E96F |
| flash `READ` (0.21 on the III, confirmed by its use in c_start) | 0x7D992410 | 0x604014C6 | 0x6002144E |

## Cores

**Checked.**

- Three MN103S cores: the registries hold BOOT_CPU0, 1 and 2, code tests
  (0x8050) for 0, 1 and 2, and each has an interrupt block at
  0x99200000 / 0x99300000 / 0x99B00000. AM33-only instructions make up 0.004%
  (III) and 0.010% (IV) of the instructions sampled in called functions, which
  is misread data, so the ISA is the Mark I's.
- An ARM Cortex-A9 the MN103 side starts and stops. Both write the same three
  registers: 0x98800160 |= 0x78000, 0x9880014C |= 0x4000000, 0x98800140 = 1
  (III 0x604398F4, only on cpu1; IV 0x6005A61D). Its memory is seen at
  0xB0000000. The shell command is `arm`.
- **III**: the ARM image is entry 9 of block 02 (0x455B4000), about 0x3B000
  bytes, and it is an RTOS program (AM2ARM_*, WIFI_ISC_*, FILEISCARM task
  names) with a proxy for Wi-Fi sockets. The Linux loader in the shell reads
  `C:\TARGET\zImage`, `dc13.dtb` and `rootfs`, a development path.
- **IV**: entry 7 of block 02 (0x454A0000) holds that RTOS image, and also a
  complete Linux: zImage, device tree, gzip rootfs and a squashfs made in
  February 2020. The device tree says `panasonic,dc13`, one `arm,cortex-a9`,
  36 MB of RAM, and lists the SDIO host at 0x9A302000 and a UART at 0x9A500400.
  The Mark I's `HTTPD_*` tasks are gone from the MN103 task list, which has
  `WIFI_ISC_HTTPD_CGI_*` and `BLE_*` instead.

**Inferred.** On the IV the ARM runs Wi-Fi under Linux, and on the III under the
RTOS image. The rest of the camera does not seem to depend on it.

Tasks configured per core (registry entries, end marker included): III
142 / 73 / 29, IV 142 / 68 / 29, Mark I 145 / 30 / 17. 114, 27 and 16 of the
III's names are the Mark I's. Names, registries and table shape are unchanged,
so `tools/kernel.py` needs only addresses:

| | III | IV |
|---|---|---|
| task names cpu0/1/2 | 0x616F462A, 0x616F56D2, 0x616F5F60 | 0x613FF00A, 0x614000B2, 0x614008AA |
| task table cpu0 | 0x60418D34 | 0x60038A40 |
| task table cpu1 | 0x6041C4A4 | 0x6003C298 |
| task table cpu2 | 0x6041D488 | 0x6003D318 |
| vector page cpu0 | 0x60410000 | 0x60030000 |

## Hardware map

From `tools/hwmap.py`. "Same" means the same base and the same register offsets
in code matched by function, or the same offsets used by the driver of that
block. IRQ numbers are read from the registration calls. The III and the IV
agree on every one, except that the IV does not register 128 to 130, the SDIO
host its Linux owns.

| block | Mark I | III and IV | how it is known |
|---|---|---|---|
| interrupt controller | 0x992/993/99B00000, 0x7A IRQs | **same place, 0xB6 IRQs**, inner registers moved (+0x308 → +0x408, +0x1E4 → +0x2A8) | `irq_register` |
| timers | 0x98900000, IRQ 58-60 | **same block, more channels**, IRQ 88-90; compare at +0x74 (was +0x2C), acknowledge +0x15C (was +0x7C) | the tick handlers |
| system control | 0x98800000 | same place, **offsets moved** (+0x128 → +0x14C, +0xE0 → +0x1C8) | matched pairs, 15 registers |
| GPIO | 0x9B800000 | same place, **pin registers renumbered** (+0x0F4 → +0x030) | matched pairs |
| SIO / UART | 0x982 … 0x987 | **same** bases, a few extra registers | the driver's base table |
| ADC | 0x98C00000, IRQ 114 | same place, IRQ 163, 14 registers instead of 23 | handler |
| power / watchdog | 0x98E00000, IRQ 117, 118 | **same** (22 of 24 followed), IRQ 166, 167 | matched pairs |
| NAND | Denali at 0x98D00000 | **same** controller, 18 of 20 followed registers unmoved | matched pairs, `BadBlock` code |
| DRAM controller | 0x99E00000 | same place | driver |
| SD host | 0x99000000 / 0x99002000, IRQ 82-84 | **same**, IRQ 126, 127, 129; new driver | below |
| second SDIO host | none | **new**, 0x9A300000, IRQ 130, for Wi-Fi | base table, IV device tree |
| DMA / GUI draw engine | 0x9C100000, IRQ 109 | **same**, 19 of 19, IRQ 158 | matched pairs |
| GPU | 0x99400000, IRQ 89-94 | **same**, 349 of 351, IRQ 138-143 | matched pairs, DMP strings |
| codecs | 0x9B500000, 0x9B600000, 0x9B700000, IRQ 87, 88, 96 | same place, IRQ 134, 135, 145; the first two much changed | handlers |
| display controller | 0x9C000000, IRQ 21 | same place, IRQ 25 and 27; 115 of 130 (III) and 116 (IV) addresses shared, about 100 new; **driver rewritten** | handler |
| sensor front end | 0x9B000000, IRQ 4-7 | same place, **same IRQs**, 118 (III) and 115 (IV) of 227 addresses shared; driver rewritten | handlers |
| camera pipeline units | 0x9B1, 0x9B2, 0x9B3, 0x9B4, 0x9C5, IRQ 8-17 | same places, IRQ 8-19 (a fourth 0x9B2 and a fifth 0x9B4 unit); 0x9C500000 shrinks from 78 registers to 16; drivers rewritten | handlers |
| new pipeline units | none | **new**: 0x9C900000 (IRQ 21, 537 registers, one driver) and 0x9C800000 (IRQ 22) | handlers |
| mechanics | 0x9BA00000, IRQ 2 | same place and IRQ, larger, driver rewritten | handler |
| lens link | 0x9BB00000, IRQ 3 | **same**, 26 registers followed, few unmoved | matched pairs |
| image processor | 0x9E000000 | **moved and split**: 0x9F000000 (IRQ 148-151), 0x9F800000, and one page and IRQ each at 0x9CA, 0x9CB, 0x9CC, 0x9CD, 0x9CF | below |
| audio | not separate | 0x9C600000, as on the Mark II | `sca_drv_*` names |
| USB device | 0x98F00000, IRQ 80, 81 | **new core** at 0x98F0C100 and 0x98F20000, IRQ 124; no register shared | handlers, `[USB]` strings |
| 0x9C300000 (IRQ 113) | present | gone, not seen in tables either | page scan |

**SD host.** The first scan had it as gone, because it looks for addresses
written as immediates. The new driver adds offsets to a base from the table
{0x99000000, 0x9A300000} (III 0x60A9A3F0, IV 0x6070FFE4). 56 of the 58 core
offsets it uses on the III, and 53 of 55 on the IV, are ones the Mark I uses,
and the card's interrupt handlers read 0x99002000. `emu/sd.c` should mostly do.

**Image processor.** 36 registers could be followed from the Mark I. The control
page keeps its offsets for +0x6C and +0x74 (+0xB8 → +0x98), the DMA and JPEG
group moves by +0x380 (0x9E002500 → 0x9F002880) and 0x9E00A0xx becomes
0x9F80A0xx. The first scan's 0x9F00 page is this block, not a new one.

**Inferred.** What 0x9C900000 and 0x9C800000 do. They sit in the camera
pipeline's IRQ range, and 0x9C900000's driver is next to the front end's.

## The update image

**Checked.** The container is the Mark I's (`firmup.md`): every block of both
files passes `tools/cardfw.py`'s magic, tail-echo and word-sum checks with only
the model number changed, and the payloads equal oly_fw_manip's. There is no
signature field.

| # | kind | III flash, size | IV flash, size | what |
|---|---|---|---|---|
| 00 | 0x00 USR | 0x406E0000, 0x18FFFC0 | 0x406A0000, 0x18FFFC0 | main code |
| 01 | 0x01 OSD | 0x421E0000, 0x18FFFC0 | 0x421A0000, 0x18FFFC0 | strings, fonts, images |
| 02 | 0x06 RESCOM | 0x43AE0000, 0x24FFFC0 | 0x43AA0000, 0x2B1FFC0 | 11 / 9 resources, the ARM's software among them |
| 03 | 0x0E LUKE | 0x40002800, 0x357E0 | 0, 0x3FFC0 | Luke's program |
| 04 | 0x02 PIC | none | 0x468E0000, 0xC7FFC0 | JPEG-like pictures, as the E-M1 and E-M5 II carry |

### What block 03 is

**Checked.**

- It is a program for another MN103 chip: source paths `luke_main\src\cpu0`
  and `cpu1`, its own shell, 45 of 54 string offsets resolve at **0x40002800**,
  and its peripherals are at 0x9C00xxxx-0x9C11xxxx, not the camera's.
- On the IV the outer address 0 is a wrapper. The payload starts with {0x400,
  0x35A00}, and at 0x3E0 there is a second block header with address
  0x40002800, length 0x35800 and the same kind. Both bodies send the same range.
- The updater logs `LUKE Gets` and `TYPE_FIRMUP_WRITE_LUKE`, then posts command
  0x80 to the BC_MAIN task (III 0x60FE9BD6 → 0x604F1DE9 → 0x604EE03C). That
  sends an erase (0x2D: address, length) and then the data (0x2E) in 0x80-byte
  pieces through the `bc_ssc` serial layer.
- No direct call from that writer leads to the camera's flash bank writer,
  erase or program, on either body. The other kinds in the stock images do go
  there.

**Inferred.** Luke is the stabilizer controller: BC's status prints are stroke
limits in yaw, pitch and roll and a position. Flash 0 to 0x2800 in Luke is its
own boot code, which the update leaves alone (BC has `Boot SYS` and `Boot USR`),
so an interrupted Luke write can probably be repeated.

`tools/cardfw.py` refuses any block below 0x40300000 as a boot-area write. That
is right for the Mark I and wrong for kind 0x0E here.

### Where the updater is

**Checked.** Block 00 of both bodies holds a full copy of the card updater, as
the Mark I's does: the messages (`Binary file Hakken !!!!!`, `DeSecramble`,
`DCOLYMP`) and these names, with 130 on the III and 140 on the IV:

`S E G H W A M V D T I K N` + `130????.BIN`, `DATE????.BIN`, `PICTURE1.JPG`,
`PICTURE2.JPG`, `F???????.BIN`. The lens and flash updater in `api_firmup.c`
looks for `F???????.BIN` and `L???????.BIN` in the same folder.

The table it walks uses all of them but `D` and the two PICTUREs. Kinds the
Mark I's lacks: `K` is GPSMOD (the IV ignores the file) and `M` is BURE, another
external program.

- **III**: `S130????.BIN` (type 2) writes the boot area at 0x80000000 after the
  same `BOOT` trailer check, and skips the write when flash already matches.
- **IV**: there is no raw boot file. `S140????.BIN` (type 0x14) goes through the
  ordinary block parser, which has a new kind **0x10 BOOT** written first, to
  the address in its header.
- The flash access guard works as on the Mark I: code class 0x1xx lets any
  address through, and the updater sets it. Otherwise writes are limited to
  0x40060000-0x406E0000 (IV: -0x406A0000), 0x41FE0000-0x421E0000 (IV:
  0x41FA0000-0x421A0000) and from 0x47560000 up.

**Not known.** The copy that matters is the one in the second boot stage, which
runs with OK held. Neither update contains it. No start of block 00's
`FIRMUP_CLI` task was found in either body, and none is found in the Mark I.

### How risky a modified image is

**Checked.** Stock images write nothing below 0x40060000 of the camera's flash.
That area is the boot stages' on the Mark I, and the guards of the III and the
IV treat it the same way.

**Inferred.** Replacing block 00 alone should leave the boot stages intact, and
if theirs works like the Mark I's, OK at power-on would still reach an updater.
An image for these bodies should hold block 00 only: no LUKE, LENS, FLASH or
BOOT block.

**Needed first**, all from a camera:

1. A dump of flash 0x40000000-0x40060000, to read the boot decision.
2. Proof that a stock image can be flashed again with OK held, on a body whose
   version already matches.

## What a port would take

Counts are functions named by address in our code and how well they were found
(`tools/hwmap.py uses`, from the Mark I directly; going through the Mark II will
find more).

| our code | functions | III: same / ≥ 0.9 / ≥ 0.6 / weak / none | IV |
|---|---|---|---|
| plugin loader and SDK | 57 | 10 / 9 / 11 / 9 / 18 | 7 / 9 / 9 / 6 / 26 |
| `patch.py` | 61 | 3 / 4 / 8 / 9 / 37 | 2 / 3 / 6 / 6 / 44 |
| em10emu | 103 | 5 / 16 / 15 / 14 / 53 | 4 / 11 / 13 / 11 / 64 |

### Loader

- **Reuse**: the toolchain and ABI (same ISA), the plugin format, the container
  tool with a model number, file access and the palette calls, the page's own
  drawing code.
- **Find again**: the 27 (III) or 32 (IV) weak or missing functions above, the
  setup-menu tables, canvas and palette addresses in RAM, the picture hooks.
- **New**: a place to live. c_start and a later loader read ten sections with
  gaps between them that are never loaded, like the Mark I's. The largest empty
  gaps are 92 KiB on the III (0x60933000 and 0x60972800) and 684 KiB on the IV
  (0x6121C000), where the Mark I has 403 KiB. The later nine sections are in a
  table at 0x60405F1C (III) and 0x600269D8 (IV), `{RAM, flash, RAM}`, with
  their ends in the switch at 0x60422899 (III) and 0x60045794 (IV). Whether that RAM stays free at run time is not known.
- **Image-processor plugins** need the register work redone: the block moved
  and its drivers are new.

### em10emu

- **Reuse**: the CPU, memory, NAND, SD host, DMA/draw engine, power and
  watchdog models, SIO, and the kernel tools.
- **Adjust**: interrupt count and offsets, all IRQ numbers, timer, system
  control and GPIO offsets, the section loader, every hooked address.
- **Write new**: the front end and pipeline units with 0x9C8 and 0x9C9, the
  image processor's split blocks, most of the display controller's second half,
  a stand-in for the Cortex-A9's mailbox, one for Luke's serial replies, and
  the new USB core if it is polled at start.
- The boot stages, parameter bank and factory pictures need a camera's dump, as
  on the Mark I.

The III is the better first target: more of it matches, and its Wi-Fi side has
no Linux. Most of the hardware work then carries over: of the registers followed
from the III to the IV, nearly all sit at the same address.
