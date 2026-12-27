# Olympus OM-D E-M10 (Mark I) firmware v1.4 — notes

`./setup.sh` rebuilds everything that is not in git (firmware, unpacked blocks,
MN10300 binutils, the annotated listing). Firmware and tools come from the
community mirror at http://xdel.ru/downloads/olympus-firmware/.

Companion notes:
- `system.md` — memory map, boot, the 3-core µITRON OS + task list, the UART /
  USF / Wi-Fi telnet debug shells, parameter store, factory card files.
- `firmup.md` — the `[firmup]` card updater in the second boot stage: how
  holding OK reaches it, the `DCOLYMP` file names it looks for, the container
  format (verified: `tools/cardfw.py` round-trips the stock BIN byte-for-byte),
  the write order, the flash access guard and what the camera shows.
- `rtos.md` — the µITRON kernel: where its source is and is not, the `od`
  object dump on the shell, object ids, the static task configuration, the
  control blocks, the service calls, and what other third-party code the
  firmware carries (`rtos-objects.txt` is the full inventory).
- `openkernel.md` — FreeRTOS ported to the camera's MN103S cores
  (`openkernel/`), the µITRON service layer on top of it, and what running the
  camera's own software on an open kernel would still take.
- `subsystems.md` — USB (SCSI + PTP/MTP vendor ops), Wi-Fi/OI.Share, movie
  recorder, stills/AF/lens, GPU/GUI, menu tables, how a flash happens.
- `focus.md` — focus features, the focus-bracketing backport analysis across
  four same-generation bodies, and the off-camera stacking route.
- `lens-protocol.md` — the body↔lens mFT protocol: the MEC2 peripheral at
  0x9BB00000, the mount pins and connect handshake, the negotiated bit clock,
  the Type/Code/Prm1/Prm2 frame, the request classes and the full command
  catalogue, the lens info pages, and the per-field SetActLv frame.
- `autofocus.md` — AF and auto-mode tuning: why they're calibration, not a
  liftable limit, and the settings/technique gains available instead; plus the
  one real gate, C-AF with a Four Thirds lens, and the patch that lifts it.
- `improvements.md` — what can actually be changed, ranked; and a grounded
  take on which "higher-end" features are reachable vs. impossible.
- `menu.md` — the menu system: strings, the MENU tables, the controller code
  (keys, pages, what an item opens), screens, the Homebrew page, Picture Mode.
- `menu-value-lists.txt` — all 275 menu value arrays (id, size, values).
- `oishare-capability.xml` — the Wi-Fi API descriptor the firmware serves.
- `plugins.md` — the SD-card plugin loader, its SDK, the partial colour
  plugin, and the firmware facts (ABI, caches, file task) they rest on.
- `em10mk2.md`, `em10mk2-map.txt` — the E-M10 Mark II: what differs, and where
  the Mark I's addresses went. It boots in em10emu.
- `em10mk3-mk4.md` — groundwork for the E-M10 Mark III and IV: function match
  rates, hardware map, the update image and its Luke block, what a port takes.
- `network.md` — the Wi-Fi station-join and Immich uploader work. Still in
  progress (no upload has completed on the camera yet), so it's held back from
  this release; see the roadmap on the wiki.

Tooling (`tools/`): `mkdb.py` builds `disasm/fw.db` (insns, xrefs, strings,
67.6k functions); `show.py ADDR` disassembles a function with string/func
names; `words.py ADDR N` dumps annotated pointer tables; `tables.py` finds
dispatch tables; `menupages.py` dumps the menu's page and transition tables;
`afmode.py` the restriction rules behind the AF Mode list; `annotate.py` adds string xrefs to the raw listing;
`patch.py` applies verified byte patches to `patched/`; `tweaks.py` splits a
build into the tweaks in `tweaks.toml`, which the download page puts together; `label.py` loads hand
labels from `labels.tsv`; `sysdump.py` reads what the SYSDUMP plugin wrote
on the camera (`plugins.md`).

