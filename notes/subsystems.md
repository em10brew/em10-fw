# Subsystems

Addresses are in block 00 (load base 0x7D991020). "Table" means a pointer
table in rodata; `tools/words.py ADDR N` dumps and annotates them,
`tools/show.py ADDR` disassembles.

## Analysis database

`disasm/fw.db` (built by `tools/mkdb.py`, ~40 s): `insn` (6.38M rows),
`xref` (call/branch/jmp + mov-immediate-to-string/func), `str`, `func`
(67.6k call/prologue-detected functions, ~4.8k named from their own debug
strings, ~1k tied to a source file), `label` (hand labels in
`tools/labels.tsv`). `tools/tables.py` scans for {string, function} dispatch
tables → `notes/dispatch-tables.txt`.

## USB / host communication

Tasks `PC_USB*`, `PC_PTP`, `PC_HOST_SCSI`, `PC_1394*` (FireWire code present,
no port on the E-M10). The camera is a USB device offering:

- **Mass storage (SCSI)** — opcode→handler jump table of 256 entries at
  0x7E8916B0, almost all pointing at the "Unsupport SCSI Command" stub
  (0x7E7D87EF). Real handlers: 00 TEST UNIT READY, 03 REQUEST SENSE, 04, 12
  INQUIRY, 15, 1A MODE SENSE, 1B START/STOP, 1E, 23, 25 READ CAPACITY,
  28 READ(10), 2A WRITE(10), 2E, 2F VERIFY(10), 55, 5A. Standard UMS; no
  vendor SCSI opcode is wired up (`Unsupport SCSI Command` / `USB CBW Error`
  are the reject paths).
- **PTP/MTP** — standard operations registered by code at 0x7E7CAE00+ via
  `register(opcode, dataphase, flags, handler)` (0x7E7CF8ED). Supported-op
  lists per connection mode live at 0x7E890D90+. Olympus vendor ops present:
  firmware-update group (`[TPCFirmup]` handlers — GetFirmwareUpdateMode,
  FirmwareCheck, UpdateInitiate, SendObjectSplit, GetVersions,
  GetLanguageCode, SendFirmDataInfo) and OLYShare/remote ops. This is how
  Olympus's own updater and OI.Share talk to the camera.

The whole TPC/OLPTP layer (`tpc_*`, `adj_p15740_p.c`, SAICAS, DPS/PictBridge)
is the standard PTP/MTP + PictBridge + DPOF stack. There is also a factory
adjustment/calibration protocol gated behind a connection mode the normal
host flow does not select; I noted its existence but did not work out how to
enter it, and it is not a route to any user-facing feature.

## Wi-Fi

Tasks `WIFI_MNGR`, `WIFI_REMOCON_*`, `DNS_MAIN`, `HTTPD_MAIN`+`HTTPD_SUB1..5`,
`WIFI_HTTPD*`. Default AP mode: hotspot, DNS + HTTP server. The CGI endpoints
match the published OM-D protocol (reverse-engineered on xdel.ru / ccrome's
scripts): table at 0x7E771E60 and 0x7E772040 ({name, handler}) covering
`get_connectmode/caminfo/commandlist/thumbnail/imglist/resizeimg/…`,
`exec_takemotion/takemisc/shuttermisc/pwoff`, `get/set_camprop`,
`switch_cammode`; a `oishare` live-view group at 0x7E7815D8
(`startliveview stopliveview getrecview getlastjpg ctrlzoom …`). `do_cgi_*`
handlers (e.g. `do_cgi_get_caminfo`, `do_cgi_get_imglist`). So everything the
olympuswifi/OMD.py libraries drive is confirmed in this exact firmware, no
custom firmware needed to script the camera.

Infra-mode join + telnet shell on port 23: see `system.md`.

## Movie recorder

Tasks on CPU2: `MVR_*` (capture, movie, AVI, encode, calc, wifi, recview),
`AVM_*` (AV mux: P1/P2 video+audio, file I/O), `EXP_MOVIE*`. Clip time limit
patched in `movie_get_limits` (0x7DE72204) — see README. `mvr exec FUNC MODE`
is a shell command (RECORD_START/END/TERM, PHOTO_IN_MOVIE, THROUGH_END).

## Stills / exposure / focus / lens

`TAKE_*`, `EXP_*`, `STB_*` (shutter/strobe), `FCS_*` (contrast AF, incl.
movie AF on two cams + lens), `LENS_*` (aperture, flash, focus, firmware
update, focus-limit), `ZOOM` (powered EZ lens), `MEC_ADJUST`, `IMG_*`,
`FACE_*`, `ISEQ_*` (image sequence). Live Bulb / Live Time
(`createTimeLapseMovie`, `setLiveBulbSetting`, `isLiveBulbShooting`) and
interval shooting (`CBS_*INTERVAL_SHOOTING*`) are all here.

## GUI

DMP (Digital Media Professionals) GPU: OpenGL ES 1.x + OpenVG with `…DMP`
extensions (same GPU vendor as the 3DS). GUI framework is the Olympus
"Cmp_*ComponentFactory" / "OlyShell_*" C++ layer (tasks `UI_*`, `OSD_*`,
`DISPLAY`, `EFFECT*`, `TOUCHPANEL`, `C3D_*`). Art filters, panorama, redeye/
shadow/beauty edit, collage, etc. each have a component factory.

## Settings / menu value lists

Descriptor table ~0x7DC49158: 20-byte entries
`{values_ptr, 0, (elem_size<<16)|byte_count, flags, setting_id}`. The timer
menu for Bulb/Time is entry 0x7DC49234 → u16 list `1 2 4 8 15 20 25 30` at
0x7DC473F8 (minutes), setting id 0x800000AE. See README "Bulb/Time limit".

## Firmware update (how a flash actually happens)

- Card path: file `DCOLYMP\E113????.BIN` (8.3 pattern at 0x7DF46D50, e.g.
  `E1131400.BIN`; `tools/install-fw.txt` names E137…, another model) on the
  SD card, boot holding OK;
  front LED on during flash (`tools/install-fw.txt`). The repacked BIN in
  `patched/` is what would go there, renamed.
- Host path: PTP `[TPCFirmup]` vendor ops above, driven by Olympus's updater
  pointed at a fake update server (the 2014 method). Tasks `FIRMUP_CLI/SRV`,
  `LENS_FIRM_UP`, `SCPU_FIRMUP` (sub-CPU), `BC_FIRMUP`, `STB FIRM UP` (flash
  unit). `g_firmup_*` globals hold maker/id/hw/version/serial during the
  transfer; the header the camera validates is maker + model-id (0x1130) +
  hw + version + extension + start_adrs + size, matching the BIN block
  headers oly_fw_manip reads.
