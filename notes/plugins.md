# Homebrew plugins

`patch.py plugins` (needs `homebrew-menu`) adds a loader that runs plugins
from the SD card. `plugins/` holds the loader, the SDK and the plugins; its
Makefile builds them with the cross GCC in `xbin/` (GCC 14.3, `mn10300-elf`).

## On the card

```
C:\PLUGINS\*.EMP          the plugins
C:\PLUGINS\SETTINGS.TXT   written by the loader: "PARTCOL Color=Red", "PARTCOL=On"
C:\PLUGINS\PLUGINS.LOG    written by the loader: what loaded, plugin messages
C:\PLUGINS\STARTING.TXT   written by the loader: the plugin whose em_main is running
```

Since adabit55 the loader finds the plugins itself (up to adabit54 it read a
list, LOAD.TXT, which it no longer looks at). `scan` walks `C:\PLUGINS\*` with
the firmware's findfirst (0x7DE9E823), findnext (0x7DE9E8BE) and findclose
(0x7DE9E921), called from FILEFGND, where they go straight to the FAT layer.
Hidden files, folders and names that start with a dot are skipped, the rest is
sorted by name. findfirst lists long file names but fopen only opens 8.3 ones, so
a plugin with a long name gets a card that says to rename it. Up to 32 files get
a card and up to 16 of them load.

For each file the loader reads the first seven sectors, which hold the header and
`struct em_info`, and decides there: not a plugin, a second file with the same id,
other firmware, an API above its own, left off after a crash, switched off. Only
then does it read the rest, check the size and the CRC-32, rebase and start it.
The em_info of a plugin that did not load is kept at the top of the arena for its
card, 3552 bytes each.

STARTING.TXT is the crash guard. The loader writes the file's name there before
em_main and blanks it after the last plugin. A name in it at power-on is a plugin
the camera did not survive: it is left off, SETTINGS.TXT gets `NAME=Crashed`, and
the page can switch it on again. The file is always 64 bytes, because a rewrite at
the same size reaches the card at once while a new file is lost with the hang
(sysdump.c relies on the same thing), so the download puts a blank one on the
card. Seen working in em10emu on the firmware's own FAT layer, not yet on a
camera.

fopen "wb" does not shorten a file, so SETTINGS.TXT and PLUGINS.LOG are padded
with blank lines to the length they had.

Setup > Homebrew is a launcher-style page the loader draws itself (since
adabit49, `plugins/loader/hbui.c`): a card per plugin on the left (logo, name,
the first setting's value, foam when it is not the first option, or the reason it
did not load) and a
Firmware card (build, plugin count, arena use, clip limit, pictures, the
capture-hook counts) last; the chosen card's panel on the right, with the
plugin's description and its settings; key hints at the bottom. In the list
Up/Down choose (wrapping) and OK opens the plugin's settings; there Up/Down
choose a setting, Left/Right step its value and MENU goes back to the list. The
first row, Load at start, switches the plugin on or off from the next power-on;
OK lands on the row below it. When two active plugins list the same part of the
image processor under `uses`, both cards say Clash.
MENU in the list leaves the page (since adabit50; adabit49 used Right/OK to
open, OK to go back and Left to leave). OK and MENU do not come through the
Setup key table: the page's list class installs its own other-key handler
(0x7E2D1D76, stored at obj+0x44 by sub_7E2D1476 after the table is copied
in), so `patch.py plugins` points that store at `_key_other`. Closing the page
after a change makes one file request (is_dir), which wakes FILEFGND to
write SETTINGS.TXT; the log goes out at FILEFGND's next request.