Ghidra: `tools/ghidra.sh setup` builds `ghidra/em10.gpr` — block 00 at its
load address plus the memory map of `system.md`, 65.4k functions (seeded from
`fw.db`, then auto-analysis, about 8 minutes), `fw.db`'s guessed names and
`labels.tsv`. Stock Ghidra has no MN103, so it installs txt231's
GhidraMn10300 language (it decodes this firmware like objdump does, `mulq`
and `div` included) with two local changes in `tools/ghidra/`: a compiler
spec for the firmware's convention (pointers in a0/a1, integers in d0/d1,
d2/d3/a2/a3 kept) and a patch to how `call` restores saved registers.
`.mcp.json` runs `tools/ghidra.sh mcp`, which starts bethington/ghidra-mcp's
headless server on the project (unix socket only, left running; `stop` saves
and ends it) and the stdio bridge to it. `tools/ghidra.sh gui` opens the same
project in the GUI; only one of the two can hold it. A function's prologue
entry (`movm`, `add -n,sp`) is a thunk of the entry `call` targets, which
carries the name. Known limits: stack
arguments decompile at the wrong offset for functions entered through
`call f,[regs],imm` with a non-zero imm, because the caller builds the frame.
Script execution over MCP (`run_script_inline`, `run_ghidra_script`) is on:
`serve` sets `GHIDRA_MCP_ALLOW_SCRIPTS=1`; start it with `=0` to turn it off.

`tools/ghidra.sh decompile` writes the decompiler's C for all of block 00 to
`disasm/c/` (about 4 minutes, through the server when it is up): 63,324
functions, 1.93M lines, one file per 64 KB of addresses (`7de7.c`), each
function under a `// addr name` line. `index.tsv` maps every function and
prologue entry to its `file:line`, with the function's size, name and what
to distrust in it: `stack` (3,653, the stack-argument limit above), `unaff`
(1,044, a register read that nothing set), `jumptable` (538, a switch the
decompiler could not recover), `baddata` (61, the flow ran into bytes that
are not code). One function times out (0x7E3CF2F8). It is a reading aid, not
source: no types, and 4,883 of the functions have names.

## Image

`OLY_E_113_1400_0000_0000.BIN` (sha256 `84d81b2d…3590c`), model sig `0x1130`,
version `0x1400`. `oly_fw_manip.exe` (LightSnow, v1.02, run under wine; reads
its model tables from the cwd) unpacks it into three blocks, checksums valid:

| block | file | flash addr | size | content |
|---|---|---|---|---|
| 00 | `00.main-code-01.bin` | 0x40300000 | 0x11FFFC0 | main code, decrypted |
| 01 | `01.main-lang.bin` | 0x41500000 | 0x17FFFC0 | strings + fonts (pointer table at 0) |
| 02 | `02.main-b106.bin` | 0x42D00000 | 0x18FFFC0 | unknown, pointer table at 0 |

Unpack → pack with no changes reproduces the original BIN byte for byte.

## CPU and load address

Panasonic MN103S main CPU (AM32 core, not AM33: `plugins.md`); `mn10300-elf`
binutils disassemble it with `-m am33-2`.
Block 00 runs at **0x7D991020** — found by matching `mov imm32` operands
(`fc cc..cf` / `fc dc..df`) against string offsets: 2253 of 3000 sampled
strings land exactly at that delta. Same `…1020` pattern as the other OM-D
bases in the mirror's `entry-points.txt`. RAM/data is at 0x60xxxxxx and
0xA0xxxxxx; the entry at 0x7D991020 masks PSW, runs two init `calls`, then
copies sections out to 0x60xxxxxx.

The firmware keeps most of its debug strings and many function names
(`setLiveBulbSetting`, `createTimeLapseMovie`, `startPeaking() …`, a "USF
debugging shell", `S_SHELL`/`U_SHELL`), so `disasm/main-code.s` (string xrefs
annotated by `tools/annotate.py`) is the place to start.

## Findings

### C-AF with an adapted lens — patched (`tools/patch.py caf-fourthirds`)

An EF -> mFT adapter with autofocus answers the body as a Four Thirds lens, and
the body then greys `C-AF` and `C-AF+TR` out of the AF Mode list. The gate is
the settings restriction engine: `isFtsLensMount` makes
`OlyHfwOpeShoot::setAfAreaType` write camprop 0x26b = 3, and group 10 of the
rule for setting 0x122 (still AF mode) at 0x7dc1700c then allows only S-AF, MF
and S-AF+MF. The patch gives that group — and 0x123's matching movie group — a
private identity map at 0x7DC9E000, so every AF mode stays selectable; nothing
else that shares the stock map (Time Lapse, HDR, five take modes) changes.
`notes/autofocus.md` has the whole chain, the addresses and the before/after
measured in em10emu; `tools/afmode.py` prints the rules from either image.
Built as adabit52 — adabit51's blocks with the 29 bytes changed and repacked,
so the plugin loader on the camera is untouched (sha256 `e1a25821…b13d5ee0`).
C-AF is selectable on the camera (2026-10-30); the adapter still has to be able
to focus continuously for it to be worth anything.

