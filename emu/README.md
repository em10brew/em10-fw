# em10emu — E-M10 (TruePic VII) system emulator

Runs the real v1.4 firmware: all three MN103/AM33-2 cores, the µITRON RTOS,
and the SoC peripherals as far as they are modelled. Unmodelled MMIO behaves as
plain registers, logs its first touch, and stops the run when the firmware
polls one address with no model (`polling … with no model`).

```sh
make
./em10emu -N ../emu-state/nand.img ../unpacked/OLY_E_113_1400.dissected ../orig/OLY_E_113_1400_0000_0000.BIN
```

```sh
./em10emu -w -N ../emu-state/nand.img ../unpacked/OLY_E_113_1400.dissected ../orig/OLY_E_113_1400_0000_0000.BIN
```

`-w` opens a window on the camera's rear monitor, paced to real time (needs
SDL2 at build time): the firmware's three OSD layers as the display
controller scans them out, over this computer's webcam (`EMU_WEBCAM`,
default /dev/video0 through ffmpeg; `lavfi:testsrc2` for a test pattern)
while the camera is in live view, black when it is not (the menu). The
emulator produces no image data of its own, so the webcam stands in for the
sensor at the display; the firmware never sees it (exposure and focus know
nothing of it, and a picture taken comes from `EMU_RAW`). Keys: arrows, Return (OK), m (MENU), i (INFO),
q (playback), Delete (erase), +/- (zoom), v (movie); they type `app key …`
on the debug shell, which the window enables at 3 s. `EMU_UI_SHOT=f.ppm`
keeps the last frame shown.

