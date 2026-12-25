# Autofocus and auto modes — what's improvable

Short version: unlike the movie-time cap, AF and the auto modes are **not
gated by an artificial limit** you can lift. Their behaviour is genuine
engineering tuning — per-lens calibration tables and image-analysis
thresholds — so there's no clean, safe byte to flip that makes AF "better,"
and a wrong edit makes it hunt or miss. Details below.

## What the E-M10 I already has

Contrast-detect AF, 81 areas, S-AF/C-AF/MF/S-AF+MF, AF target + target-size,
face/eye detect (`FACE_*`), AF illuminator, C-AF **tracking** and an internal
**lock-on** mechanism, release-priority (S-AF and C-AF), zoom tracking, MF
assist. Auto side: iAuto with scene detection (`mdet_iauto_*`, `iFinish`),
Live Guide, Live Composite. Feature-complete for its class.

## C-AF with a Four Thirds lens — a real limit, and it is patched

This one *is* an artificial gate, unlike everything below. An EF -> mFT adapter
with autofocus answers the body as a **Four Thirds** lens, and the body then
takes C-AF away: in the AF Mode list `C-AF` and `C-AF+TR` go grey while `S-AF`,
`MF` and `S-AF+MF` stay. The chain, end to end:

1. The lens's type word reaches RAM `0xa0a650e6 + 2*device` from an askdata
   reply (parser 0x7daa94cc, from the askdata handler 0x7dabb189; 0x0b0a is the
   "nothing mounted" value it is initialised to).
2. `api_rec_Judge_Fourthirds_Lens` (0x7dba1f75 -> 0x7daaa272) returns 1 when
   that word has a bit of **0x0A** (`btst 10`) and is not 0x0b0a, and `isFtsLensMount`
   (`OlyHfwOpeShoot`, 0x7dfdd54c) is that plus
   `api_rec_Get_Lens_DeviceInformation` succeeding.
3. `initFocusModeSubAppModuleFocusChange` (0x7e20f9d0) and
   `checkChangeFocusModeSubAppModuleFocusChange` (0x7e20fa82) pass it to
   `OlyHfwOpeShoot::setAfAreaType` (0x7dfde39f), which writes camprop
   **0x26b = 3** for a Four Thirds lens and 2 for anything else. (That property
   also gates the AF target mode, the visible side effect; see the next
   section.)
4. The settings restriction engine keeps one rule per setting at 0x7dc1700c
   (163 x 20: `{u16 id, u16 alt, groups, u16 ngroups, fn, fn}`), each group
   `{conds, u16 ncond, map, u16 nmap}` with conditions `{u16 camprop, u16 value,
   fn}` and map entries `{u16 from, u16 to}`. The first group whose conditions
   all hold wins; only values that appear as a `to` stay selectable, and the
   setting's own value is replaced by its `to`. Evaluation is
   0x7db6c488 -> 0x7db6c8fc -> 0x7e05383b -> `menu_settings` vt+0x20, and
   `menuvalues_load` (0x7e2d3613) writes the row-disabled array the list
   controller reads at vt+0xC.
5. Still AF mode is setting **0x122** (0x123 is the movie one; values 0 S-AF,
   1 C-AF, 2 MF, 3 S-AF+MF, 5 C-AF+TR). Its group 10 is `if 0x26b == 3`, with
   map 0x7dc06a58 = `{0->0, 1->0, 2->2, 3->3, 5->0}` — C-AF and C-AF+TR are not
   among the `to` values, so they grey out.

`tools/afmode.py` prints all 11 groups of 0x122 and the 3 of 0x123 from either
image. The other ten are Time Lapse, HDR1/HDR2, five take modes, the lens MF
switch (0x257, MF only) and Wi-Fi remote (0x3b66, S-AF and MF only); none of
them is about the lens, so group 10 is the only lens-driven one.