The same lens check also turned All-target AF into a single target (setting
0xa3). `tools/patch.py aftarget-fourthirds` starts that rule past its lens
group, built as adabit53 from adabit52's blocks (sha256 `d8313b19…69febca8`).
All-target AF works on the camera with the adapter (2026-10-30, adabit53
flashed, FALLBACK = adabit52); `notes/autofocus.md` has the chain.
`fourthirds-rest` (adabit54, emulator only so far) lifts the last lens gates:
setting 0x62 (likely Full-time AF), movie AF forced to MF while 0x3b6a is set,
and the magnified-view reset at movie start.

### Movie clip time limit — patched (`tools/patch.py video-29min`)

Function at `0x7DE72204` fills a 5-word struct at `a0` per movie mode `d0`:
`(0)=375`, `(4)=0x800000`, `(8)=time limit [s]`, `(12)`, `(16)` unknown
(per-mode, `d1` picks between two values).

- modes 6 and 3 → `mov 1740,d0` at **0x7DE7225B** (29 min)
- mode 4 → `mov 7200,d0` (2 h; on the E-M5 II this is the 640×360 mode)
- anything else → error path `0x9D06` / `0x39040003`

Same shape as the published E-M5 II patch in `tools/firmware-hints.txt`.
The patch changes `2c cc 06` → `2c ff 7f` (`mov 32767,d0`, 9 h 06 min; imm16
is sign-extended so 0x7fff is the safe maximum for this encoding). Result:
2 bytes differ in block 00, 5 in the packed BIN (plus checksum), and the
patched BIN re-unpacks with `VALIDATE OK`; sha256 `6b81a376…aebb81`, rebuilt
byte-identical 2026-10-05 and written to the card as `DCOLYMP/E1131400.BIN`.
**Not yet confirmed on the camera.** At FHD Fine (~24 Mb/s) 4 GiB is ~24 min,
so whether the patch gains anything there depends on the recorder splitting
files (`AVSCA_INF_DIV_FILESIZE` exists, behaviour untested). Clips
still stop at the FAT32 4 GB file limit unless the camera splits files
(unknown), and long clips will heat the sensor.

### Bulb/Time limit menu — located, not patched

Settings value lists are described by 20-byte entries in a table around
`0x7DC49158`: `{values ptr, 0, (elem_size<<16)|byte_count, flags, setting_id}`.
Entry `0x7DC49234` → u16 list `1,2,4,8,15,20,25,30` at `0x7DC473F8` (the
Bulb/Time timer menu, minutes), setting id `0x800000AE`. Swapping values in
place (e.g. 30 → 60) is a 2-byte edit, but whether the shooting code clamps
to 30 min separately has not been traced yet. Code reaches these tables via
base+offset, not direct immediates, so xrefs need a search for the table
base `0x7DC49158`-area pointers.

### GUI palettes: adabit theme (`tools/theme.py`)

