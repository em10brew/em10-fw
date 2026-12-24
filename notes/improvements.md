# What can actually be improved

Ranked by usefulness vs. risk. "Verified" = patch builds and re-unpacks with
valid checksums; nothing here is tested on a camera, and flashing is the risky
part (`system.md` → firmware update; ends the eBay return window).

## 1. Movie clip time limit — DONE, verified

`tools/patch.py video-29min` raises the 29-min cap to ~9 h (`README.md`).
Cleanest win: a single, well-understood instruction, no table/UI interaction.
Caveats: 4 GB FAT file-size stop and sensor heat on long clips.

## 2. Bulb / Live Time maximum — editable data, needs a camera to confirm

Menu list for the Bulb/Time timer is id `0x8000AE` at `0x7DC473F8`:
u16 `[1 2 4 8 15 20 25 30]` minutes. Changing the last entries (e.g. 30→60)
is a 2-byte edit each. The value chosen is also exposed over Wi-Fi as the
`bulbtimelimit` camprop, and the Live Bulb/Composite capture path
(`exec_takemotion … starttake … upperlimit`) takes the limit as a parameter —
so there is no obvious separate hard clamp at 30 min in the normal path, but I
could not prove the absence of one without running it. Treat as "likely works,
verify on the body."

## 3. Scripting the camera over Wi-Fi — NO firmware change needed

The firmware embeds its full OI.Share capability descriptor
(`notes/oishare-capability.xml`, served verbatim from `get_commandlist`).
Confirmed in this exact firmware:

- Shutter control: `exec_shutter` (1st/2nd push/release), `exec_takemotion`
  (AF frame assign, `starttake`/`stoptake` with `exposuremin`/`upperlimit`
  for Live Bulb/Composite).
- Live view: `exec_takemisc startliveview` (UDP MJPEG), `getrecview`,
  `getlastjpg`, `ctrlzoom` (drives the EZ lens: wide/tele move/term).
- Settable props (`set_camprop`): `takemode drivemode focalvalue expcomp
  shutspeedvalue isospeedvalue wbvalue artfilter`. Readable/desc also:
  `touchactiveframe noisereduction lowvibtime bulbtimelimit digitaltelecon`.
- File access: `get_imglist`, `get_thumbnail`, `get_resizeimg`
  (1024/1600/1920/2048), `get_unusedcapacity`, `get_dcffilenum`.
- Push status list (`notes` funcidlist): `maxtakenum temperror battempty
  shutspeedvalue focalvalue expcomp wbvalue isospeedvalue contnotstop
  aspectratio focusinfo zoominfo …`.

So an intervalometer, tethered capture, auto-download, and remote Live Bulb
can all be built with the `olympuswifi`/OMD.py libraries against the stock
firmware. This is the recommended path for anything programmatic — no flashing.

## 4. Extra ISO steps / other menu lists — possible, low value

The 275 menu value-lists (`notes/menu-value-lists.txt`) are plain arrays in
rodata, each `{ptr,0,(elem_sz<<16)|bytes,flags,id}`. Confident identifications
from value signatures:

- `0x8000AE` Bulb/Time minutes (above).
- `0x800209` 56×u16 `2000,2050,…` — custom WB Kelvin steps.
- `0x8000EA` 40×u16 `2048 … ` step 85 (256 = 1 EV) — an exposure value ladder.
- the many 15×int16 `[-7..+7]` lists (ids 0x8000D5, 0x800091, 0x800145…) —
  ±7 at 1/3-step controls (EV/WB-fine/filter sliders); `0x800112` ±256 step 42
  is a ±1 EV fine list.
- `0x8001BB` 22×u16 `10,13,16,20,25,30,40,…` — a 1/3-stop-style ladder.
- `0x80009E` 38×u16, `0x800064/0x800125/0x800120` 6× `[0,20,40,60,80,100]`
  (percent sliders), etc.

Editing a list only changes which values the menu offers; the engine still has
to accept the value, so anything outside the sensor/lens's real range is
pointless and unverifiable here. Low priority.