How it draws: the GUI double-buffers the upper OSD layer (canvases
`{address, layer, size, 0}` at 0x6077332C, 0xBD65DA00 and 0xBD6E0E00): it
draws a frame into one, calls sub_7E226D52 (d0 0: show canvas[(u8)0x60452FB4],
nonzero the other), the display controller switches +0x04C at the next
vsync, and the GUI then copies the frame's dirty rectangle into the other
canvas. `_tr_flip` hooks sub_7E226D52's entry; while the page is open
`hb_flip` paints the whole 720x480 screen into the canvas about to be shown
(about 2.7 M instructions, 8 ms in em10emu), over whatever the stock widgets
drew. Colours are looked up per paint as the nearest opaque entry below 127
of the screen's live palette (shadow at 0x7E76515C, layer 2), so the
adabit tokens land on palette 9's entries (base 16, overlay 12, hl_med 27,
text 22, iris 1, love 13, foam 97, rose 70; gold and pine have no close
entry). Glyphs (Space Mono, Fira Code), Material Symbols icons and squircle
corners are 2-bit coverage maps from `tools/hbui_assets.py`, blended through
the same lookup; they sit after the loader's data, in `.hbui` at the cached
view (the loader's text slot ends at 0x7DCB0000, where `picture-modes` starts).
A key the page uses changes a stock row's (covered) value before the data
update, so the GUI always redraws and flips. `emu/shot.py` follows the
controller's layer registers since then; before, it always showed canvas 0,
which after a flip is the half-synced one.

## Focus bracketing (FOCUSBKT.EMP, API 5)

After each finished picture the lens moves its focus on by Step motor
pulses, for stacking on a computer; `notes/focus.md` has the lens request
behind it. Settings: FcsBkt Off/Plus/Minus (the sign of the pulses), Step 5,
10, 20, 50, 100, 200, 500, Shots All, 5, 10, 15, 20, 30, 50, 99 (the
series' length: after its last picture the lens goes back by all the steps
and the next series starts). Lens in MF; Time Lapse makes the series
hands-off. The EMP's header asks for API 5, so the adabit44 fallback's
loader refuses it and loads the others. Emulator only so far.

## Flat colour (FLAT.EMP)

The colour half of the Flat Picture Mode (`notes/menu.md`; firmware side:
Muted with contrast, sharpness and saturation -2). While property 0x2A5 is
0x19, FlatCol -25% or -50% scales the outputs of the mode's two chroma
curves towards grey in the YC stage (`on_hw`), Menu leaves the firmware's.
Luma is not touched: the tone curve is not in that register image. Without
the plugin on the card Flat is the firmware side alone. Emulator only: a
whole shot in em10emu with FlatCol -50% has 0.50 of the plain shot's chroma and
the same luma (`shoottest.py`).

## Raw monochrome (RAWMONO.EMP)

The picture is rebuilt from the raw frame, one photosite per pixel and no
demosaicing (API 2 `on_raw`), the way a sensor without a colour filter would
see it. The four Bayer phases are scaled to the same mean (gray world), so
neutral surfaces come out flat and saturated ones keep the colour filter's
checkerboard; black level and bit alignment are estimated from samples, and
an exposure scale is searched so the gamma-encoded mean matches the
camera's own developed picture (metering and compensation still apply).
Settings: RawMono Off/On, Tone Low/Normal/High. The raw frame is 16-bit words
(the full-size buffer is registered as 4640 × 3472 × 2 bytes at 0xA0CA2800,
format 0x107 = 12 bits; Src_Bayer 0x7DE4506F via the wrapper 0x7DE44E9E);
whether the 12 bits sit low or high in the word is detected per picture.
The camera's distortion correction applies to its developed picture only,
so RAWMONO pictures are uncorrected.

## Film looks (FILMSIM.EMP)

Look: Off, Chrome (muted, cool shadows), Gold (warm, rich, soft), Bleach
(little colour, hard), Cross (cyan shadows, yellow highlights), Teal (teal
shadows, orange highlights), Faded (lifted blacks, matte); Grain: Off, Fine,
Medium, Strong (deterministic, strongest in the midtones). Same fast path
as PARTCOL: a chroma table, a tone curve, and a split-toning shift by luma.

## Partial colour (PARTCOL.EMP)

A colour-splash picture: crisp black and white that keeps one colour, strong
and pure. Only areas that are clearly that colour stay in colour (a pale
tint of the same hue goes grey, so skin and faint wall casts drop out for
Orange or Yellow, while strongly orange wood stays), the kept colour is made
more vivid, and the rest gets a punchy tone curve. Applied to every JPEG
while Color is not Off (RAW is untouched, and so is live view: the effect
shows only on the picture).

| setting | values |
|---|---|
| Color | Off, Red, Orange, Yellow, Green, Cyan, Blue, Purple, Magenta |
| Range | Narrow (±16° of hue, chroma 36-58), Normal (±24°, 26-46), Wide (±40°, 14-30); 10° hue feather, the chroma figures are where a pixel starts and finishes counting as coloured |
| Vivid | Off, Normal (chroma ×1.5, hue pulled 25% onto the colour), High (×2, 56%); soft knee above chroma 80 |
| Filter | None, Yellow, Orange, Red, Green (monotone colour filters) |
| Tone | Low, Normal, High (S-curve on the monochrome part) |

One table lookup per pixel pair: a 64 Ki-entry table indexed by
`Cb << 8 | Cr` holds the kept fraction, the output chroma and the filter's
luma offset in the pixel word's byte positions. The table is rebuilt in the
capture task when a setting changes. Pairs are `Y0 Cb Y1 Cr`, confirmed on
the camera (Red keeps the reds).
Tuned on the laptop with the same C (plugins/test/ref.c) on real shots
before going to the camera.

## Keystone (KEYSTONE.EMP, API 8, emulator only)

Straightens a building the camera was tilted up at. Vertical and Horizontal, -30%
to 30%, say how much narrower the far edge is (+ is the top or the right side).
Each is two passes over the picture, one along each axis, so perspective's squash
is undone as well as its lean. The corners are cropped, nothing is black.

It works in place, because a second 32 MB picture fits nowhere: every pass only
enlarges, so walking in from the edges towards its fixed point never reads what
was already written. Only luma is interpolated, color is the nearest pair's. A warp
must not run twice, so each part marks itself in `begun`.

## Film negatives (NEGATIVE.EMP, API 8, emulator only)

Turns a photographed negative into a positive. Film Off, Color or B&W; Contrast;
Brightness -5 to 5; Measure Each or Hold (Hold keeps the last picture's
measurement, for a roll that matches). It samples about 4000 pixels of the middle
80%, takes the clear and the dense end of each of R, G and B with 1 in 256 left out,
undoes the density between them (value^-1.5) and searches a gamma that puts the mean
at 112. Each channel's table holds its share of Y, Cb and Cr packed in one word, so a
pixel is three lookups and two additions and no multiply.

The JPEG's blue channel is close to 0 through an orange base, and what is clipped
there gives the whites a violet cast. White balance on the clear film base first, and
use Muted or Natural. The film has to fill the middle of the frame: the holder and
bare light count as film.

## Raw exposure (RAWEXPO.EMP, API 8, emulator only)

Draws on the JPEG how the raw file is exposed, for RAW+JPEG. A histogram of the
photosites in stops below clipping (10 stops, 4 bars each), ROOM (stops until the
brightest 1 in 1000 of the first color to get there clips), CLIP (percent clipped of
the worst color) and stripes over 16 x 16 squares that hold a clipped photosite.
`on_raw` reads 2 rows of every 8 and checks all of their photosites for clipping,
while the histogram and ROOM get 2 in 10 of them; `on_ycc` draws. Black 256 and
clipping 4080 are taken as fixed: 4080 is RawTherapee's figure for the E-M10, and
neither has been measured on this one. ISO 100 (LOW) may clip elsewhere. KEYSTONE
runs before it and moves the picture, so the stripes are off when both are on.

## What the three cost

Per picture, on top of the forced route and saving (about 8 s). Estimates, not
measured on a camera: a 4608 x 3456 picture at the camera's buffer addresses in
em10emu with a counter on the plugin's instructions, multiplies and uncached
accesses, multiplies at 270 ns, uncached at 1.2 us, and 19 to 29 ns for everything
else per instruction, which is what the same count gives for PARTCOL (6.9 s) and
RAWMONO (3.2 s) from their times on the camera. Work split evenly over three cores.

| plugin | instructions | multiplies | estimate |
|---|---|---|---|
| KEYSTONE, one axis | 779 M | 24 M | 7 to 10 s |
| KEYSTONE, both | 1790 M | 58 M | 17 to 23 s |
| NEGATIVE Color | 648 M | 0.2 M | 4 to 6.5 s |
| NEGATIVE B&W | 146 M | 0.1 M | 1 to 1.5 s |
| RAWEXPO (one core), nothing clipped / a third clipped | 40 / 103 M | 0 / 1 M | 1 / 2.5 to 3.5 s |

## System dump (SYSDUMP.EMP)

Writes what the update BIN does not hold to C:\PLUGINS\. It starts switched off:
set Load at start to On, restart, pick a stage under SysDump on the Homebrew page and take one
picture; a stage runs once per power-on, in the rec task. Switch off before
taking the card out. `tools/sysdump.py DIR [-x OUT]` lists and splits the
record files.

| stage | files | what |
|---|---|---|
| Info | SD_INFO.TXT, SD_RAM.BIN | core speed (two nop sleds against the 1 MHz timer), each core's kernel block, the boot loader's hand-off block 0x60000000, on-chip RAM, the READ log 0xA0A42C00, the parameter tables 0xA0A43548 and the banks in RAM 0xBFFCA000-0xC0000000 |
| Boot | SD_BOOT.BIN | flash 0x40000000-0x40300000 (boot loader, parameter and mode banks), raw |
| Regs | SD_REGS.BIN | system control, timers, ADC, reset/wake, the three interrupt routing tables, GPIO, the core's own 0x8000 page |
| Fact | SD_Fnn.BIN | flash from 0x44600000 (after block 02) to 0x50000000, 15 s per picture, erased 64 KiB blocks left out |
| Rom | SD_ROM.BIN | 64 KiB read by the CPU at 0x40000000 |

Flash goes through the firmware's READ (0x7D992410: d0 0, a0 flash address,
a1 destination, d1 bytes, two stack words), which takes the flash semaphore
itself. It has no prologue entry, so the plugin does by hand what its
callers' `call READ,[d2,d3,a2,a3],40` does. Addresses below 0x40300000 are
volume 0 in 512-byte sectors, the rest the STL volume. Boot reads from
0x44A80000, 0x46560000 and 0x47360000, past the three blocks, so the factory
areas are in reach of the same call.