The GUI draws indexed bitmaps through 57 palettes picked per screen by
`SetPalette` (0x7E337F49 → `cw_setColorPalette` 0x7E227055, ARGB words, alpha
>> 3). Lookup 0x7E23C7D0 reads the .data table at 0x6045E020 (boot copies
.data from flash 0x4066F000 to 0x6044A140, so file offset = flash −
0x40300020), whose entries point at 0x408-byte rodata records from
0x7E56BF0C: 256 ARGB words, then `{256, data ptr}`. Palette 1 is the Windows
system palette; the rest come in per-screen triplets (main, 8-colour OSD,
small grey). `theme.py` maps greys onto the adabit ramp, the blue-grey cursor
gradient to iris, Olympus orange to love, lime (Olympus's "selected") to iris, OSD green/blue to
foam/pine, keeps alpha and leaves icon art. Build: `patch.py video-29min`,
`theme.py`, pack → `patched/OLY_E_113_1400_adabit.BIN` (sha256 `1eb38ad1…`,
VALIDATE OK). GPU-drawn (C3D) parts and the bitmap fonts in block 01 are
untouched. **Not yet seen on a camera.**

### Wi-Fi card browser: the adabit pages (`tools/patch.py web-ui`, `web/`)

A browser on the camera's Wi-Fi gets `http://192.168.0.10/` → 301 to
`http://oishare/DCIM` (the camera's DNS answers that name) and from there a
card browser built into the HTTP server (`httpd_sub`, 0x7E6FDF37 on; five
`HTTPD_SUB` tasks, one request at a time behind a semaphore). Request kinds
(`analyze_request` 0x7E6FE9BA): `*.cgi`, a folder, `/WEB_PARTS/…`,
`…/FILE.html`, anything else a file off the card (MIME by extension,
0x7E6FD01E). A folder page is a fixed head (0x7E774994, 502 bytes), one
`wlansd[n]="dir,name,size,attr,date,time";` line per entry (FAT date and time
words; it is Toshiba FlashAir's List.htm) and a fixed tail, 0x7E774B8B for
/DCIM and 0x7E775192 for a DCF folder; FILE.html is 0x7E775B42; WEB_PARTS
holds three GIFs picked by substring (`bg_1px`, `btn`, `title`) and always
sent as image/gif. Lengths come from the function at 0x7E6FD83B, pointers are
immediates at the strcpy/memcpy calls, and each piece is copied whole into
the connection's send buffer (0x4040 bytes, `scheap_large`).

The CGI set depends on the mode (tables of {name, handler}: one-time
0x7E771E68 ×9, play 0x7E771F60 ×18, rec 0x7E772048 ×12, shutter 0x7E7720D0
×7): `get_thumbnail` works in play, rec and one-time, `get_resizeimg` only in
play and one-time. A thumbnail is the picture's 160×120 EXIF thumbnail, never
turned; its response carries `X-Rotation-Info` (EXIF orientation, when not 0),
`X-Movie-Sec` (movies) and `X-GPS-Tag`.

`web-ui` replaces the pages with `web/` (adabit chrome, both themes): one
page for /DCIM and for a folder, with day groups, photo/raw/video tabs, a
picture and its ORF as one shot, thumbnails fetched two at a time as they
scroll into view and stood upright by the rotation header, and a viewer
(`#NAME` in the URL) that shows the camera's own resize instead of the 8 MB
file, switching the camera to play mode if it refuses. FILE.html forwards to
that viewer; the title GIF's slot serves a 4.5 kB Space Mono subset. The
pieces live in the padding at 0x7DCD0000. `tools/webui.py` builds them and
`webui.py serve DIR` stands in for the camera on localhost (`--image BLOCK00`
serves what a stock or patched code block holds, so the stock pages run there
too). adabit44: block 00 differs from adabit43 only in the padding blob and
the ten constants, boots in em10emu with every piece in RAM at its patched
pointer, pages checked against `serve` in WebKit and Gecko. **Works on the
camera** (test 27, 2026-10-11, flashed with FALLBACK = adabit43): the pages
load from the real server and browse the card. Not checked one by one there:
the two response headers, `get_resizeimg`'s speed and whether its output keeps
the orientation tag (the page handles both), and touch swipes.

### GUI images and fonts (block 01)

Block 01 entries 0 and 69 hold ~3,000 GUI images, each a 0x1C header
(`u16 ?, u16, u16, u16 bpp, 0, u32 size, u32 RAM ptr 0xbf…, 0, desc`) then
pixels. The 4-byte OSD descriptor (also used by `osddraw_exec_font`
0x7E6A717E) is `height-1` (10 bits), `width-1` (10 bits), then a type byte;
the header's own w/h fields are not always the dimensions. Types: 1 and 2 are
nibble RLE (high nibble colour/coverage, low nibble run-1; type 1 adds
high nibble 1 = transparent run of low+17); type 3 (2,698 images: icons,
menu art) is little-endian 64-bit words of six 10-bit codes (bits 0–59),
code = palette index << 2 | (run − 1), final half word zero-padded. Runs
never cross a row in any stock image (types 1–3), and the OSD engine relies
on it: a font with row-crossing runs drew sheared. `tools/gui_images.py`
dumps every image + contact sheets to build/gui. Block 02's JPEGs are
art-filter frame masks.

Entries 35–68 are the per-language menu fonts, all loaded at RAM 0xBFCAA020.
31 share one ASCII block (0x20–0x7D, offsets 0x5C–0x2760, 32 px cells,
baseline row 25) indexed by a `{u16 w, u16 h, u32 ptr}` table; 36, 37 and 51
are separate sparse 29/24 px fonts. English strings are entry 8.
`tools/font.py` swaps the shared ASCII block for Space Mono Bold (12 px cells
at 14 px pitch). The menu background gradient is palette navy/blue, which
`theme.py` maps onto base→overlay→iris. Build:
`patch.py video-29min; theme.py; font.py` → `OLY_E_113_1400_adabit3.BIN`
(sha256 `600ff78c…`). The menu font is confirmed on the camera (HDMI,
adabit4). The navy menu background is *not* palette art after all and is not
in the GUI stores or block 02 JPEGs (those are art-filter frame masks); still
unlocated, maybe an ETC1 texture.

`tools/icons.py` swaps ~66 symbolic icons for Google Material Symbols
(outlined 400, the -fill variant under 16 px; menu tabs, WB, flash, status,
playback) and 171 live-view readout glyphs for Space Mono Bold, keeping each
image's size and palette slots (fill, +1 AA shade, 16/17/18 outline); digits
are matched to a hand-labelled reference set. `tools/labels.py` OCRs the
Olympus text-label images (tesseract, per line, char whitelist) and redraws
them in Space Mono only when every word is in a vocabulary built from the
English string table plus generated ISO/flash/EV/quality sets; a read-back
check alone let `1/4`→`174` through. `tools/tiles.py` matches the inverted
scene-mode tiles to a hand-labelled set and cuts Material pictograms into
them. Art-filter images are excluded. Build order: patch.py, theme.py,
font.py, icons.py, labels.py, tiles.py, then pack →
`OLY_E_113_1400_adabit7.BIN` (sha256 `30521b32…`; 341 GUI images redrawn,
theme now maps every saturated colour outside palette 1 to an adabit accent
by hue). adabit7 itself not yet seen on a camera. Menu font, Material tab
icons (v5, Phosphor) and readout digits confirmed on the camera over HDMI.

The menu background (navy gradient + rendered E-M10) is not in the firmware
BIN at all. The card updater also accepts `DCOLYMP/PICTURE1.JPG` and
`PICTURE2.JPG` (update table 0x7DD02A84, targets 14/15, handled as
`TYPE_PIC` by the same packaged-file loader as `TYPE_C3D`/GPS at 0x7DE57E24),
so the background most likely lives in a factory-written PIC (or C3D) flash
partition. Replacing it needs that container format; not attempted. Found on
the camera (test 26): the `TYPE_PIC` block at flash 0x44A80000, see
`system.md`.


**Version string, title and menu background (patch.py).** The Firmware
screen component (0x7E287598) passes each row value as data+0x12c+8·i
(8-byte "%X.%X" buffers) and centres it in a box ~7 chars wide.
`version-adabit` repoints the body argument (6-byte `mov imm32,a1`) at a
UTF-16 "1.4-ada" written over a debug-only printf message (0x7DC540E6).
`firmware-title` points the title descriptor (0x7E59E5E8, type 4) from
string id 0x87 (shared with the Setup menu item) to 0x5F4 ("Body Battery",
HLD-only) and aims that id's English pointer (block 01 entry 8, id table at
+0x1AFD8, strings loaded at 0xBFD2A020) at "Firmware hax :3" over a second
debug message. `menu-bg-paint`: guiUtility::chgBackGround (0x7E338260)
draws a background id as a JPEG from the factory PIC area (DRAW_JPEG; id →
picture through the u16 table at 0x7E4662F0, ids 0–0x17C). Ids 0–49 map onto
pictures 0–24 (two sets of the same 25), and the menus ask for 0x19–0x29;
ids 50 and up map onto pictures 50 and up, ~180 more pictures that are
neither, i.e. the mode guide and the scene/art samples. A 24-byte stub at
0x7DCBFE00 (block 00 padding) sends ids below 50 to the DRAW_BG_PAINT block
with colour 1 and replays the stock DRAW_JPEG code for the rest; paint colour
1 (RGB u16 triplets at 0x7E46614E) becomes adabit base. Up to adabit15 the
patch painted every id, which would blank those samples too. Checked in
em10emu by switching the dial in software (`app modedial 0x33` ART, `0x2A`
SCN, `0x39` photo story, `0x31` iAUTO; booting on those positions needs a
factory flash bank): the mode guides ask for ids 0xB3 (ART), 0x4A and 0x79
(SCN) and 0x170 (photo story), all of which now reach the stock JPEG draw
(0x7E240AF2), and only the menus' 0x19-0x29 take the paint path. The
pictures themselves are in the factory PIC area, which the emulator lacks.
Skipping DRAW_JPEG entirely (adabit9) drew the menus over live view. Build: `patch.py video-29min version-adabit
menu-bg-paint firmware-title`, then the image tools → adabit10 (sha256
`2c643530…`), not yet seen on a camera.

### Chrome: flat squircles (`tools/chrome.py`, `tools/guistore.py`)

The chrome is bitmaps in the same stores: the cursor bar of every list (a
bevelled gradient with a light outline, one image per width), the value
popups (a 73 % black plate with a 1 px outline and a shadow ring, 74 sizes),
the Super Control Panel's gradient cell grids and their lime "selected"
twins, the readout plates, the guide screens' scroll buttons, and the button
badges ("MENU", "OK", the per-language "Back MENU" labels). `chrome.py`
redraws them flat with superellipse corners (exponent 2^2.2), no outlines:
the cursor is hl_med with a 3 px iris focus ring (iris also marks the
selected cell; a selection without focus keeps the flat translucent bar),
popups are overlay plates, the panel is surface tiles with clear gaps on a
base backdrop. Each image keeps its size and bytes: upper-layer art is
painted in the opaque entries below 128 of the palette its screen loads (9
the menus, 45 the Super Control Panel, 48 the mode guides; minus the entries
the firmware rewrites at runtime), nearest colour per pixel with the edges
blended over base, so the panel's tiles come out a shade off surface
(#27243b) and the cursor's fill a shade off hl_med. Panel-layer art stays in
the codes every 16-colour palette shares (0 clear, 1-3 the plate at
33/53/73 %, now overlay instead of black, 4 base). Some stores have no byte
to spare, so a plate tries smaller corners until its encoding fits; 16
images stay stock.

**The upper layer has 128 colours, not 256.** The driver keeps a 256-entry
shadow for it (counts at 0x7E765154: 32, 32, 256) and `cw_setColorPalette`
uploads all 256, but the display controller reads only an index's low 7
bits; the firmware's own log calls it the "128Color Layer", no stock art
uses an index above 123, and the GUI clears the layer with 0xFF, which lands
on 127, transparent in every palette. adabit46 painted its chrome in token
slots at 128-223 and the camera showed each as the entry 128 below: the
panel's surface tiles as palette 45's entry 1 (pale iris), the cursor's
hl_med as entry 4 (near white), its iris ring as entry 14 (dark rose). The
emulator read all 256 and drew it right; `emu/shot.py` and `emu/ui.c` now
drop bit 7 as the hardware does. Every entry 1-123 of every palette is used
by some stock image, so there is no spare run to put new colours in.

`guistore.py` addresses the stores the way the firmware does. Each store
is loaded whole (entry 0 at RAM 0xBF06A000 from file 0x7E0, entry 69 at
0xBF46A000 from 0x9385E0), so a draw's source pointer maps straight onto
the file. An image is its descriptor and pixels, padded to 4 bytes, then a
0x18-byte record describing that image ({..., u32 bytes, u32 RAM ptr, 0});
gui_images.py reads the record as the next image's header, which gives the
right pixels but a neighbour's pointer. A type 3 stream ends on a half
word when its last pixels fall in a word's first three codes. Entry 0 also
holds a type 1 set (254 images: badges, symbols, the language names and
"Back MENU" labels) with 12-byte records `{u16 w, u16 h, ptr, 0}`. The
encoders reproduce all 3,271 chained images and the 254 type 1 ones byte for
byte. `EMU_DMAC_LOG=1` logs every bitmap the GUI draws with its colour map,
which with `guistore.offset()` gives the images a screen uses.

Black text on these screens is for light grounds that are now dark: the
panel's selected cell (palette 45, entries 37-39) and the guides'
description panel (48, 28-30) turn light in `theme.py`.

### SCN/ART guide pictures (`tools/guides.py`, `patch.py guide-pictures`)

The SCN and ART mode guides draw factory JPEGs (system.md) with the column,
title band and description panel baked in, lavender, under the OSD.
`guides.py DUMP` takes them from a camera's SYSDUMP (the SD_Fnn.BIN
records) and rebuilds 117 of them: base background, surface squircles where
the column, title and description sit, and the sample photos kept as
prints. A print is what the backdrop does not reach: per layout, the empty
backdrop is the median of the pixels that look like backdrop in its
pictures; a pixel within 13 levels of it is backdrop, the prints' shadows
then the backdrop grows up to 24 px through smooth bluish pixels from the
open backdrop (the ART prints sit in the same place in every picture, so
the model never sees the backdrop beside them bare, and that halo showed on
the camera in adabit47), stopped by the prints' white borders widened a
pixel, and the bluish edge line round each border goes; slivers under 9 px
go; a pocket shut in by prints counts as a gap when white print borders ring
it and as photo when the photo does, when it is under 600 px or when it is
grainy (the stock backdrop is a clean gradient, mean step under 1; a white
horse rings a patch of sky like a border). The artsub layout's photos start
at x 182, right of the sub-column's stock frame. Left: in Cross Process
(165/166) a triangle of glassy backdrop between three prints, where the
model is tinted by other pictures' cyan skies; a model of only grain-free
pixels, or treating every smooth pocket as a gap, lost real skies.
Each picture is re-encoded no larger than the one it replaces
(the reader refuses one bigger than its buffer), 5.5 MB in all, in
`build/guides` (not in git; the dump holds the camera's serials).
`guide-pictures` puts them in block 01's zero tail (file 0xD00000 on, flash
0x41D00020; no entry of the block loads it) and hooks the store of
0xa0a6645c in sub_7db66766 with a stub (0x7DCB8000) that rewrites those
entries' address and size from a table. The factory block is not written,
and a build without the patch shows the stock pictures again.

## Installing

**Card route works (tested 2026-10-05).** Stock `orig/OLY_E_113_1400_0000_0000.BIN`
copied to the SD card as `DCOLYMP/E1131400.BIN` (the firmware matches
`DCOLYMP\E113????.BIN`, see `subsystems.md`), power on holding OK: black
screen, orange front LED steady while writing, rapid blink when done. Took a
body from 1.2 to 1.4 and the 14-42 EZ lens from 1.0 to 1.2 in the same pass,
so the body BIN carries the lens firmware. No PC or updater needed. Delete
`DCOLYMP` afterwards. A patched BIN goes the same way (adabit50 and earlier
went on like this).

**Flashing a BIN whose build is already installed is a silent no-op** — the
camera writes it and comes back on the same version, with nothing to say so.
To know which build a `.BIN` holds, unpack it; the three blocks are encoded,
so `strings` on the BIN finds nothing, and **em10emu cannot tell you either:
`hle_init` takes only the three block headers from the BIN argument and loads
the code itself from the DISSECTED_DIR** (`emu/hle.c:443`), so it reports
whatever that directory is.

```sh
export WINEPREFIX="$PWD/.wine" WINEDEBUG=-all
cd <scratch> && cp <root>/build/oly_fw_manip.exe <root>/build/oly_models_*.xml .
wine oly_fw_manip.exe --unpack --in E1131400.BIN --out chk.xml
grep -abo "E-M10 plugin loader [a-z0-9]*" chk.dissected/00.main-code-01.bin
```

The 2014 hacks used the official Windows/macOS updater pointed at a fake
update server (`tools/oly_fw_tools/.../oly_fw_server_emu.py`,
`tools/oly_http.py`; hosts-file redirect of `fw01.olympus-imaging.com`).
`tools/oly_scsi.py` only does the read side. There is no Wi-Fi flash route:
the OI.Share CGI set has no firmware command and the port-23 shell needs a
debug parameter set first.

## Next targets

- Trace the bulb table's users (who reads setting `0x800000AE`) for a hard cap.
- Identify struct fields (12)/(16) of the movie limits fn (bitrate? size?).
- Interval shooting frame cap (999) and time-lapse movie resolution.
- The USF / S_SHELL debug shell: what transport it uses and how it's enabled.

- `tools/em10ctl/` — the real menu: a curses ML-style controller driving the
  camera live over its OI.Share Wi-Fi API (no flash, cannot brick); `--sim` runs offline.
