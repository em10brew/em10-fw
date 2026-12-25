# System: boot, memory, OS, debug shells

## Memory map (virtual, as used by block 00)

| range | what |
|---|---|
| 0x00008000–0x000080xx | CPU special registers: IVAR0..7 at 0x8000–0x801C (low 16 bits of handler addrs), 0x8050 = current CPU number (read in printf etc.), 0x8070 = control (boot sets bits 0–1) |
| 0x40000000+ | flash (block 00 is stored at 0x40300000, 01 at 0x41500000, 02 at 0x42D00000) |
| 0x47000000–0x47001FFF | on-chip RAM: boot SP = 0x47000FFC; 0x47001000 = memcpy-like helper, 0x4700110C = memset-like helper (both called from everywhere) |
| 0x60000000–0x6FFFFFFF | DRAM, cached view (globals at 0x6044xxxx, 0x6068xxxx …) |
| 0x7D991020–0x7EB91000 | block 00 code + rodata (cached DRAM, 0x7D99… − 0x40000000 = phys 0x3D99…) |
| 0x8FF00000–0x8FF003FF | per-CPU scratch / early globals (0x8FF0007C = console UART select) |
| 0x98400000, 0x98700000 | UARTs (console): +0x08 RX data, +0x0C RX count, +0x18/+0x1C TX |
| 0x9880_00D0, 0x9C10_0000 | memory controller / region setup used by mmu_map_range |
| 0xA0000000+ | DRAM, uncached alias of 0x60000000 (`addr & 0x3FFFFFFF` = phys) |

`mmu_map_range` (0x7D991452) masks both ends with 0x3FFFFFFF, sets bit 31 and
programs 0x9C100000 / 0x988000D0, so 0x6…/0xA… are cached/uncached windows on
the same physical DRAM.

## Boot (0x7D991020)

1. `and 0xF0FF,psw` (interrupts off), two tiny `calls` (0x7D991104 copies a
   word from 0x98xx0060 to 0x6068xxxx; 0x7D9910F9 sets bits in (0x8070)).
2. Three `mmu_map_range` calls set up memory windows.
3. Writes the interrupt vector registers 0x8000–0x801C with the low halves of
   handlers at 0x7D999020, 0x7D999048 … 0x7D999070.
4. SP = 0x47000FFC, `jmp 0x7D991114` (`c_start`): copies 0x5B4 bytes from
   0x7D99F020 to 0x60000FE0 (vectors/early data), runs init steps printing
   progress markers ("CPU0!", flash bad-block scan "[FLASH]BBM …"), maps the
   other two blocks, starts the RTOS.
5. User start phases: `Usr2` … `Usr4` print markers and create task groups
   (`USRSTART_FIRST` … `USRSTART_FIFTH`); see 0x7DA87B6F onwards.

## Boot and flash, from the camera (SYSDUMP, test 26)

Flash 0x40000000-0x40300000 (READ volume 0, not in the update BIN):

| flash | what |
|---|---|
| 0x40000000, 0x7800 | first stage: `mov 0x47001010,a0; jmp (a0)`, so the SoC's ROM loads it to on-chip RAM at 0x47001000 (the on-chip RAM is therefore at least 0x8800 long, not 8 KiB). It starts by programming the clocks: 0x98800184 = 0x110, 0x98800188 = 0x106042 then 0x106047, 0x988000FC = 0x80111 |
| 0x40020000, 0x31800 | second stage: loaded at **0x7D9A0000**, entry 0x7D9A0008 -> 0x7D9BCB80; its own 9-task RTOS, FAT, flash and sub-CPU code and the `[firmup]` card updater (DCOLYMP, TYPE_PIC/C3D/LANG/SOUND/GPS/PSES ...). **`firmup.md` has all of it**: how the updater is reached, the card file names, the verified container format, the write order, the flash access guard |
| 0x40060000, 0x40000 | parameter bank: 8 header bytes, then `{u16 id, u16 bytes, data}` records (0x007D `PRM_SERIAL_NUM_CCD` is 16 ASCII digits) |
| 0x400A0000 / 0x400C0000 | bank pair read to 0xBFFCA000 (0x20000) |
| 0x400E0000 / 0x40100000 | bank pair read to 0xBFFEA000 (0x10000), 0x400F0000 to 0xBFFFA000 |
| 0x40120000-0x401C8000 | 0x8000-byte tables, one per 0x20000 |
| 0x40200000, 0x60800 | high-entropy data, first 0x400 read to 0xBFD6A000 at boot |
| 0x40280000, 0xB800 | settings: boot reads it to 0xBFF6A000, and erases and rewrites 0xBA00 bytes |