Regs and Rom read addresses nothing has read on a camera. C:\PLUGINS\SYSDUMP.TXT
(`B=ff S=00000000 F=44600000 N=00`, 33 bytes, put on the card beforehand)
names the block in hand before each read; a block that hung the camera is
skipped on the next run and its bit stays in S. F and N are where Fact
goes on.

In em10emu all five stages run from the Homebrew page (the self-test words),
on `EMU_SD` and on an `EMU_SDIMG` card: Fact started at 0x40300000 returns
block 00 byte for byte.

Test 26 on the camera (2026-10-11, adabit43, results in
`patched/card-test26/`): Info (7.7 s), Boot (3.5 s) and four Fact slices ran,
then Regs and Rom, every block read and none hung. After the fourth slice the camera hung, with that
slice, its picture and SYSDUMP.TXT (`B=ff F=47be0000 N=04`) all written, so
the hang came after the stage; cause unknown. What the dumps hold is in
`system.md` (Boot and flash). Fact moved about 1 MB/s while it was writing
to the card; the flash itself reads at 20 MB/s (READ log).

## Firmware facts the loader rests on

- CPU: MN1030/MN103S (AM32 core, `tools/olympus_cpu_isa_13250-040e.pdf`), not
  AM33: plugins build with `-mno-am33`, and `tools/isacheck.sh` fails any ELF
  whose base-ISA and AM33-2 disassemblies differ. em10emu models AM33-2 and
  would run AM33 code without complaint.
- ABI: the firmware passes integers in d0/d1 and pointers in a0/a1, returns
  pointers in a0; GCC passes the first two arguments in d0/d1 whatever their
  type. A `call f,[regs],imm` builds f's frame at the call site and f's `ret`
  tears it down, and `call` stores the return address at the caller's (sp).
  `plugins/loader/fw.S` repeats each callee's frame exactly as its firmware
  callers do.
- The three cores do not share caches; the firmware keeps shared globals at
  the uncached view (0xA0A7xxxx). The loader's data is linked at the uncached
  view of its own bytes, plugins' .data/.bss/alloc are relocated there, code
  and rodata run cached. The cache controller (0x8070) is only invalidated
  at boot.
- File calls: `sub_7DEA8CA1` routes them. In FILEFGND (task 18, CPU0) they
  run directly; from other CPU0 tasks they become a message to FILEFGND and
  the caller blocks; from CPU1/2 a cross-core message. adabit14 opened files
  from the Homebrew page's data callback (GUI task): on the camera, with a
  card in, the page froze and the watchdog reset it a few seconds later
  (em10emu, which answers file calls before that hand-off, never showed it).
  Since adabit15 every card access runs in FILEFGND itself, from a hook at
  the top of its message loop; the GUI and capture hooks only set flags.

| what | where |
|---|---|
| fopen(path a0, mode a1) / by media (d0 0 = card) | 0x7DE9D8BE / 0x7DE9E753 |
| fread / fwrite (buf a0, size d0, n d1, f a1) | 0x7DE9DA47 / 0x7DE9D941 |
| fclose(f a0); mkdir(path a0, d0); is_dir(path a0) | 0x7DE9D8C7; 0x7DE9DD0A; 0x7DE9E64E |
| FILEFGND message loop head | 0x7DE9A297 |
| rec_ImgPro_Bayer2Ycc / rec_ImgPro_Ycc2Jpeg (rec ctx a0) | 0x7DE40DFB / 0x7DE40EF9 |
| Ycc2Jpeg's source descriptor (ctx a0, out a1) | 0x7DE44E8E |
| Homebrew page: ctor, vtable slot 0 (close), data provider | 0x7E2873AF, 0x7E4D899C, 0x7E2DB3B7 |
| data 0x87 update (provider a0): refill + redraw | 0x7E2DB334 |
| Setup list controller key methods {Up, Down, Left, Right, dial, dial, other (d0 = event: 0x900C OK, 0x900E MENU)} | table 0x7DD14314 |
| the Homebrew list's own other-key handler, and where its init stores it | 0x7E2D1D76; 0x7E2D1487 |
| the GUI showing a frame of the upper layers (d0 0: canvas[0x60452FB4]); upper canvases | 0x7E226D52; 0x6077332C |
| lens_focus_post(request a0); the reply handler; pool alloc(d0) / free(a0) | 0x7DAC0AB2; 0x7DAC0B10; 0x7DAC29B7 / 0x7DAC2A86 |
| HTTP CGI dispatcher; its default handler immediate | 0x7E6F98B9; 0x7E6F98C4 |

The source descriptor (IMGPRO_CTRL_SRC) is `{pAddress, pAddressC, u16
DataFormat, MemHw, UseHw, UseVw, AreaHw, AreaVw, OffsetH, OffsetV, CenterH,
CenterV}`; format 0x302 is one interleaved 4:2:2 plane with
pitch 2·MemHw (black fill is Y 0x0B, C 0x80 0x80).