**`patch.py caf-fourthirds`** writes an identity map
`{0->0, 1->1, 2->2, 3->3, 5->5}` into the loaded padding at 0x7DC9E000 and
points 0x122's group 10 (0x7DC06B14) and 0x123's group 2 (0x7DC06B6C) at it —
20 bytes of new data and two pointers. 0x7dc06a58 itself is left alone, so the
Time Lapse / HDR / take-mode restrictions that share it are unchanged, and
0x123's group 1 (`0x26b == 3 and 0x3b6a == 1`, MF only) is also left alone:
0x3b6a is not pinned down and the composite/bulb code reads it.

Verified in em10emu against both images, with the camera forced into the state
by hand on the engineering shell (`:` for the `USR>` set, then
`sdk api B03 599 0` = lens MF switch off, `sdk api B03 619 3` = Four Thirds
lens, `sdk api B11 290 V` = `SettingController::canSettingValue`):

| value | stock | adabit52 |
|---|---|---|
| 0 S-AF | OLY_TRUE | OLY_TRUE |
| 1 C-AF | **OLY_FALSE** | OLY_TRUE |
| 2 MF | OLY_TRUE | OLY_TRUE |
| 3 S-AF+MF | OLY_TRUE | OLY_TRUE |
| 5 C-AF+TR | **OLY_FALSE** | OLY_TRUE |

adabit52 is deliberately **adabit51's own three blocks** with those 29 bytes
changed (27 in the patch's three sites, plus block 00's checksum) and repacked,
not a fresh `build.sh` run: `plugins/build` has been rebuilt since adabit51, so
a fresh run would also swap the plugin loader the camera is running for an
untested one. Unpack the installed build, apply the three edits of
`patch.py caf-fourthirds` by hand, pack, and the flash changes nothing else.
sha256 `e1a25821…b13d5ee0`, VALIDATE OK, all three blocks round-trip identical.

On the camera (2026-10-30): C-AF is selectable with the adapter on. The patch
only removes the menu's refusal.
Whether C-AF is any good through an adapter is the adapter's business: the focus
task has a Four Thirds path of its own (`fcs_lens_FTS_iaf_chg`,
`fcs_lens_fts_set_speed`, the `A0 FF` askdata LAF variant of
`lens-protocol.md` §6.3), which is what S-AF already drives, but a lens that
cannot wobble the way `fcs_lens_mfts_scan_lens_wob` wants will hunt. Olympus
grey it out for its own lenses on an MMF adapter for that reason, so expect
coarse tracking at best and keep S-AF+MF for anything critical.

## All-target AF with a Four Thirds lens — the same gate, one setting over

adabit52 confirmed on the camera (2026-10-30): C-AF is selectable with the
adapter, but AF still needs one target picked. The lens rule has a second
setting: **0xa3**, the AF target mode, where 0 is All
(`CapThr_ThroughImage::selectViewFrameReset MODE_AF_AREA_TYPE_ALL`) and 1 and 2
stay selectable; the firmware does not name 1, 2 and 3. Its group 0 is
`if 0x26b == 3` with map 0x7dc02664 = `{0->1, 1->1, 2->2, 3->1}`, so a Four
Thirds lens turns All into a single target. `setLensAfAreaTypeSubAppModuleFocusChange`
(0x7e20fb7b) goes with it: it puts the frame id 0x55 back to its default when it
finds All on a Four Thirds lens, which is harmless with All in force because
All ignores 0x55, so a single target starts from the default after a lens
change or power-on.

**`patch.py aftarget-fourthirds`** starts rule 0xa3 at group 1 (groups
0x7dc02684 -> 0x7dc02694 and ngroups 3 -> 2 at rule 0x7dc17124). An identity map
in group 0 would be wrong: the first matching group wins, so it would shadow
the movie group behind it (`0x2c == 1`, 3->1). The condition list 0x7dc0265c is
shared with 0x122 and 0x62 and stays as it is.