Options: `-n N` instruction budget per core or `-s SECONDS` of virtual time,
`-i FILE` console script (lines `<seconds> <text>`; `!key CODE` presses a
key `app key` has no name for (the next `app key o` posts CODE: OK is 4, UP
5, DOWN 6, LEFT 7, RIGHT 8, MENU 0x89, INFO 0x1205, ERASE 0x84, PLAY
0x87, zoom 0x0A/0x0B, movie 0x160A; the shutter has its own lines, see
"Taking a picture"),
`!pwr +N` / `!pwr -N` holds / releases power input N (2 card, 3 lever, 4 USB),
`!sdk A B` sends the next OK press / release to the GUI as SDK events A / B
(OK is 0x44, UP 0x34, DOWN 0x38, LEFT 0x3C, RIGHT 0x40, POWER 0x24, MENU 0x48,
INFO 0x58, PLAY 0x4C, ERASE 0x54; half press 0x2C/0x2D, full press 0x30/0x31,
which the GUI takes but the shooting app does not: it reads the release
elsewhere), `!post V` makes the next OK press post the whole event V; `:` switches the debug
shell to the full `USR>` command set: `cam poweron`, `ui key`, `disp`, `osd`,
`mcon`, `per`, …), `-c` log each function the first
time it is called (pipe through `./annot.sh` for names from `disasm/fw.db`),
`-t` trace every instruction, `-m core` write RAM + core state at exit
(`python3 core.py core ADDR [N]`). `EMU_VERBOSE=1` turns on the firmware's own
debug prints; `EMU_NAND_LOG`, `EMU_IRQ_LOG`, `EMU_SIO_LOG=ch`, `EMU_ALEX_LOG`,
`EMU_TIMER_LOG`, `EMU_GPIO_LOG` (also pin edges), `EMU_FE_LOG`, `EMU_DCON_LOG`,
`EMU_IRQREG_LOG` (every IRQ the firmware registers, with level and handler)
and `EMU_IOTRACE=base,size` (all access to unmodelled MMIO in a range) log the
matching hardware; `EMU_DUMP_IRQ=1` prints the interrupt state at exit.
Debugging the firmware itself: `EMU_WATCH=addr,…` logs registers, return
address and the words at each RAM address register whenever a core reaches an
address; `EMU_WWATCH=addr[,len]` logs every write to a RAM range (any view);
`EMU_RWATCH` the same for data reads; `EMU_CALLS=from,to` (seconds) logs every call made in that window with d0-d2 and a0; `EMU_ENG_WR=1` logs the pipeline
engines' register writes; `EMU_DMAC_LOG=1` the GUI's draw commands (each
bitmap with its source, destination and colour map; `tools/guistore.py`
maps a source to its image); `EMU_POKE=addr=val[@sec],…` writes a word at a
virtual time, e.g.
`606f697c=ffffffff@0.03,6044acac=ffffffff@0.03,6044acb0=ffffffff@0.03` turns
on the app/api debug prints (`api_exec_start`, `appevent::Wait_Event`, every
API call). `EMU_PWRKEY=k` picks the wake input (default 0, the power lever; 3 is the
OK button, 4 USB power), `EMU_PWRHELD=mask` the power inputs held (default
0x1A: shutter button and OK up, no USB power; and 0x04 with no SD card;
`EMU_PWR_LOG` logs the power controller's register writes), `EMU_PIN=pin=level,…` forces GPIO input levels,
`EMU_EVF=1` opens the EVF instead of the rear monitor at start, `EMU_DIAL=n` the mode dial position (default 1, P; 0 iAUTO,
2 A, 3 S, 4 M, 5 movie, 6 photo story, 7 SCN, 8 ART). All nine start. Only
P/A/S/M use the fast start; the others are started by the GUI, which powers
the camera off again unless the wake-up was the power lever (earlier
versions woke it through the OK button's input and never got past that).
`EMU_DUMP=dir` loads what plugins/sysdump read on a camera (the card's
`C:\PLUGINS\`, e.g. `../patched/card-test26/results`): SD_BOOT.BIN is flash
0x40000000-0x40300000 (the boot stages, the parameter bank with that
camera's calibration, the Bank and Mode_Bank pairs, the settings), SD_Fnn.BIN
the factory PIC block after block 02 (menu backgrounds, mode guides, sounds),
SD_ROM.BIN the boot ROM at 0x40000000. The firmware then starts as that
camera does: its language and settings (the menus come up in English, Custom
Menu on, SCN on the scene and ART on the filter last chosen), and of the first 41 flash operations of a
boot 39 are the camera's own (address, destination, size, from its READ log;
the other two are the same reads in the other order). `EMU_DUMP_PINS=1` adds
the camera's input pin levels (SD_REGS.BIN). That camera had a lens on, so
add `EMU_LENS=1` (below).
The dump holds that camera's serial numbers and stored Wi-Fi settings; keep
it out of git (`patched/` is ignored).

`EMU_BOOT=1` (with `EMU_DUMP`, which supplies the boot stages) starts in the
boot loader instead of at block 00's entry: the first 0x1000 bytes of the
flash image go to on-chip RAM at 0x47001000 as the mask ROM leaves them, the
first 128 NAND data pages are programmed from the same image so the first
stage's own DMA loader finds its DRAM library at 0x7D971400, and the camera's
code does the rest — DRAM, the NAND controller, the boot decision, loading
block 00 and jumping to it. At 4 s the screen is identical to a normal start.
Four routines are stood in for (`boothooks` in `hle.c`, looked up only under
EMU_BOOT): the DRAM bring-up at 0x47001CDB, and the pre-block-00 flash read,
erase and program (0x7D971C18, 0x7D971B77, 0x7D9B40BE), whose sector
translation layer is no more modelled than block 00's own `READ`. The erase
and program hooks sit after each routine's call to the flash access guard, so
a destination the guard refuses still hangs the run as it would on the camera.
`EMU_FLASH_OUT=file` writes flash 0x40300000-0x44600000 at exit, so an update
can be checked byte for byte. Note that EMU_BOOT writes NAND pages into the
chip image, so give it a scratch `-N`.

With **`EMU_PWRHELD=0x12`** (OK held, card in) the loader runs the second
stage's `[firmup]` card updater against an `EMU_SDIMG` card instead: put a
firmware file in `DCOLYMP/` and watch it on the UART console. `notes/firmup.md`
has the format, the file names and what each outcome prints.
`EMU_SDIMG=file` puts an SD card in the slot (`emu/sd.c`): the SoC's TMIO-style
SD host at 0x99002000 and its DMA front end at 0x99000000 (IRQ 82 DMA end,
83 card detect, 84 core) with an SDHC card backed by a raw image, e.g.
`truncate -s 2G sd.img; mkfs.fat -F 32 sd.img`; `mcopy`/`mtype` reach its files.
The firmware's own driver initialises the card, its FAT layer mounts it,
the shooting screen counts the free shots, and FILEFGND reads and writes
files on it. `EMU_SD_LOG=1` logs commands and transfers, `=2` every register
access.
`EMU_WLAN=ssid[:passphrase][,ssid2…]` powers the Wi-Fi chip (`emu/wlan.c`), a
Broadcom BCM43362 on the SD host's second port, with these access points in
range (`EMU_WLAN=1` is one open network, emunet). The camera's own driver finds
it, downloads its firmware into it and runs it. The firmware image is not
executed: the chip's end of the protocol is written from the driver's side and
the public Broadcom sources, so a timing or an error the model gives is not
evidence of what the chip does. Station mode works (scan, join, WPA2
passphrase, events, Ethernet frames) and so does the camera's own access point
as far as coming up and going down; no phone can join it. The network is
192.168.77.0/24 inside the emulator, with a DHCP server, a name server that
gives every name the gateway's address, and TCP: a connection to the gateway,
192.168.77.1, goes to the same port on this computer's 127.0.0.1, and one to
anything else is refused. It needs no root and nothing leaves the computer.
`EMU_WLAN_LOG=1` logs requests, events and connections (`=2` every frame and
SDIO command), `EMU_WLAN_PCAP=file` records the frames for Wireshark,
`EMU_WLAN_NOISE=ms` broadcasts an ARP request that often, as other hosts do,
and `EMU_WLAN_DHCP=0` is a network without a DHCP server (`=N`, one that
answers only N seconds after the join). To start the camera's access point from
the console: `app key m`, `wifi mngr on`, `wifi mngr start pri`, then
`wifi mngr number` and `wifi mngr stop`. The menu's own Wi-Fi item does not get
that far here, because it first waits for live view to stop.
`EMU_SD=dir` stands in for the card under `C:\PLUGINS\`: the firmware's
fopen/fread/fwrite/fclose (hooked at their entry, before the call is passed
to the FILEFGND task) serve `dir/PLUGINS/<name>`, names matched without
case, and findfirst/findnext/findclose list `C:\PLUGINS\*`; any other path
or handle goes to the firmware. Because the hook sits
before that hand-off, a file call from the wrong task works here and can
still hang the camera (it did, from the Homebrew page's data callback).
`EMU_LOAD=file@addr,…` copies files into RAM after the firmware is loaded.
Memory starts the way the camera's does: the boot loader's part of block 00
(up to 0x7D9A0000) is in RAM, c_start READs the other sections from flash by
its table at 0x7D9988E8, and the padding between sections is never loaded;
block 00's address range starts as noise, the rest of DRAM as zeros (noise
everywhere gives a card error, so the camera's boot loader evidently clears
it). `EMU_NO_HLE=1` turns off every stand-in below, for running something that is
not the camera's firmware (`openkernel/`), whose own code sits at the
addresses the hooks watch.
`EMU_FULLLOAD=1` loads the whole block up front as earlier versions did,
`EMU_GARBAGE=0` / `all` give zeros / noise everywhere. With the full load,
code patched into the padding ran here and crashed the camera.
Misaligned CPU data accesses (words off a multiple of 4, half-words off a
multiple of 2), which the MN103S does not perform, are logged as
`misaligned cpuN pc … rdNN/wrNN addr`; `EMU_MISALIGN=stop` exits (status 3)
at the first. Use it for any new code: the stock firmware makes none.
`python3 rtos.py CORE -f` lists the RTOS tasks on all three cores with each
waiting task's return-address chain.

Status (2026-10-06): the whole start-up runs (Usr0–4, Pr0–4) the way a
power-lever start does on the camera: camera-on checks (lever, no USB, HDMI,
AV cable or SD card, mode dial on P), display open on the rear TFT, sensor
power-on, the image-stabiliser parameter download and its "done" notify,
lens set-up, live-view start, and the hand-over to the C++ GUI. The camera
driver runs its live-view frame cycle for real (drive mode HSSC, exposure
and focus settings executed every frame against the timing generator's frame
positions and the pipeline engines' latch interrupts). The GUI draws through
the DMA command engine (`soc.c`: fills, copies, run-length images and font
glyphs with colour maps): the shooting screen's Super Control Panel renders
correctly, and MENU (`app key m` on the console) opens the menu, which
renders too (in Japanese, the fresh NAND's language).
`python3 keys.py "m d d d d r" out.png [DISSECTED BIN]` boots, presses keys
and saves the screen, for the stock firmware or a patched build;
`python3 shot.py CORE out.png` renders the GUI's two OSD layers from a `-m`
core through the OSD driver's live palettes (`-a ADDR` one canvas alone).

Live view starts, runs, stops and restarts on the firmware's own code: the
stand-ins `hle.c` had for it are gone (and `EMU_CAMWDT` with them). It has no
picture: only a full-size read-out gets sensor data. What `hle.c` still changes
for the shooting side is one check: with no lens on the mount the firmware
refuses the shutter, and em10emu lets it through (`EMU_LENSCHECK=1` keeps the
refusal). The image-stabiliser board on ch0 still answers
wrongly (`stbd 2300073E`), which the firmware tolerates. The GUI App log is
turned on with `EMU_POKE=6046017c=2@0.061`, the GUI's own trace (`[HLS]: …`)
with `60007e5c=0@0.061`; the latter prints so much that the camera driver
misses its frame deadlines after a few seconds (`cam 0A093000 00000597`,
which is final). The `sdk` shell command reaches its debug commands, `cam
dbginfo` and `cam dbgmon print` the camera driver's state and command trace.
Idle cores halt and virtual time skips to the next event, so 20 s of boot
takes ~4 s. The camera's cpu0 runs 73.9 one-byte nops per microsecond
(13.5 ns each, SYSDUMP test 26), yet each instruction costs 3 ns of virtual time per core here
(`EMU_NS_PER_INSN`): at 5 ns the camera driver missed its live-view frame
deadlines after some seconds (`cam 0A093000 00000597`), sooner with a card
to mount, and the GUI then ignores keys; the camera never misses them.

## The E-M10 Mark II

Give it the Mark II's blocks and BIN and it boots that instead:

```sh
./em10emu -s 6 -N nand2.img -m core ../donors/em10mk2/fw.dissected ../donors/OLY_E_120_1400_0000_0000.BIN
```

`models.c` has one row per camera (hook addresses, pins, dial, vector pages);
the model word in the BIN's header picks it, and the Mark I is the default. A
new hook or pin goes in both rows. Addresses in this file and in comments are
the Mark I's; `../notes/em10mk2-map.txt` has the others. `shot.py`, `core.py`
and `rtos.py` take either camera's core. `keys.py` boots it when given the two
paths, but on `../emu-state/nand.img`, which holds the Mark I's settings.

Stock 1.4 reaches the shooting screen, the menu and playback, and takes
pictures. The full press is pin 0x52 there (`!pin 52=0`), the half press the
same as below. Its card needs a partition table and 32 KiB clusters
(`../notes/em10mk2.md`). There is no `EMU_LENS`, `EMU_BOOT` or `EMU_DUMP`
for it; movies have not been tried.

## The shutter button

Its first stage is power input 1 and its second GPIO pin 0x3D, both active
low. In a console script `!pwr -1` is a half press, `!pin 3d=0` the full
press, `!pin 3d=1` and `!pwr +1` let go (`!pin PIN=LEVEL` drives any GPIO
input). The firmware's key scanner then posts the four events itself
(0x02000100 / 0x02000101 and the 0x0201 releases through 0x7DA8C200) and
the GUI gets its half-press and release events. Pin 0x14 is the lens mount
switch and is held low (no lens) unless `EMU_LENS` is set.

## Taking a picture

```sh
python3 ../tools/rawframe.py photo.jpg shot.raw
truncate -s 2G sd.img; mkfs.fat -F 32 sd.img
printf '5 !pwr -1\n6 !pin 3d=0\n6.3 !pin 3d=1\n6.5 !pwr +1\n' > press.txt
EMU_RAW=shot.raw EMU_SDIMG=sd.img ./em10emu -s 14 -i press.txt -N nand.img \
    ../unpacked/OLY_E_113_1400.dissected ../orig/OLY_E_113_1400_0000_0000.BIN
mcopy -i sd.img ::/DCIM/100OLYMP/P1010001.JPG .
```

`EMU_RAW=file` is what the sensor sees: one frame in the camera's own layout
(format 0x107, 25776128 bytes), which `tools/rawframe.py` makes from a picture,
or from an ORF through LibRaw's `unprocessed_raw` (that path has not been run on
an ORF yet). Without it pictures come out black. Playback (`app key q`) shows
the new picture like any other.

P, A, S, M, iAUTO, SCN and ART take pictures. The meter sees no light, so P and
A expose for 2 s with noise reduction's second, dark exposure; S and M use the
speed that is set. With `EMU_LENS=1` the focus has to be on MF: S-AF finds no
contrast in an empty live view and the firmware does not release.

The firmware does the whole sequence itself: closing the shutter, the exposure,
the read-out, subtracting the dark frame, the rec module's jobs, the EXIF
header, the rate control (it codes the picture again with other quantizer steps
until the size fits), the thumbnail, the 1920x1440 preview when the settings ask
for one, and the file. `img.c` computes what the hardware would:

| step | from the firmware | stand-in |
|---|---|---|
| raw frame | where it goes, dark subtraction | the frame itself |
| develop | crop, sizes, black level, white balance gains, color matrix, both chroma curves, the color key | bilinear demosaic (an average when the picture gets smaller), the sRGB curve in place of the camera's tone curve, the white level |
| JPEG | quantizer steps, restart interval, size reported back | libjpeg |

There is no sharpening, noise filter, shading or distortion correction, picture
mode tone curve or art filter, so **the colors and tones are not the camera's**.
The face detector's small copy (format 0x304) is not made, and burst,
bracketing, RAW files, flash and movies have not been tried.

`plugins/test/shoottest.py` takes seven pictures this way and checks them, four
of them with a plugin.

## The lens

`EMU_LENS=1` puts a simulated lens on the mount (`lens.c`): the firmware
connects to it, reads its pages, starts live-view sync and reaches the
shooting screen with F3.5 and S-AF where it shows MF without a lens. It has a
focus position (0 to 2000 pulses) and a zoom encoder. In a console script
`!ring N` turns the focus ring, which moves the focus only while the body has
the lens in MF, and `!zoom N` sets the zoom encoder (0-7). `EMU_LENS_LOG=1`
logs the commands and each move, `=2` every status poll as well.
`EMU_LENS=2` is the same lens refusing direct focus moves (`B_ A2`-`A4`)
while sync is on, and `EMU_LENS_IGNORE=N` makes it ignore, for the sum of 1, 2
and 4, live view's offset moves, its absolute ones and the direct ones; 8 leaves
its pulse count out of the status and 16 makes it count the other way.
`EMU_LENS_US=N` is its time per pulse, 50 microseconds by default.
`EMU_LENS_VER=hex` sets its protocol version.

The lens is built from the body's side of the link: it answers what the
body's parsers accept, and its tables, flags, speed and pulse range are made
up. It shows what the body sends and when. It cannot show what a lens on a
camera does with it.

`mec.c` models the two sync generators only as far as the firmware needs to
start sync. In long runs `EMU_NS_PER_INSN=2` avoids the missed live-view
deadline (`cam 0A093000 00000597`), which happens with and without a lens.

## Playback

With a card that holds pictures (`EMU_SDIMG`, files under `DCIM/100OLYMP/`)
the playback button (`app key q`, `q` in the window) shows them: the
firmware reads the file, decodes its 1920x1440 preview and has it resized
into the 720x480 display buffer; left and right step through the card, INFO
through the overlays (the detailed one with the shooting data and a reduced
picture; its histograms stay empty). The `-w` window and `shot.py` draw that
buffer under the OSD.

With a camera's dump (`EMU_DUMP`) the same path draws the factory pictures:
the menus' background (the navy gradient with the rendered camera; the
adabit builds paint over it) and the sample pictures of the SCN, ART and
photo story screens.

## How it fits together

- **CPU** (`gen.py` → `isa.inc`, `cpu.c`): the instruction set is generated
  from GDB's `sim/mn10300` `.igen` files (`isa/`, GPL-3.0), bodies used
  verbatim; `isa/em10.igen` adds the MN103 extension-unit forms this core has
  and GDB's am33_2 model lacks (`putx`/`putcx`, `getchx`/`getclx`, short
  `swap`/`swaph`, and the single-precision float set the firmware's float
  library uses: udf02–06 add, subtract, multiply, divide, compare, udf14
  int↔float). `gen.py` patches three GDB faults: `mulqu` with an immediate
  sign-extended it (every `udfu01 184,d1` table index went negative), `bsch`
  never wrote its result, and the float set's opcodes decoded as saturation
  and FPU instructions. Decoding is checked against objdump over block 00: every
  real instruction agrees in length. A decode cache validates its bytes on
  every hit, so code copied at run time needs no invalidation.
- **Boot** (`main.c`, `hle.c`): block 00 is loaded where the boot loader puts
  it (0x7D991020) and the loader's hand-off block at 0x60000000 is rebuilt
  (bank descriptors the firmware's own bank lookup at 0x7D9CB202 expects).
  c_start's `READ` (0x7D992410) is served from the BIN blocks laid out at
  their flash addresses, because the NAND image has no STL volume yet.
- **Interrupts** (`intc.c`, `soc.c`): MN103 GxICR/IAGR per core; IRQ routing
  through the per-core blocks at 0x99200000/0x99300000/0x99B00000, inter-core
  mailboxes (IRQ 120), the 1 MHz timer block at 0x98900000 (RTOS tick = IRQ
  58). Per-core vector pages are 0x7D9A0000 / 0x7D9C0000 / 0x7DA70000.
- **Flash**: READ is answered from a flash image (above); the firmware's
  ERASE (0x7D9922AC) and WRITE (0x7D9CBA1C) still run against the NAND model
  and are mirrored into that image, so banks and settings it writes read
  back within a run. Nothing is kept between runs.
- **Hand-off block**: 0x60000000 holds the flash areas as the camera's boot
  loader leaves them (0x800 at 0x400F0000 / 0x40110000, the 0x10000
  Mode_Bank at 0x400E0000 / 0x40100000, the 0x20000 Bank at 0x400A0000 /
  0x400C0000, all to 0xBFFxA000).
- **Timers** count down from their compare value, as the camera's do (the
  firmware's clock is 0x3FFFFFFF - channel 9).
- **Mechanics** (`mec.c`): the controller at 0x9BA00000, IRQ 2. Its two
  analog comparators are modelled as a crossing 20 ms after the start: with
  a real parameter bank live view opens the shutter first and waits on one
  (a charge under 10 ms or over the firmware's timer is damage 0x8809 /
  0x8807, which the take module keeps, and live view never starts). The
  shutter magnets' timed drive is modelled too, with its repeat mode for long
  exposures, and so are the shutter's position switch (GPIO 0xA4) and the X
  contact (`stb.c`), which the firmware checks on every shot.
- **Image processor** (`ipu.c`, `hle.c`): every start through +0x58 / +0x5C
  completes with the same bits in the side's high status word, so no job
  times out (0x9ECB before, in playback and in the dial positions the GUI
  starts), and with the low status bits the driver enabled; a job in two passes
  ends its first with low bit 11 and the transfer unit's status bit 7. Three things produce data: the JPEG decoder (start bits 20-21
  with module group +0x1C = 0x100E00; stream address at +0x2704, output
  Y0 Cb Y1 Cr at +0x258C, pitch +0x2590, bytes +0x2598; libjpeg), transfer
  unit A's buffer fill (+0x9C9C = +0x9CB0, bytes +0x9E68, level +0x9E60),
  and, at the job level rather than in the registers, the 0x302 to 0x302
  resize (parameter input: source at +0x14, destination at +0x114), nearest
  neighbour. The still's jobs and the JPEG codec (0x99900000, IRQ 97) are in
  `img.c`, see "Taking a picture". Everything else an image job would compute
  is still missing.
  `EMU_IPU_JOBS=1` logs each job's parameter input, `EMU_IPU_LOG` the
  register writes.
- **Display** (`dcon.c`, `ui.c`): the picture plane is at the controller's
  +0x038 while +0x030 bit 5 is set (playback) or +0x03C with bit 4 (menu and
  mode-screen backgrounds; +0x0A4 / +0x0AC its size, 720x480, 1600 bytes to
  a row). `-m`
  adds the controller's registers to the core as a page at 0xFFFFF000 for
  `shot.py`.
- **Peripherals**: Denali NAND controller + Toshiba 2 Gbit chip (`nand.c`),
  DMA fill engine, system control (core release), watchdog/reset controller,
  ADC (`adc.c`), GPIO pins, GPIO timers and software IRQs (`gpio.c`), six
  SIO ports with UART/SPI/I2C modes, the Alex sub-CPU link and its program
  download, the power IC (`sio.c`), the sensor front end skeleton (`fe.c`),
  the display controller's frame interrupt (`dcon.c`), the front end's VD,
  frame-synchronous updates, line timers and frame-position comparators
  (`fe.c`), the pipeline engines' double-buffered register sets with their
  frame-start latch and result interrupts (`eng.c`), the image processor's
  interrupt status and transfer units (`ipu.c`), the GPIO block's
  bit-search unit (`gpio.c`).
- **Handshakes**: GPIO pin interrupts come from the firmware's own slot table
  (0x7DA62FA0: 16 pins per status/enable pair, IRQ 34 + group), so an input
  edge raises the right IRQ. Alex's ready line (GPIO 0x9D) follows the
  request line (GPIO 0xB6) and pulses low after each `{len, data}` chunk of
  the image-stabiliser protocol; replies are zeros of the expected length.