Memory: the loader is in the block 00 padding 0x7DC9D803–0x7DD00000 (text at
0x7DCA0000, data at 0x7DCC0000, menu-bg-paint's stub at 0x7DCBFE00), plugins
in the padding 0x7E5FA803–0x7E6A0000 (arena 0x7E600000–0x7E6A0000). No code
refers to either range and em10emu sees no writes to them through boot, live
view and the menus. The padding at the end of block 00 is not free:
0xBEA60000 is a firmware buffer.

## Format and SDK

`plugins/sdk/em10.h` is the interface (API 8; the loader takes plugins of
every earlier API); `em_main(api, self)` fills `self` (settings, `on_ycc`, and
`on_raw` for the raw frame). Every plugin's `on_raw` runs before any `on_ycc`,
since a raw plugin rebuilds the picture and the files load by name. A newer
callback is set only when `api->version` has it, because an older loader's struct
ends before it.

`plugins/sdk/emp.py PLUGIN.elf plugin.toml OUT.EMP` packs an ELF linked with
`plugins/sdk/plugin.ld` and `ld -q` into EMP1: header, text (code + rodata,
linked at 0), data (linked at 0x10000000), and one u32 per absolute word to
rebase. It refuses relocations it cannot rebase. The first 3552 bytes of text are
`struct em_info`: the CRC-32 of the file, the id, name, version, author,
description, up to four firmware names ("E-M10 1.4"), the parts of the camera it
uses, and the logo at 46 and 60 pixels in 15 colors. The header's last word is that
size, or 0 in a plugin from before API 8, which still loads and shows its file name
or `title` and `icon`. Loaders before API 8 ignored that word, so a new EMP that
asks for API 7 or less loads there too.

API 8 also has number settings (`EM_RANGE`: count 0, and the value is a step
between a minimum and a maximum) and `on_setting(row)`, called for each row when
the saved values are in and then at each change.

## The Immich uploader (in progress)

The largest plugin carries a TLS stack and uploads every new picture on the
card to an Immich server over the camera's Wi-Fi, from its own task. The camera
associates with an access point now, but no upload has finished end to end yet,
so this one is held back from the release and lives on the private tree until it
works. The Wi-Fi station-join research behind it is real and written up — if you
want to pick it up, say so on the wiki.

## Testing

`python3 plugins/test/loadtest.py` is the loader's own work, a dozen cards at the
same time: the default set, all eight on, damaged and foreign files, switching off
and on across restarts, a plugin that hangs, number settings, clashes, 40 files,
plugins from before API 8 and an empty folder, with two of them on a FAT image
through the firmware's own SD driver. `emurun.py` picks the build and stops if the
unpacked blocks em10emu runs do not have the loader from `plugins/build` in them.

`python3 plugins/test/hwtest.py` runs HWCOL, HWKEY and FLAT: self-test command 4
calls the loader's YC stage hook on a register image in RAM, and what the plugin
leaves there has to match the host build. SYSDUMP's Info, Boot and Rom stages run
there too.

`python3 plugins/test/selftest.py [--plugin NAME] [photo] [Setting=Option …]`
boots the build in em10emu, loads a 384×288 picture (and for
raw plugins a 12-bit RGGB raw frame made from it) into RAM, has the loader
run the plugin on it from the Homebrew page, and compares the result with the
same plugin built for the host: they must match byte for byte (out/emu.png,
out/ref.png). With `EMU_SDIMG` the whole path runs on the firmware's own SD
driver and FAT layer: loading from FILEFGND, the Homebrew page, SETTINGS.TXT
and PLUGINS.LOG (`mcopy`/`mtype` reach the image).

`python3 plugins/test/shoottest.py [--photo PICTURE] [shot…]` takes whole
pictures (about 45 s for all seven): a full press in P, a raw frame from
`tools/rawframe.py` as the sensor, and the 4608x3456 JPEG the firmware writes to
a FAT card. FILMSIM and RAWMONO go down the forced route, through the loader's
hooks on rec_ImgPro_Bayer2Ycc and Ycc2Jpeg, and are compared with their host
builds run on the plain shot (RAWMONO: no difference; FILMSIM: 0.27 of 255 on
average, the plain shot's own JPEG loss). FLAT and HWCOL go down the one-pass
route through `on_hw`. There is also a shot in iAUTO and one with the simulated
lens. How em10emu develops a raw frame is a stand-in (emu/README.md, "Taking a
picture"), so this tests a plugin in a capture, not the look on the camera, and
the times in PLUGINS.LOG are the emulator's.

`python3 plugins/test/hooktest.py [focus] [flat]` runs the API 5 paths the
same way: the loader's self-test words stand in for a finished picture, for
`focus_step` and for the HTTP server's call into the CGI hook, FILEFGND
carries them out when the Homebrew page closes, and the script checks the
moves handed to the lens task, its answers, and the adjustments stored when
Flat is chosen.

`python3 tools/ci.py build` and `python3 tools/ci.py test [boot] [loader] [callbacks] [shots]`
do all of the above on a build made from scratch: the stock 1.4 file (from
`orig/`, or `ci.py fetch`), unpacked without wine by `tools/blocks.py`, patched
with `load-padding homebrew-menu plugins picture-modes` and theme.py's colors.
Everything is copied to `--work DIR` first (`build/ci`), so nothing in the
checkout changes. `boot` also loads every plugin by itself and compares the
Homebrew page with the pictures in `tools/ci-ref/`, pixel for pixel; after a
change that is meant to show, `ci.py test boot --update` replaces them. The stock
firmware's menu is only kept as a hash. em10emu runs are deterministic: the same
build, keys and card give the same core file, whatever the compiler's
optimization level. Two runs must not share an `EMU_SD` folder, since both write
to it. `.github/workflows/firmware.yml` runs the four groups on every push.

Builds and what happened on the camera:

| build | content | camera |
|---|---|---|
| adabit14 | first loader | Homebrew page froze, watchdog reset |
| adabit15 | card access in FILEFGND | not flashed |
| adabit16 | 15 + menu-bg-paint stub | boot loop, card in or out |
| adabit17 | 13 + menu-bg-paint stub | would crash on MENU |
| adabit18 | 17 + load-padding | boots, menus look right (2026-10-07) |
| adabit19 | 18 + loader (PARTCOL) | not flashed; superseded |
| adabit20 | 18 + loader API 2 (RAWMONO, PARTCOL, FILMSIM) | boots without plugins; with them on the card, does not boot (misaligned relocation writes) |
| adabit21 | 20 + byte-wise relocation | boots, loads 3 plugins (2026-10-07); pictures unchanged in ART and P |
| adabit22 | 21 + capture diagnostics (rec trace hook, counts on the page) | P shot: 0/0/0, trace shows the one-pass route; e-Portrait with a face: 1/1/1, PARTCOL applied |
| adabit23 | 22 + API 3, ordinary stills forced onto the e-Portrait route while a plugin is active | works (2026-10-07): Natural, PARTCOL Red -> 1/1/1, monochrome but the reds; Off -> stays 1/1/1, normal picture. In e-Portrait itself plugins apply only when a face is found |
| adabit24 | 23 + plugins run through the data cache (firmware flush sub_7D9DBDFA around them), per-plugin timing (timer ch 9 at 0x98900074, counts down at 1 MHz), raw descriptor log + RAWDUMP.BIN | works; RAWMONO 21.7 s (wrong layout), PARTCOL (256 KiB table) 6.9 s, about 8 s more for the e-Portrait route and saving |
| adabit25 | 24 + loader reads raw format 0x107 as packed 12-bit (API 3 `em_raw.packing`) | works: RAWMONO correct (11.8 s), PARTCOL arithmetic version correct but 16.5 s |
| adabit26 | 25 + one-shot benchmark on the first full-size picture | works; numbers below |
| adabit27 | 26 + `on_hw` hook on the YC stage's chroma registers, HWKEY test plugin | works: the colour key answers in live view and stills |
| adabit28 | 27 + up to 6 plugins, log per register image | HWCOL was never switched on (the CPU PARTCOL's Color was set instead); the log shows six or more register images |
| adabit29 | 28 + `on_hw(yc, fw_chroma)`: the loader rebuilds the firmware's curve words each call | test 11, in `patched/card-test11/`: stateless HWCOL (settings Color, Range, Vivid), PARTCOL no longer in LOAD.TXT |
| adabit30-31 | 29 + HWCOL test list, register values after the plugins and the build name in the log | live view answers modes 4 and 12 only |
| adabit32 | 31 + shot count for `on_hw`, per-picture log, HWCOL Test=Sweep | the sweep mapped the mode register; HWCOL at mode 7 |
| adabit33 | 32 + `picture-modes`: Splash Red..Pink in the Picture Mode list, loader publishes property 0x2A5 (API `picture_extra`) | test 15: entries in the MENU list; control panel and live control showed no name |
| adabit34 | 33 + Splash names in the control panel (new string ids 0x957.. in every language) and the live-control strip | emulator only |
| adabit35 | 34 + the shooting menu's Picture Mode row icon (table 0x7E5B1FF4) | emulator: all 29 list entries select and store the right record; test 16 |
| adabit36 | 35 + Raw Mono entry, Right opens the base mode's adjustments, control panel sharpness/contrast cells, base mode's adjustments applied | emulator: 30 entries, panels, pages, properties 7/8; test 17 |
| adabit37 | 36 + REGDUMP.BIN from the sub_7DDDB361 dispatcher | test 18: no job seen there; Raw Mono entry works (RAWMONO 8.6 s) |
| adabit38 | 37 + REGDUMP.BIN from sub_7DDE0D09, the end of every job type | test 19: live view job 0x02000029 and the still's one Bayer to YC job 0x0200001a |
| adabit39 | 38 + enable-bit sweep (SWEEP.TXT), one cleared bit per picture | test 20: 63 pictures in P/Natural, nothing cleared: no job of code 0x0200001a (test 19's picture was SCN, Vivid); log full at picture 36 |
| adabit40 | 39 + sweep picks the job by source width (>= 0x1000), bits counted from the job, job codes and widths logged per picture | test 21: P has two full-size jobs per picture, code 0x2 (as live view); pictures 1-3 (the three lowest bits of +0x0) saved nothing and needed a restart |
| adabit41 | 40 + REGDUMP.BIN holds the first picture's full-size jobs before and after the job end; the sweep starts at +0x38 and leaves +0x0 for last | test 22: the control picture (nothing cleared) shut the camera off, no file |
| adabit42 | 41 + sweep pictures take the forced (e-Portrait) route | test 23: control fine; +0x38 bit 0x1 shut the camera off; +0x38 bit 0x4 gave a stripe test pattern instead of the scene |
| (adabit42) | sweep continued, k = 3..15 | test 24: +0x38 bits 0x8, 0x10 stripes like 0x4; bit 0x20 and k = 7..12, 14 shut the camera off; k = 13 and 15 (+0x3C bits) looked normal; k = 6 never ran |
| adabit43 | 42 + API 4 `parallel` (cpu1/cpu2 idle-loop hooks), RAWMONO in 16-row bands on all cores; the register dump only with SWEEP.TXT | emulator: RAWMONO byte-identical with 8 of 18 bands on the other cores; test 25 (2026-10-08): boots, Natural picture normal, Raw Mono picture correct with no seams, RAWMONO 3.2 s (was 8.6-11.8 s), 169 of 216 bands on the other cores |
| adabit44 | 43 + web-ui (README) | test 27 (2026-10-11): the pages work |
| adabit45 | 44 + API 5: `focus_step` and `on_shot` (FOCUSBKT), the `exec_focus.cgi` hook, the Flat Picture Mode (FLAT), the current adjustments in the log on a mode change | emulator: hooktest.py focus and flat pass, the three self-tests byte-identical, a Splash entry still stores Natural's adjustments; not flashed (test 28 staged in `patched/card-test28`) |
| adabit46 | 45 + chrome.py (flat squircle chrome in the theme's token slots), lime "selected" to iris, guide-pictures (README) | camera (test 29, 2026-10-14): the slots at 128+ show as the entries 128 below (the upper layer is 7-bit): pale iris panel tiles, white cursor bars, rose rings |
| adabit47 | 46 with chrome.py painting in each screen's palette below 128, no token slots | emulator with the 7-bit index: menus, cursors, popups, erase, Super Control Panel, SCN and ART guides; camera (test 30, 2026-10-14): menus and panel right; ART guides fringed (lavender halo round the prints) |
| adabit48 | 47 with guides.py growing the backdrop through the prints' shadows and edges, artsub cut at x 182 | camera (test 31, 2026-10-14): ART guides clean, menus and panel right; on the camera |
| adabit49 | 48 + the Homebrew page drawn by the loader (hbui.c: plugin list, panels, settings with Left/Right, failed plugins, Firmware card), Left and OK hooked on the page, API 6 (`title`, `desc`, `icon`) | emulator: every state, settings saved on leaving, four self-tests byte-identical, hooktest passes; camera (test 32, 2026-10-14): works |
| adabit50 | 49 with MENU to go back and leave, OK only to open a plugin's settings (the list's own other-key handler hooked) | emulator: every key path, settings saved, self-tests and hooktest pass; camera (test 33, 2026-10-14): works; on the camera |
| adabit55 | 53's blocks with a new loader and nothing else changed (`tools/swaploader.py`: two bytes outside the loader's slots differ, the addresses of two page strings). API 8: plugins found on the card, em_info, on/off, crash guard, checksums, 16 plugins | emulator: loadtest, selftest, hwtest and hooktest pass; not flashed |
| adabit56 | 55 with one fix in the loader: `fw_call` lowers the stack before it stores registers under it, so an interrupt can't overwrite them (34 bytes differ, the build name among them) | emulator: loadtest, selftest, hwtest, hooktest and shoottest pass; not flashed |

All three failures had one cause: c_start copies block 00 into RAM section by
section (table at 0x7D9988E8, `{end, start, flash, dst}`) and skips the
padding between sections, so the loader at 0x7DCA0000 and the stub at
0x7DCBFE00 were never in RAM and every jump there ran leftover memory. The
emulator used to load the whole block up front, which hid it; it now loads
memory the way the camera does and reproduces all three (adabit16 runs noise
at 0x7DCA0076 right after Usr0). `patch.py load-padding` ends the first
section at 0x7DD00000 instead of 0x7DC9D800, so the padding is copied too;
`menu-bg-paint` and `plugins` pull it in. The file calls from the GUI task
were not the problem after all; the loader still keeps card access in
FILEFGND. The plugin arena 0x7E600000-0x7E6A0000 sits in another unloaded
gap, which is fine for memory the loader fills at run time.

adabit20 with plugins on the card: most rebased words in an EMP are 32-bit
immediates inside instructions, at any byte offset, and `load_one` patched
them with word loads and stores. The MN103S requires words on a multiple of
4 (ISA manual, data types), so the camera died in the relocation pass before
it wrote PLUGINS.LOG. em10emu did the access byte for byte and never showed
it; it now reports every misaligned CPU data access (`EMU_MISALIGN=stop` ends
the run), and the stock firmware makes none. The loader reads and writes
those words byte by byte, emp.py pads data to 4 so the relocation table is
aligned, and `rec_on_jpeg` skips the plugins with a log line if the YCC
buffer or pitch is not word aligned.

adabit21 on the camera: Homebrew says 3 ok, but neither PARTCOL (Orange)
nor RAWMONO changed a picture, in ART (Pin Hole) or P, and nothing reached
PLUGINS.LOG. A log line from the capture hooks is only written at FILEFGND's
next request, so an empty log does not prove the hooks never ran. adabit22
records what the capture path does: a hook on the rec module's trace call
(sub_7DE3E19C, called with its own name by 82 rec_* functions) logs each
distinct name with its core and count, the develop/JPEG hooks record what
they saw, the Homebrew page shows `3 D/J/R` (develop hooks, JPEG hooks,
plugin runs), and closing the page logs the counts since the last close and
wakes FILEFGND to write PLUGINS.LOG. Normal stills should go through the
rec_make_image task (task 0x34, entry rec_make_image_pre): codes 0x1003,
0x1006 and 0x100D develop with Bayer2Ycc, the codes outside 0x1001-0x100D
run rec_jpeg_exec -> Ycc2Jpeg; iseq_ps_* is Photo Story.
The firmware's fopen "wb" does not truncate: a shorter SETTINGS.TXT keeps
the old file's tail (harmless, the reader ignores the extra line).

What adabit22 showed on the camera: an ordinary still (P, picture mode
Portrait) runs rec_make_image_exec -> rec_jpeg_exec -> rec_jpeg_make_image,
one image-processor job from the Bayer source (rec_ImgProCtrl_Src_Bayer) to
the JPEG, rec view and thumbnail (Dst_Prim, Dst_Playpic, Dst_Thum): no
YCbCr image exists in RAM and neither Bayer2Ycc nor Ycc2Jpeg runs, so the
API 1/2 hooks never fired. rec_jpeg_exec sends a picture to
rec_ePortrait_make_image instead when sub_7DE46534(ctx) says so (message
0x1001 with picture mode ctx->b0+0x46D3 = 8, i.e. e-Portrait, and +0x46BC !=
0x43; or 0x1008/0x1009/0x2005; never with ctx+0xD3 = 1). That route
allocates a YCbCr buffer (ctx+0xCC, 0x3D5B851 bytes) and a small one for
face detection (ctx+0xC8), runs Bayer2Ycc, face detection, and only if it
found a face skin correction and Ycc2Jpeg from ctx+0xCC; with no face it sets
ctx+0xD3 = 1 and falls back to rec_jpeg_make_image. In e-Portrait with a
face the hooks fired (page 3 1/1/1, YCC 4608x3456 format 0x302 at
0xA6EF6840) and PARTCOL Orange made the picture monochrome but for orange
hues. adabit23 (API 3) forces that route for message 0x1001 while any
plugin is active (`active()`, or settings[0] not the first option), reports
one face without detecting and skips skin correction for those pictures;
a picture the user shoots in e-Portrait keeps its faces and smoothing.

RAWMONO on adabit23 (PA070197): the picture came out as the scene repeated
about 4.5 times across and squashed, with an 8-pixel pattern whose every 8th
value is 0: the raw frame is not one 16-bit word per photosite as assumed
(packed or otherwise laid out differently). adabit24 logs the descriptor and
saves 16 KiB from the start and 32 KiB from the middle of the first raw
frame per boot to C:\PLUGINS\RAWDUMP.BIN (64-byte descriptor first).
Shots with a plugin were slow on the camera: plugins read and wrote the
32 MB picture through the uncached view, and the data cache is small
(sub_7D9DBDFA purges 2 x 4 KiB). The firmware brackets that flush with
sub_7D9C580C(1) / sub_7D9C5851(state) (interrupt lock), and so does the
loader's fw_dcache_flush.

What RAWDUMP.BIN showed: the raw frame (descriptor a0ca2800, format 0x107,
MemHw 4640, Use 4624x3472, Area 4608x3456, centre 2312,1736, then a word 7)
is packed 12-bit: every 16 bytes hold 10 photosites as five triplets
b0 b1 b2 = (b0 | (b1 & 15) << 8, b1 >> 4 | b2 << 4) and a zero pad byte,
so a row of 4640 is 7424 bytes; rows two apart correlate at 0.95. RAWMONO
had read it as 16-bit words (the repeated, squashed picture). The SDK now
has `em_raw.packing` and `em_raw_at`; selftest.py packs its raw frame the
same way, so the emulator self-test covers the camera's layout (adabit24's
loader reproduces the broken picture there). Speed: the data cache is about
8 KiB, so PARTCOL now uses a 16 KiB weight table plus per-pixel arithmetic
instead of a 256 KiB table, and RAWMONO decodes triplets in order with
2 KiB tables per phase.

Benchmark on the camera (adabit26, rec task on cpu0, 2 MiB of the YCbCr
picture or 1 Mi iterations): uncached read 676 ms (1.3 us/word), uncached
read+write 557 ms, cached read 73 ms (140 ns/word), again 79 ms, cached
read+write 69 ms; 1 Mi register multiply-adds 433 ms (~270 ns per
multiply), 1 Mi empty loop (volatile counter) 146 ms, 1 Mi byte reads from
a 2 KiB table 126 ms. The cache is worth 9x, but the plugin gets only some
20-50 M simple operations per second at capture time (a slow core or other
tasks sharing it), so a 16 MP picture costs seconds for any per-pixel CPU
work and about 2 s per multiply per pixel pair. PARTCOL with per-pixel
multiplies took 12.9-16.5 s against 6.9 s for the 256 KiB-table version.
Ways out: hardware (the image processor's own tables: rec_sat_* copies a
0x22-byte block per mode from 0x60740C04 + mode*0xCC + d*0x66, possibly a
hue/saturation table; TruePic VII does Partial Color in hardware on the
E-M5 II / E-M10 II), or the idle cores.

## Colour in hardware (in progress)

The image processor's parameters are not in the image param the rec task
fills (that holds picture mode, art-effect flags, WB gains, CMX and the
high-level settings: chSaturation +0x14C3, ucMonoFilter +0x14C6, ucMonoColor
+0x14C7, ucColorCreatorHue/Sat +0x14CB/CC). The image sequencer's driver on
cpu2 packs those into a 0x434-byte input (sub_7DDF27A9: saturation +0x409,
mono filter/colour +0x40D/E, Color Creator +0x414/5) and a parameter library
at 0x7DE0xxxx-0x7DE1xxxx builds one register image per hardware module from
it (dispatcher sub_7DDDB361: a calc function, then a writer, per module).
The colour (YC) stage is sub_7DE0C0AB -> sub_7DE0DC8B (big) and
sub_7DE10D0B (chroma); job+0x10 points to its register image:
- word 0: flags, bit 1 = chroma curves off (sub_7DE10CE3 sets it).
- +0xA4 and +0xE8: two chroma curves, one per axis, 17 words each: the
  first is slope0 << 16, then 16 of x | y << 8 | slope << 16. They come
  from 100-byte tables (x[16], y[16], slope[17], pad, twice) chosen by
  sub_7DE10B0C from the picture mode: 0x7DF0E235 identity, 0x7DF0E299,
  0x7DF0E2FD (flat near grey), 0x7DF0E361 (knee), 0x7DF0E3C5, and for
  Color Creator one of 72 pointers at 0x7DF32FC0 (hue bins 0x7DF0E224, sat
  bins 0x7DF0E22D). The mode hash is at 0x7DF332B8 (art filters 100-120,
  1000, and picture mode 9 = Color Creator); filter names by id are in the
  `color_tone` debug command (100 POPART ... 119 LIGNE_CLAIR, 120 PASTEL;
  110, 112-114, 116 unnamed).
- +0x12C..+0x13C: five registers only filter 114 (0x1010072) uses, from
  0x7DF0FB99 = 00 80 FF 00 A5 FF 00 E8 FF 04, as (lo | hi << 16) x 3,
  (v0 | v1 << 8 | v2 << 16), mode: a window on three components with a
  replacement value (a colour key). Everything else writes 0 to +0x13C.
adabit27 hooks sub_7DE10D0B (plugins' `on_hw(yc)` run after it, on cpu2,
about 26 times a second in live view); HWKEY.EMP set the key registers from
15 presets. This was mapped on the camera only; em10emu reaches the hook since
its live view and stills run, and applies the chroma curves and the key as
mapped here.

What the camera showed (2026-10-07, PA070203-220; live view shows it too):
the three windows are Y, Cb, Cr in that order, lo | hi << 16; the
replacement is Y | Cb << 8 | Cr << 16; mode 4 replaces the pixels inside
the window, luma included (flat pink with 80 A5 E8, flat grey with 80 80
80; clipped highlights stay), mode 6 replaces only their chroma, mode 7
replaces everything outside the window, luma included, and mode 8 replaces
only the chroma outside the window: PA070214 is monochrome with just the
orange can (Cr >= 0x90) in colour. Modes 5 and 12 showed no effect, 1 looked
like 4; 2, 3 and the lo > hi window were not clear from those pictures.
HWCOL.EMP (adabit28, test 10) is partial colour on that: mode 8, grey
replacement, a Cb/Cr box per colour (tuned on real pictures: everyday
colours sit 20-50 from grey), three box sizes, and Vivid as a 1.5x slope on
both chroma curves. Whether the key sees chroma before or after the curves
is not known yet. There are many register images (six or more addresses in
one log: live view cycles through them, 0x6024321C..0x602AB89C), and the
firmware only rewrites one when the picture mode changes, so a plugin must
not keep state per image: the loader calls sub_7DE10B0C itself and hands
`on_hw` the 34 curve words the firmware would write (`fw_chroma`), and HWCOL
writes its whole state every call, putting the firmware's back when it is
Off and finds its own key (mode 8, grey). A fresh image has junk in the key
windows (0x0000FFFF or 0xFFFF0000) and 0 in the mode.
PA070222 (taken as "HWCOL Red") was in fact the CPU PARTCOL (7.2 s in the
log), which was the plugin whose Color had been set; PARTCOL is no longer
loaded by default.

Live view, with the register values from the log (adabit31, 2026-10-07):
mode 4 replaces the inside of the window, luma included (flat pink for
preset 1); mode 12 with Cr >= 0x90 or the Red box does the same in grey;
modes 8 and 9 show nothing. That is not what the stills of the first HWKEY
run showed for those presets (PA070212 inside, chroma only; 213 outside,
all; 214 outside, chroma only), and which preset each of 208-215 was is not
certain (216 and 217 were 2 s apart, so one preset twice). So the mode's
meaning for stills is open, and it may differ from live view. adabit32's
HWCOL has Test = Sweep: window Cr >= 0x90, grey, mode = pictures taken
since Sweep was switched on (0..15), and the loader logs per picture which
register images were hooked while it was made, with flags and key mode.
Register images come and go (four or more addresses a session); word 0 is
0x00011100 or 0x00021100 for different ones.
A card pulled with the camera on loses the session's directory updates
(no PLUGINS.LOG, SETTINGS.TXT with its old size): switch off first.

The sweep (adabit32, PA070230-245, one mode per picture, window Cr >= 0x90,
grey) settled the mode register, the same for stills and live view: bit 2
switches the key on, bit 1 selects outside the window, bit 0 keeps Y (chroma
only), bit 3 changes nothing. 0-3 and 8-11 do nothing; 4 and 12 replace the
inside, 5 and 13 its chroma; 6 and 14 replace the outside, 7 and 15 its
chroma. Mode 7 is the colour splash (HWCOL's KEY_MODE; it had been 8). The
earlier guesses came from misnumbered HWKEY shots. Each picture hooks two
register images, one with word 0 = 0x00021100 and one with 0x00011100, at
addresses that change from picture to picture.

## Splash and Raw Mono Picture Modes (adabit33-36)

`patch.py picture-modes` adds values 0x16-0x1D (Splash Red, Orange, Yellow,
Green, Cyan, Blue, Purple, Pink) and 0x1E (Raw Mono) to the Picture Mode
setting; details in notes/menu.md. The splashes develop as Natural, Raw Mono
as Monotone (live view is black and white), and each stores 0x10 + n in
property 0x2A5 (stock: 1 for Monotone, else 0); RAWMONO is active while
0x2A5 is 0x18, so choosing Raw Mono develops every still from the raw
photosites, on the slower CPU route. The loader reads 0x2A5 on every
mode-change notify (hook at 0x7DBA0D3C) and when the card is read, and
plugins get it from `api->picture_extra()`. HWCOL treats 0x10-0x17 as
Color = Red..Magenta, so choosing "Splash Red" in the MENU list, the control
panel or the live-control strip turns the hardware splash on for live view and
stills; HWCOL's own Color setting still works in any other mode. Without the
plugins on the card a Splash mode is plain Natural and Raw Mono plain
Monotone. Right on a new row opens its base mode's adjustments, the control
panel shows and edits them, and the camera applies them (adabit36; before,
a Splash picture had sharpness and contrast 0 whatever Natural's were).
`plugins/test/selftest.py --extra 0x18` runs a plugin as Raw Mono would. Nothing in block 00 reads 0x2A5 other than the generic
setting-record code (0x7DB6A7F4) and the loader, checked by watching the
getter in em10emu and by the immediates (the 677s at 0x7DE7F4BD and nearby
are assert line numbers).

## Raw Mono in the image processor (adabit37-42: no switch found)

RAWMONO costs ~12 s on the CPU plus ~8 s for the forced route. In hardware
it would need the Bayer stage to skip demosaicing (each photosite straight
to Y, the per-phase gains from white balance). The cpu2 dispatcher
sub_7DDDB361 runs each module's calc and writer for a job, with a0 = {ctx}:
ctx +4 the 0x434-byte parameter input, +8 one register image (~8 KiB;
module blocks at fixed offsets, e.g. +0x1B4, +0x17A8, +0x1DFC), +48 the job
code (0x0101006D, 0x0102006D, 0x01010072 ...). The register images reach the
hardware by DMA, so writers don't name the blocks. sub_7DDDB361 is one of
six per-job-type functions (0x7DDDB361, 0x7DDDB4AB.., 0x7DDDB4ED, 0x7DDDB525,
...); live view and one-pass stills go through another of them (adabit37
hooked only sub_7DDDB361 and saw no job; test 18). All six end in
sub_7DDE0D09(a0 = the same {ctx}), called [a2],8: adabit38 wraps that
(_tr_ipdisp) and writes REGDUMP.BIN: one live view job and one entry per job
code of the first picture after boot (tools/regdump.py lists, dumps and
diffs them); PLUGINS.LOG says where the dump stands after each picture.
Test 19: a Natural still is one job, 0x0200001a on cpu0 (parameter input:
Bayer source 0xA0CA2800, 4640 wide, 4608x3456 crop; outputs 4608x3456 and
1920x1440; the OB levels, WB gains and colour matrix at +0x3C0..+0x3F4).
Its register image has only 115 nonzero words: control words (+0x0, +0x4,
+0x38, +0x3C), a block at +0x1B4, DMA channels (+0x1A30.., +0x1B18..: the
source line pitch 0x2400 = 4608 x 2 bytes) and the frame block at +0x1DFC
(sizes and buffer addresses). The modules' coefficients are not in it, so
there is no demosaic block to read; sub_7DDE0D09 sets 0x1000 (or 0x2000000)
in +0x0, 0x200000 in +0x4, 0x800 in +0x38 and 0x100 in +0x3C before
sub_7DDE0D50 fills the frame block. adabit39 sweeps instead: while
C:\PLUGINS\SWEEP.TXT exists, picture k clears the k-th set bit of +0x0,
+0x4, +0x38, +0x3C, +0x1E04, +0x1E08, +0x1E0C, +0x1E1C in that job (before
and after the job end runs; 62 bits, k = 0 is the control), the log names
the bit per picture, and the file stays one ahead so a picture that hangs is
skipped after a battery pull. Test 20 cleared nothing: test 19's
picture had been taken in SCN (Documents, Vivid), and in P the job codes
differ (the in-shot dump held only a 1568-wide job, code 0x2). adabit40
picks the job by its source width instead and logs every job code and source
size between pictures, so a P picture whose full-size job does not pass
sub_7DDE0D09 shows as "no full-size job". Test 21: it does pass it, twice per
picture (code 0x2, which live view uses too, so the code-keyed dump never
kept it), and clearing any of the three lowest bits of +0x0 lost the
picture and needed a battery pull. PLUGINS.LOG is not truncated by the
firmware's fopen "wb": a shorter log leaves the end of the previous one
behind it, so the card copy is deleted before each test. Test 22: copying the full-size job's
registers before the job end shut the camera off on the control picture. In
the direct P route that job feeds the JPEG engine as it runs, so holding it
up or clearing its bits loses the picture; adabit42 sends sweep pictures
down the forced route (YCbCr into RAM, as in test 19's SCN picture and as
Raw Mono pictures go anyway).

Test 23 (forced route, P, Natural) dumped the jobs: five full-size jobs per
picture. Code 0x7 is Bayer to YC: source 0xA0CA2800 (format 0x0107, 4640
wide, 4608x3456 crop), output 4608x3456 YCbCr (format 0x0302) at
0xAE9DF840 plus a 576x432 copy. Code 0x0 takes that YCbCr (format 0x0302)
as its source. The job end copies +0x38 into +0x1E04 (less 0x800), so the
frame block's words follow the control words. Control words, Bayer job vs
YC job (on entry): +0x0 880021dd / 88002001, +0x4 00010001 / 00113c01,
+0x38 100621bd / 19862001, +0x3C 00000631 / 00e00601. The bits only the
Bayer job sets (+0x38 bits 2-5, 7, 8; +0x3C bits 4, 5; +0x0 bits 2-4, 6-8)
are the Bayer-domain modules, so the demosaic switch should be among them.
Sweep order for this job: k = 1..11 +0x38, 12..16 +0x3C, 17..18 +0x4,
19..28 +0x0, 29.. the frame block. Test 24 (k = 3..15): +0x38 bits 0x8 and 0x10
gave the same stripe pattern as 0x4 (orange and blue bands of one-pixel
columns, no scene); 0x20 finished the picture and then shut the camera off;
k = 7..12 and 14 shut it off; 13 and 15 looked normal. k = 6 never ran: a
picture that finishes and then shuts the camera off has already moved the
file on, so the next boot skips one. ctx+48 is not a stable job code either
(the Bayer to YC job was 0x7 in test 23, 0x2 in test 21), and which
full-size job comes first decides the bit order, so the logged bit is the
one to trust. No bypass so far: clearing a module's enable either breaks
the input (stripes) or stops the sequencer; a demosaic mode would be a
setting inside the module, whose coefficients are not in this image. Test 18 also showed the Raw Mono
entry working on the camera (RAWMONO 8.6 s on its own).

## Parts on all three cores (API 4, adabit43)

The sweep found no demosaic switch, so RAWMONO stays on the CPU and is
spread over the cores. `api->parallel(fn, arg, n)` runs fn(arg, part) for
every part and returns when all are done; RAWMONO's full-size loop is 16-row
bands (216 parts).

cpu1 and cpu2 idle in their own loops, CPU1_Ddsp (0x7D9CA07F) and CPU2_Ddsp
(0x7D9CA4CB), in the init task of each core (ids 0x1001 / 0x2001, priority
0); only cpu0 uses sub_7D9C19EA (`(0x8040) = 8`, eight nops, loop). A pass
of a Ddsp loop serves cpu0's requests through 0x8FF00088.. (task start/stop,
dispatch off/on, a table of 15 debug commands, sleep on/off), reads its
"may sleep" word (0x8FF000A8 / 0x8FF000D4) and sleeps if it is set. patch.py
`plugins` turns that read (0x7D9CA2A2, 0x7D9CA6F8) into a jump to
`_tr_idle1/2`: `idle_hook` does one queued part and returns nonzero while a
`parallel` call is under way, in which case the pass ends as one that did
not sleep; otherwise the loop goes on unchanged. So the workers run at idle
priority, any task preempts them, and cpu0's requests wait one part at most.

No atomic operation is shared between cores, so every word has one writer.
The caller queues up to two parts per worker and runs parts itself in
between; the worker counts them off. At the end the caller takes back what
is still queued (`rev`; the worker writes `taken` before a part and reads
`rev` after that) and runs it itself; a worker inside a part is waited for,
one that never woke (300 ms without starting) is not, and finds `rev` when
it does. Caches: the caller flushes before (its tables into memory) and
after; a worker writes back and invalidates its data cache before and after
each part (`fw_dcache_flush`, about 2 x 4 KiB of purge reads). Parts must
write whole 32-byte lines of their own (picture rows do: pitch 9216) and be
harmless to run twice. PLUGINS.LOG has "parts N, other cores ran M" after
the plugin's time. On the camera (test 25) a 16 MP Raw Mono picture took
3.2 s in RAWMONO with 169 of 216 bands on cpu1/cpu2, against 8.6-11.8 s on
cpu0 alone; the forced route and saving (about 8 s) are unchanged.

## Open

- Captures in em10emu: stills in P, A, S, M, iAUTO, SCN and ART work. Not
  tried: burst, bracketing, RAW files, flash, e-Portrait with a face, movies.
  Live view has no picture, so S-AF finds nothing to focus on.
- NAND: c_start's READ is still answered from the BIN (`hle.c`); the flash
  stack is the firmware's own (BML + STL, `flash` shell command: partinfo,
  sr/sw/sf, stltbl), so a NAND image with an STL volume holding the firmware
  would let it boot from the NAND model. The hold-OK card update that would
  write one starts from the boot loader, not from code in the BIN.
- Pixel shift: the stabiliser is driven by the "Alex" sub-CPU, a Renesas
  H8S/2600 whose program (0x17CC0 bytes at 0x7E9A0000, plus two 0x800
  parameter blocks at 0x7E9B7CC0 / 0x7E9B84C0) the main CPU downloads at boot
  through the engine at 0x9BF00000 (`xbin/bin/h8300-elf-objdump -m h8300s`).
  Its command set (dispatch by compare chains; a vector table at 0x12F30) is
  not mapped, and moving the sensor to sub-pixel positions has to be tried on
  the camera: em10emu answers the link with zeros.