## 5. Not worth it / dead ends

- SCSI mass storage has no usable vendor opcode (all map to the reject stub).
- The 2014 "custom firmware" only changed the INFO screen, the internal camera
  name, and a few ISO values — nothing this firmware can't already do or that
  item 3 doesn't cover better.
- Bluetooth/OBEX tasks exist in the code but there's no BT radio on the E-M10.
- The debug UART/telnet shells (`system.md`) are for engineering, not features;
  the telnet one needs a debug parameter set and a configured AP.

## Bottom line

The one clean firmware improvement is the movie time limit (done). The bulb
limit is a plausible 2-byte menu edit to verify on the body. Everything else
people actually want from an E-M10 "hack" — intervalometer, tethering,
remote/scripted capture, auto-transfer — is already exposed over Wi-Fi and
needs no flashing at all.

## 6. "Higher-end camera" features — what's reachable

The hard rule: firmware edits can only change *limits and values of code that
already exists*. You cannot add a mode whose code (or the hardware it needs)
isn't in the image. Checked by string/symbol presence:

**Not present → cannot add** (no code, and several need hardware this body
lacks):
- Focus bracketing / focus stacking (`FocusBracket`/`FocusStack`: 0 hits) —
  E-M10 II/III, E-M1 feature. Absent.
- High Res Shot (sensor-shift 40/80MP) — absent; also needs the E-M5 II+
  shift mechanism.
- Pro Capture (pre-shutter buffering) — only a `LIVE_BULB_PREPOST_PRO_CAPTURE`
  token, no capture-buffer engine. Absent as a usable mode.
- Keystone / digital shift — absent.
- 4K / C4K video — `4K` hits are UI/string only; TruePic VII + this pipeline
  top out at 1080p. Absent.
- Fully-electronic (0-vibration, truly silent) shutter — this body has only
  mechanical + anti-shock EFC (`AntiShock`, `STB_CURTAIN1_RUN`); no all-
  electronic shutter path. Can't be conjured.

**Already in this firmware** (by design or via Olympus's own later updates —
nothing to add): focus peaking (`Peaking`, 19), Live Bulb / Live Time / Live
Composite (`MODE_EXPOSE_BULB/TIME/COMPOSITE`, `Start_TakeComposite`,
`COMPOSITE_SEC_INFO`), anti-shock EFC, interval shooting + in-camera time-lapse
movie, HDR bracketing, art filters, Movie Teleconverter, 50/60 Hz flicker
handling, histogram/level gauge.

**Reachable as limit/value edits** (same mechanism as the movie-time patch;
each is data, each needs the body to confirm the engine accepts the new value):
- Movie clip length (done, #1) — removes the 29-min cap higher-end bodies lack.
- Bulb/Time maximum (#2) — raise the 30-min menu ceiling.
- Exposure/flash-bracket frame count: `sub_7E106F80` reads the count from
  camprops (AE/HDR id 5, flash id 0x8C); the offered counts (2/3/5/7…) come
  from that setting's menu list, so more frames = extend that list.
- Custom-WB Kelvin range, EV ladders, slider ranges (`menu-value-lists.txt`).
- Movie quality fields: `movie_get_limits` (0x7DE72204) also writes per-mode
  values at struct (12)/(16) (FHD: 6036/4024 & 3136; HD: 3018/2012 & 11904)
  that gate the rate/size table — a plausible but unverified bitrate lever;
  I did not confirm the unit, so treat as experimental only.

**Net:** the genuinely higher-end things people want — focus stacking, High Res,
Pro Capture, 4K — are off the table because the code/hardware isn't there. What
*is* reachable is removing Olympus's artificial *limits* (movie length, bulb
ceiling, bracket count, value ranges) so the body behaves less crippled, plus
full remote/scripted control over Wi-Fi (#3). The movie-length patch is the
only one proven to build clean; the rest are 2-byte data edits to test on the
camera, after the return window, understanding a bad flash can brick it.