The limit looks like menu policy, not a focus-task one, with one caveat. The
other reader of the area type, `getAfAreaType` (0x7dfd9002), never sees 3:
`api_rec_Judge_Af_Area_Type` -> `get_afarea` -> 0x7dd7b0f6 is `clr d0; retf` on
this body, so it always answers 0. In the focus task, the callers of
`fcs_lens_type_chk_mfts_enable` (0x7ddac9dc) set speed and timing and none of
the ones read tests the AF area, so nothing found gives All a different path on
this lens. That is a read of the branches, not a run: em10emu has no lens model.

In em10emu with the lens state forced as above, `sdk api B11 163 V`
(0x7e20d86e canSettingValue on 0xa3); movie is `sdk api B03 44 1` first:

| value | stock, adabit52 | adabit53 | adabit53 movie |
|---|---|---|---|
| 0 All | **OLY_FALSE** | OLY_TRUE | OLY_TRUE |
| 1 | OLY_TRUE | OLY_TRUE | OLY_TRUE |
| 2 | OLY_TRUE | OLY_TRUE | OLY_TRUE |
| 3 | **OLY_FALSE** | OLY_TRUE | OLY_FALSE |

The same runs keep C-AF and C-AF+TR at OLY_TRUE (`B11 290 1` and `5`). The shell
wedges about 13 s after boot on stock as well, so each set of checks is its own
short run.

adabit53 is adabit52's own blocks with those two bytes changed and repacked, the
same way and for the same reason as adabit52 (`patched/adabit53.dissected-src`).
The packed BIN differs from adabit52 in three bytes, the third being the block
checksum. sha256 `d8313b19…69febca8`, VALIDATE OK, all three blocks round-trip
identical.

On the camera (2026-10-30, adabit53 flashed, FALLBACK = adabit52): All-target
AF works with the EF-S 18-135 on the adapter. How well it picks the subject
through an adapter is not measured.

## The rest of the Four Thirds lens gates — `patch.py fourthirds-rest`