Boot ROM: the CPU reads a 2 KiB mask ROM at 0x40000000 (0x4F5 bytes of code,
mirrored every 0x800; `patched/card-test26/bootrom.bin`). Reset sets
0x988000FC = 0x80111 and the cache control, SP = 0x47000FFC, and reads the
strap word 0x9B8012A0 (0x38 on this camera while running):

- bits 0-1 = 0, NAND: sets up the Denali controller (2048-byte pages, 64 to
  a block, when the strap's bits 3 up are 2 or more, else 4096 and 128),
  reads the
  first 4096 bytes of flash through the indexed window (0x98D01800 =
  0x04000000 + page, data at 0x98D01804) to 0x47001000 and jumps there. The
  first stage loads the rest of itself.
- bits 0-1 = 1: programs 0x98D00180.., writes 2 to the strap register and
  jumps to 0x40000000 again, so that write maps something else there.
- bits 0-1 = 2 or 3, SD card: picks a pin set by bits 4 up, resets the card
  host at 0x99002000 (SOFT_RST = 7), sends CMD0, CMD8 (0x1AA), CMD55 and
  ACMD41 (OCR 0x40300000 / 0x60300000), loads to 0x47001000 and jumps. What
  it expects on the card is not worked out, and the straps are board pins.

Exceptions in the ROM (0x400004DB) write the reset key 0x20041001.

Registers as read on the running camera (SD_REGS.BIN): system control
repeats every 0x400; clock words +0x008 = 0x2DB, +0x00C = 0x17, +0x0FC =
0x80111, +0x184 = 0x1110, +0x188 = 0x106047, core release +0x0D8 =
0x1BFF6FF9. The CPU page has the vectors' low halves at 0x8000-0x8018
(0x20, 0x48 ... 0x70) and their base 0x7D9A0000 at 0x801C, 0x8070 = 0x0F,
the group levels 0x8940-0x8958 as the RTOS sets them. No register in these
blocks reads as a chip or CPU identification.

After block 02: three factory picture blocks, each with the BIN's block
header (`OE 11 30`, its own flash address at +8, bytes at +0xC) and a count
at +0x14, then `{u32 flash address, u32 bytes, 0, 0}` per entry from +0x20:
0x44A80000 (268 entries, 48 used: the art-filter frame masks and full-size
samples, 3456x3456 to 4608x3456), 0x46560000 (258 entries, 142 used: every
screen picture, 640x480 baseline 4:2:2 JPEGs of 20-91 kB: the menu
backgrounds 0-48, SCN samples 50-73, SCN descriptions 97-120, ART samples
144-178 and 213-246 with the variant column) and 0x47360000 (the sounds,
RIFF WAV). At boot sub_7db66766 reads each head to RAM (the screen pictures'
entries at the pointer in 0xa0a6645c); a picture is read from flash by its
entry when it is drawn (`patch.py guide-pictures`, README). Data ends at 0x47980000 and the flash is
erased from there to at least 0x47BE0000.

The parameter table at 0xA0A4354C is `{u16 id, u16 count, u32 pointer}` per
tag, 1865 tags present, values around 0x60967xxx.

The READ log (0xA0A42C00, 20-byte entries `{name, flash, RAM, bytes, us}`)
holds 47 reads for a boot: 0x280000 bytes in 128 ms, so about 20 MB/s, and
1.9 s of flash reading in all.

The loader's hand-off block at 0x60000000 is flash areas as `{bytes, RAM,
flash, 0}`, primary then copy: +0x00 / +0x1C 0x800 at 0x400F0000 /
0x40110000 to 0xBFFFA000; +0x10 / +0x2C the 0x10000 Mode_Bank at 0x400E0000
/ 0x40100000 to 0xBFFEA000; +0x38 / +0x54 the 0x20000 Bank at 0x400A0000 /
0x400C0000 to 0xBFFCA000.

Timers (0x98900000) count down from the compare value: the firmware's
clock (0x7D996BAF) is 0x3FFFFFFF minus channel 9. On the running camera
channels 1-3 have compare 999 (1 ms), channel 9 compare 0x3FFFFFFF.

Mechanics controller 0x9BA00000 (IRQ 2, handler 0x7DA9087A, driver
0x7DA907xx-0x7DA91Dxx; `mec_ev.c`, `mec_timer.c` sit on it): status +0x08,
enables +0x0C. The shutter charge at live-view start waits on an analog
comparator there (set-up +0x13C: ADC scan channel 3 = driver channel 0x26,
5 samples, threshold 0x2EE or 0x200) and must take more than parameter
0x606BA2DC = 10 ms and less than the sequence's timer, or the take module
keeps damage 0x8809 / 0x8807. On a blank parameter bank none of this runs.

Wake-up: the power-on factor (table 0x7DBC12D4 by wake input: 0x0C, 0x100,
0x1506, 0x04, 0x400) is a key code, and the GUI's start (0x7DFEF8A7) turns
it into its wake-up issue: 0x0C the power lever (API_WUI_POWER_BUTTON),
0x400 USB, 0x1506 the card door, 0x04 (OK) "battery inserted", after which
it powers off again unless the fast start (P/A/S/M only) already has the
camera up.

Keys: the scanner's groups are at 0x7DBC1670 (`{key table, state, info}`).
Group 0 is the power controller's five inputs (table 0x7DBC12FC: 0x0C
lever, 0x100 TRIG1 = the shutter button's first stage, 0x1506 card door,
0x04 OK, 0x400 USB; level in bit 31 of 0x98E00058 + 4k, set = not active
except the lever, where clear = on). A change sets its bit in 0x98E00050
and raises IRQ 117 (handler 0x7D9DB941) for inputs whose control word has
bit 24, which the firmware sets for input 1 only. Group 1 is ten GPIO pins
(0x7DBC13AC, active low) for the keys at 0x7DBC1360: pin 0x3D key 0x101
(TRIG2, the second stage), 0x0E 0x1215, 0x14 0x121C (the lens mount switch:
high with a lens on), 0x17 0x120A, 0x18 0x1209, 0x19 0x0B, 0x1A 0x87
(playback), 0x1D 0x2302, 0x3F 0x2402, 0x13 0x500 (AV cable). Scanned keys
go through key_appevent_queue (0x7DA8C200), which keeps TRIG1's state in
0x606B827A, and on to the app queue (0x7D9B12AF).

Shooting, as far as traced: the GUI's half-press handler only acts in the
magnified views; `api_rec_Take_Ready` (0x7DB9D3A8) and
`api_rec_Take_Picture` (0x7DB9D712) are called from the framework layer
(0x7E0ADE3F, takePicture 0x7E08BECB). The take module's states are Idle,
RdyStart, RdyFcsRdy1-3, RdyTrig2Wait, StlRdy1-2, StlTake ... (names at
0x7DBDA660); the shell's `take dbginfo` prints the state and command
history, `take exec COM` runs a command. Live view's stream is the movie
recorder's on cpu2 (tasks at 0x7DE7xxxx); its start waits on cpu2 flag
0x2007 (0x7DE6A7EF), set by step 0x20 of the sequence run through
0x7DE692CB. IRQ 97 (0x7DDEDD70) is the JPEG codec's stream side at
0x99900000: code in 0x99901008 (1 = done), bytes in 0x99901020 / 24.

A still, step by step (P, no lens, followed in em10emu, 2026-12-24; the
hardware side is what the drivers expect, not measured on a camera):

- The take module's state table is at 0x7DBDA7C0, 20 bytes a state {name, entry
  function, events, internal events, next}; `take dbginfo`'s history shows them
  as `@state`, `eN` and `iN`. A still is Idle, RdyStart, RdyFcsRdy1/2,
  RdyTrig2Wait, RdyFcsTake, Standby, StlRdy1/2, StlTake, StlEnd1/2 and back.
  StlTake leaves when the flags at 0x606C64E8 are all clear.
- The camera driver's phases (READY, TAKE, MIRROR_DOWN; cam_still_func.c) each
  wait for a set of event bits; `cam dbginfo` prints request, post and remain,
  and `cam dbgmon print` the order they came in. First place to look when a shot
  hangs.
- Shutter: the magnets close it (0x7DA911E1, lengths in 1/12 us), the position
  switch GPIO 0xA4 has to read 1 (error 0x8905), the exposure is one drive with
  two steps up to 60 ms and a count of 20 ms cycles above, then the X contact
  latch 0x9B900028 has to be set (0x8903), and the motor charges it open again
  (switch 0, 0x880A). An exposure with noise reduction repeats all of it with a
  magnet pattern of 0, so nothing opens.
- Read-out: unit 0x9B400000 takes the address (+0x208) and the row length
  (+0x20C, 0x74 x 64 = 7424 bytes) over at the frame start. With noise
  reduction the light frame goes to 0xA2537800, the dark one to 0xA3DCC800 and
  an image job writes the difference to 0xA0CA2800; without it the frame goes
  there directly.
- Develop and code: jobs from that frame, each with the parameter input in
  `emu/img.c`. The full-size one feeds the codec, which first only measures
  (command 0x20) and then codes with other quantizer steps until the size is near
  the target. Its tables at 0x99901C00 / 1C80 are the base tables 0x7DF35920 /
  0x7DF35960 x N / 256, in file order; the camera's own pictures fit that for
  the picture (N 6), its thumbnail (44) and its preview (58).
- cpu2 has to answer first: message 0x38 to the live-view recorder (queue
  0x2001) stops it, and the rec module only starts once it has.
- Timer 14 of the GPIO block (+0xB8, IRQ 29) times the shutter's reset.

Playback's image path, as the registers show it: the file's 1920x1440
preview is read to RAM and decoded by the image processor's JPEG modules
(group 0x100E00, start 0x300000 in 0x9E000058; stream through the DMA
channel at +0x2700, picture out through +0x2580) into Y0 Cb Y1 Cr, then a
job (source descriptor at parameter +0x14, destination at +0x114) resizes
it into the display buffer, which transfer unit A has filled with luma
0x17 first. The display controller's picture plane is its +0x038. A 320x240
8-bit luma copy (format 0x304) goes to face detection.

Core speed: 2^20 passes of 64 more one-byte nops take 908 ms on cpu0 in the
rec task (best of five), 73.9 nops per microsecond, 13.5 ns each. em10emu
charges 3 ns per instruction.

## CPU and OS

- Three MN103/AM33-family cores (CPU0, CPU1, CPU2) — every core has its own
  `BOOT_CPUn`, `CPUCONN_CPUn`, `CPUCALL_CPUn`, `CONTEST_CPUn` tasks and
  `IMGPRO_MDL_CPUn`. Code checks `(0x8050)` to know which core it is on.
- Matsushita's µITRON 4.01 kernel, wrapped as `OlyQueueWrite/Read`,
  `OlyEventSet/Wait/Clear`, `OlySemaphoreSignal/Wait`, with a call-trace
  facility behind them. **`rtos.md` has all of it**: the version record, the
  `od` object dump on the shell, the object-id encoding (cpu << 12 | local),
  the static task tables, the name registries, the TCB and kernel-block
  layouts, the service-call entry points, and whether source exists (it does
  not). `tools/kernel.py` and `notes/rtos-objects.txt` are the inventory:
  144 + 46 + 16 configured tasks, 111/7/5 semaphores, 200/19/13 event flags,
  226/17/17 message buffers.
- Each core has a 0x18C-byte kernel block (0x7D9B0930, 0x7D9B0ABC,
  0x7D9B0C48; pointers at 0x8FF00004 + 4·cpu).
- Object names are a registry per class and core from 0x7D9F0B88 to
  0x7D9F6E00, `{char name[24]; u16 id}` per entry. Notable tasks:
  `CAM_MAIN`, `TAKE_*`,
  `REC_*`, `PLAY_*`, `LENS_*` (incl. `LENS_FIRM_UP`), `FIRMUP_CLI/SRV`,
  `SCPU_FIRMUP` (sub-CPU firmware update), `S_SHELL`, `U_SHELL`, `USFDBG`,
  `WIFI_MNGR`, `HTTPD_MAIN` + `HTTPD_SUB1..5`, `DNS_MAIN`,
  `WIFI_REMOCON_*`, `BT*`/`OBEX` (Bluetooth stack present, no radio on the
  E-M10), `EYEFI`, `PC_PTP`/`PC_USB*`/`PC_HOST_SCSI`, `HDMI*`/`HDMITOP_CEC`,
  `MVR_*` (movie recorder on CPU2), `AVM_*` (AV codec), `C3D_*` (3D/GPU),
  `FACE_*`, `ISEQ_*`, `TOUCHPANEL`, `PER_EYE_SENSOR`, `ZOOM` (EZ lens).
- GPU: Digital Media Professionals (DMP) core — OpenGL ES 1.x + OpenVG with
  `…DMP` extensions (`vgDrawSubImageDMP`, `glBlendColorDMP`), same vendor as
  the 3DS GPU. Used for the GUI (`C3D_*` tasks).

## Sub-CPU ("Alex")

The H8S/2600 program at 0x7E9A0000 is linked at 0x400 and has no kernel and
no strings: reset sets the stack to 0x18000, masks interrupts, calls three
init routines and sleeps; the work is in some 30 interrupt handlers (vector
table at image +0x12F30, reset vector 0x400).

## Debug shells

### UART shell (`S_SHELL`), always running

Loop at 0x7D9C9817: prompt `:-) `, line input via 0x7D9C9797 from the UART
selected by (0x8FF0007C) (0 → 0x9870xxxx, 1 → 0x9840xxxx). Reaching it needs
the console UART pads on the main board (camera has to be opened).

Top-level commands, table at 0x7DBBECE8 ({name, handler}, 59 entries):
`shell echo help lens aud cam bas pwr bc take stbd per tm res app usb prm
flash rec file sc exp dbg ui mec fcs dbgall sdet movp osd mdet face play bt
obex acp mddyna disp tpc sdk efct buff api c3d sync usr damage spc mcon wifi
qr olis mvr pos avm iseq img md_sve digizoom`. A second copy at 0x7DBBFA80
serves `U_SHELL` ("Usr commands:"). Each handler has its own sub-command
table (e.g. `lens` → `aperture …`, `bas_debug`, `take`, `stbd`). Dispatch:
0x7DA84EB8 (`strcmp` = 0x7DA836F1, `printf` = 0x7D996E85).

### USF debugging shell

"USF debugging shell Version 1.10, Copyright (c) 2004-2005 OLYMPUS" with
`usf cont <count> <interval>` — a scripted command runner on top of the shell.

### Wi-Fi telnet shell (`WIFI SHELL`, TCP port 23)

0x7E712F65: on CPU1, `socket(AF_INET, SOCK_STREAM)`, bind port 23, listen,
then two worker threads (0x7E712B42 rx, 0x7E712DA0 tx) bridging the socket to
the shell (`config.echo`, `rxd/txd` buffers). Commands `init start info auto`
(0x7E7131B4). Start routine 0x7E712E61 starts the Wi-Fi manager (0x7E707651)
with `api_network_Get_In_Wlan_SSID/Password`, as the phone connection does: the
camera's own access point, not a stored network. In em10emu it
prints `ssid : E-M10-P-00000001` and an eight-digit `pass`; not seen on a camera.

**Autostart at boot**: user-start phase 3 (0x7DA87E6D) calls 0x7DA88235,
which reads debug parameter `0xF971` (1 byte, tag 0xF97) from the parameter
store; non-zero → start the Wi-Fi shell on port 23. `PARAMDT/CP??????.CSV` on
the card (importer 0x7DE87A33) sets it for that start: `Wifi shell,0xF971,1,1`.
In em10emu the import writes no flash.

### Parameter store (`prm`)

Getter 0x7D9D36C4(id, …): `tag = id >> 4` indexes 8-byte entries at
0xA0A4354C (overlay table at 0xA0A4B54C when (0xA0A43548) ≠ 0); low nibble of
id = size (1/2/4) | 8 for signed. Missing tags print
`DBG_PRM_INDEX_TAG_NOT_EXIST`. Used for adjustment data (e.g.
`PRM_WIFI_CHANNEL`), debug switches, and per-unit calibration.

### Factory files on the card

`C:\WFDP0001.BIN`, `C:\WFCL0%03d.BIN` (Wi-Fi RF test per channel, gated by
`PRM_WIFI_CHANNEL`), `C:\gpstest.txt`, `C:\TEST0000.RAW`, `C:\A-Z1x.ycc`,
`TESTFILE.BIN`, a large FAT self-test suite (`C:\AAAAAAAA\…`), FlashAir
`C:\SD_WLAN\CONFIG`.
