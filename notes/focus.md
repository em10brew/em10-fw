# Focus features and the focus-bracketing backport question

Analysis spans the E-M10 I (v1.4, subject) plus three TruePic VII donors
unpacked the same way under `donors/`: E-M5 II (v4.1), E-M1 (v4.6), E-M10 II
(v1.4). Each has its own `fw.db`; the pipeline is `tools/donor.sh`, base found
by `tools/findbase.py` (E-M5 II/E-M10 II `0x60021020`, E-M1 `0x6DAF1020`, all
matching the mirror's `entry-points.txt`).

## What the E-M10 I already has

- **Focus peaking** — present (`startPeaking`, `ucPeakingType`), shipped via
  Olympus's own v1.1+ update. Nothing to add.
- **MF assist** (magnify on focus-ring turn), **S-AF/C-AF**, contrast AF with
  81 areas, AF-target set, focus-limit — all present (`TAKE_FOCUS`, `FCS_*`).
- **Live Bulb / Live Time / Live Composite** — present.

## Focus bracketing / focus stacking — absent, and what it would take

Not in the E-M10 I at all (`FocusBkt`/`FOCUSBKT`: 0 hits). Present as a full
feature in the E-M5 II and E-M1. Mapping the donor implementation shows it is
**four interlocking layers**, not one function:

1. **Menu/UI** — a settings component + menu entries (`mcon focus bktmenu`,
   `MODE_FOCUS_STACKING_*`, `setModeForFocusStacking`). App-CPU C++ component
   factory; absent on E-M10 I.
2. **Shooting sequencer** — a new state machine: `startFocusBktShooting`,
   repeating `CBS_START_FOCUSBKT_TIMER` (a 500 ms timer, E-M5 II
   `startFocusBktTimer` @0x60852C6B), `recordMediaFocusStacking` combine path
   (E-M1), plus a new `ATT_FOCUS_STACKING` sequence attribute. Absent.
3. **Per-frame lens-step API** — `api_rec_Exec_Lens_Mf_Drive` (E-M5 II
   @0x602E8E3B): wraps a REC-API command (0x28, 16-byte payload) carrying
   `lensMfDrive` amount + `def` + `direction`, dispatched to the focus task.
   On the E-M10 I this wrapper does **not exist**; notably even the E-M10 II
   has it only as `api_rec_dummy_Exec_Lens_Mf_Drive` (a stub).
4. **Focus-task primitive** — the actual "move the lens by N pulses." This one
   **IS present on the E-M10 I**: `fcs_lens_mfts_move_lens_ofset`
   (@0x7DF016A9) and focus mode `LENS_FOCUS_MODE_PLS_OFST` (0x0004). The
   `lens focus` debug-shell command (`shell_lens_focus` @0x7DAAF6DC) already
   drives it. So the bottom building block exists; layers 1–3 do not.

### Backport verdict: impractical, not a patch

(The donors' own feature, that is. Bracketing by stepping the lens from a
plugin is a different, much smaller thing: see "Focus steps" below.)

The primitive exists, but a working feature needs layers 1–3 grafted in:
a C++ menu component, a sequencer state with new callback/event IDs
(`CBS_START_FOCUSBKT_TIMER` etc.) registered into build-specific dispatch
tables, and a new REC-API command handler — thousands of bytes of MN10300
code that is **not relocatable** (absolute `mov imm32` addresses and jump
tables throughout). Grafting from the E-M5 II would require, per routine:
re-basing every address (donor base 0x6002_1020 vs E-M10 0x7D99_1020),
re-resolving every callee to the E-M10's own equivalent function, allocating
free flash, and inserting new entries into the menu table, the focus-task mode
switch, the event/callback-ID tables and the shooting-sequence dispatch — then
flashing a camera with no on-hardware debugger and a brick on any mistake.
That is a multi-month firmware-porting project, not a byte patch, and cannot
be validated except on the body itself. Not justifiable, and certainly not
inside the return window.

### The achievable result instead: focus stacking off-camera

The end product people want (one deep-focus image) is reachable with **no
firmware change**:

- Shoot a manual focus bracket — turn the focus ring a touch between frames on
  a tripod (MF assist helps judge each step) — or use a focusing rail.
- Stack on the laptop: `enfuse`/Hugin, `focus-stack`, or Zerene/Helicon.

The stock Wi-Fi API (`notes/oishare-capability.xml`) has no manual-focus
step: it exposes AF-frame set, AF trigger, EZ-zoom (`ctrlzoom`) and the
camprops `focalvalue/expcomp/shutspeedvalue/isospeedvalue/wbvalue/artfilter/
takemode/drivemode`, and no sibling in this generation has one either. The
built-in pulse-step path is the engineering `lens focus` shell command, and
the plugin loader reaches what that command calls without the UART.

## Focus steps: from a plugin and over Wi-Fi (adabit45)

`lens focus MODE VALUE` (`shell_lens_focus` 0x7DAAF6DC) does not go through
the focus task. It fills a request `{callback, 0, u16 mode, u32 value}` and
calls `lens_focus_post` (0x7DAC0AB2), which wraps it in a class 3 lens
request (0x68 bytes from the lens module's pool, `lens_req_alloc`
0x7DAC29B7: +0 the caller's request, +4 the reply handler, +8 class, +0xC
mode, +0xE the value as 16 bits; a distance for mode 3 is divided by 5) and
queues it for the lens task (0x7DAA5FC4). The reply handler 0x7DAC0B10 copies
the lens's answer into the caller's request (+0x38 result, +0x3C object
distance, +0x40 zoom encoder, +0x42 focus encoder, +0x44 six AF positions,
...), calls the callback with a0 = the request and d0 = the status, and
frees its own block. The shell's request is a pool block its callback frees;
0x7DAC0992 is the same call made to wait for the answer (the PTP adjustment
protocol uses it). Mode 4, `LENS_FOCUS_MODE_PLS_OFST`, moves by `value`
pulses from where the lens is.

The loader (API 5, `plugins.md`) makes that request with a static block:
`api->focus_step(pulses)` for plugins, and the HTTP server's
`exec_focus.cgi?move=N`. The pool and the queue are guarded by cpu0's
interrupt lock, so both only add to a counter and make one file request,
and FILEFGND posts the move at its loop head; one move is out at a time, and
each answer goes to PLUGINS.LOG (`focus 20: status … focus enc …`).

- **FOCUSBKT.EMP** steps after every finished picture (`on_shot`, the rec
  task's rec_make_image_finish): FcsBkt Off/Plus/Minus, Step 5-500 pulses,
  Shots All or 5-99, after which the lens goes back to the start. Time
  Lapse takes the pictures by itself; lens in MF.
- **exec_focus.cgi** is not in the server's tables: its dispatcher
  (0x7E6F98B9) starts from `do_cgi_not_support_cgi` as the handler and only
  replaces it when the name is in the mode's table, so that default now goes
  through the loader (`_tr_cgi`), which takes this one name and has the
  server answer it as `get_connectmode.cgi`. `tools/em10ctl` has focus steps
  and a take/step bracket on its Lens tab.

In em10emu (`plugins/test/hooktest.py focus`) the whole way runs: FOCUSBKT's
series, the CGI hook's parsing, the post from FILEFGND, the lens task's
answer through the callback (status 0, encoders 0: no lens there). Not yet
on a camera, so unknown: whether the lens module takes mode 4 in every
shooting state, which sign is nearer, what a pulse is worth on the 14-42 EZ,
whether the body's MF distance display follows, and the HTTP side of the
CGI (no Wi-Fi in the emulator).

## Donors / tooling notes

`tools/donor.sh NAME BIN` unpacks a donor, finds its base, disassembles and
builds `donors/NAME/fw.db`. The GDB MN10300/AM33-2 **simulator** builds from
`binutils-gdb` with `CC="gcc -std=gnu17"` and `--enable-sim` (readline needs
the gnu17 flag under GCC 15); the `run` binary executes a bare AM33-2 ELF with
a trap-0 syscall ABI (d0=func, d1=parm1). It can execute *leaf* routines in
isolation but not anything that touches the camera's hardware registers or
RTOS, so it was not used to validate focus code (which does). Both the sim
build tree and donor artefacts are git-ignored; `donor.sh` regenerates them.