A scan of all 163 rules: the only groups conditioned on 0x26b
are 0xa3 g0, 0x122 g10, 0x123 g1 and g2, and 0x62 g0. Outside the table, the
only code that tests the lens type directly for behaviour (rather than for the
protocol, or for the focus task's speed and timing) is the movie start at
0x7e0eff41. adabit54 lifts what was left:

- **0x62**: it switches `api_rec_dummy_Start_Continuous_Distance` and is also
  off under HDR and Time Lapse, which looks like Full-time AF, but no label
  ties it to that. Group 0 of 5 is the lens (`{0->0, 1->0}`); the rule now
  starts at group 1 (0x7dc17b78/0x7dc17b7c).
- **0x123 group 1**: lens and 0x3b6a == 1 forced movie AF to MF. 0x3b6a is read
  by `getCompositeState` and `getAfAreaType` and is not pinned down. The group
  takes `caf-fourthirds`' identity map; group 2 behind it has the same one, so
  nothing is shadowed.
- **Movie start** (0x7e0eff41, `entryMOV_RECORDING`): the body calls
  `pCtrLVZoomController->dispNormal()`, which puts a magnified live view back
  to normal, only when Judge_Fourthirds_Lens says no (or with AF tracking on).
  The `bne` at 0x7e0f004b becomes `cb cb` (two nops), so it does for both.

em10emu, lens state forced, against adabit53:

| check | adabit53 | adabit54 |
|---|---|---|
| `B11 98 1` (0x62 on) | OLY_FALSE | OLY_TRUE |
| `B03 15210 1`, then `B11 291 1` (movie C-AF) | OLY_FALSE | OLY_TRUE |
| same, `B11 291 5` (movie C-AF+TR) | OLY_FALSE | OLY_TRUE |
| 0xa3, movie (`B11 163 0..3`) | T T T F | T T T F |

The movie-start change cannot be run there: with no lens model the type word
stays 0x0b0a, so em10emu always takes the native-lens path. adabit54 is
adabit53's blocks with those 10 bytes changed and repacked
(`patched/adabit54.dissected-src`), sha256 `a9862649…7acceec8`, VALIDATE OK,
all three blocks round-trip identical; staged as `patched/card-test35` with
FALLBACK = adabit53. **Not yet tried on a camera.** Whether 0x62 is any use
through an adapter is the adapter's business: if it is Full-time AF, the lens
keeps hunting between shots and draws the battery down.

## Why AF tuning isn't a safe "improvement"

The focus task is driven two ways, both calibration, not limits:

1. **Per-lens LV-focus parameter sets** — 12 dumpers at 0x7DDACDF9…0x7DDB0A11,
   each printing `fcs_act_mode, ap_target, ap_speed, wob_amp, wob_move,
   ofs_time, ofs_move, iaf_target, iaf_speed, iaf_dist …` for one lens group.
   These are the wobble amplitude, scan speed and target offsets the AF uses.
   They are tuned per lens; a value that sharpens one lens makes another hunt,
   and nothing here can be validated without that exact lens on the body.
2. **The `fcs_packet`** the app sends the focus task (dumper 0x7DAF4B4E) —
   `mode_focus, mode_af_area, mode_af_target_size, mode_af_lockon,
   mode_af_lockon_level, mode_relese_priority_saf/caf, mode_af_tracking …`.
   It's assembled from a RAM template (no direct field stores in the image),
   so the fields come from settings + defaults, not a patchable constant.

Editing either blindly is a gamble that degrades AF, so I won't recommend it
as an "improvement." This is the honest finding, same shape as the focus-
bracket one: the knobs are real tuning, not a crippled limit.

## C-AF lock-on level — exists internally, not exposable cheaply

`mode_af_lockon_level` is a real field in all three generation-mates checked
(E-M10 I, E-M5 II, E-M1), but **none of them exposes it as a user menu**
(adjustable C-AF Lock-On arrived on the later E-M1 Mark II). It is set to a
fixed default and consumed by the focus task. Making it a working menu item is
a code-graft (menu component + settings plumbing + validation, with build-
specific absolute addresses) — infeasible as a safe patch, exactly like the
focus-bracket backport (`focus.md`). Changing only its default constant is
possible in principle but (a) I could not isolate the write site — it's
template-copied, and (b) it's a global, unverifiable behaviour change, so it is
not a clean edit either.

## Auto modes

iAuto scene detection and Live Guide are image-analysis code with threshold
constants (`rec_ImgPro_iFinish_calc`, `mdet_iauto_*`). Same category as AF
tuning: the thresholds are engineering calibration, not a limit, and shifting
them blindly changes scene picks unpredictably. Nothing safe to lift.

## The one safe way to *experiment* (no flash)

The focus task has a live debug interface — the `fcs` and `lens` shell commands
(`fcs mov set …`, `lens focus … PLS_OFST`, the `2ND_FCS_*` toggles) let you
poke AF parameters and drive the lens **at runtime, in RAM**, with no flash and
no permanent change (power-cycle reverts). That's the correct place to test any
AF-tuning idea before it could ever justify a firmware edit. It needs the
engineering debug UART, though (opening the camera), so it's a bench activity,
not an everyday one.

## Practical AF improvements that need no firmware at all

- **S-AF + MF** (set the AF mode to `S-AF+MF`): autofocus, then fine-tune on
  the ring with MF assist — the reliable path to critical focus this body
  already offers.
- **Release priority** is already a custom menu (C-AF/S-AF): set it to *focus*
  priority to stop out-of-focus frames, or *release* for responsiveness.
- **AF target size / single-target + C-AF** plus a touch of exposure on the
  subject gets the most out of the contrast-AF hardware.
- For moving subjects, C-AF + tracking is the ceiling of what the contrast-only
  sensor can do; the E-M1's better tracking is its on-sensor phase-detect
  hardware, which the E-M10 doesn't have — so that part can't be ported.

## Verdict

One artificial cap exists and is lifted (C-AF and All-target AF with a Four
Thirds lens, above).
Beyond it, no safe firmware edit meaningfully improves AF or the auto modes on
this body: their behaviour is real per-lens/scene calibration, not a cap, and
the feature-level additions are code-grafts. The gains available are in
settings and technique (above), and — for genuine experimentation — the live
debug shell, which changes nothing permanently.
