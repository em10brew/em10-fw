# Menu system and the homebrew page

## Strings

UI text is block 01 entry 8 (English; `tools/strings.py ID…` or `-s TEXT`).
The entry is loaded at RAM 0xBFD2A000; its first word points at the id table
(entry +0x1AFF8), one u32 RAM pointer per string id. (The README's
"+0x1AFD8 / 0xBFD2A020" is the same table seen eight entries early; the ids it
names are right.)

## Text descriptors

Menus and screen layouts describe text as `{u16 type, u16 id, u32 ptr}`,
resolved by the GUI text object (0x7E22A8CD handles types 0, 1, 3, 4, 6):

- type 4: string `id` from the table above; ptr is a dummy (0x7E5B1994 in
  the menu, 0x7E59E5C4 in layouts).
- type 1: the 8-bit (ASCII) literal at `ptr`, followed by unit string `id`
  (0xF9 "sec", 0xAF "min", 0x627 "fps"; 0 = "" → plain text). Used for
  numeric option values ("0.3 sec") in both menus and layouts. adabit11 wrote
  these as UTF-16 and the camera showed only the first letter ("H", "B").
- type 3: icon/glyph id.

## Main MENU (component vtable 0x7E5B2B00, ctor 0x7E2EE990)

Root descriptor 0x7E5B2784: `{u16 key, u16 ntabs=6}`, tab names
(0x7E5B2694), tab help (0x7E5B26DC), pages (0x7E5B25EC), footer buttons.

Page records, 0x1C each from 0x7E5B25EC: `{u16 tab, u16 nitems}`, item
labels, item help, `nopts`, option lists, two more words. Item records are
`{u32 item_id, descriptor, ptr}` (12 bytes); option lists are
`{u16 item_id, u16 nvalues, ptr → {u32 value, descriptor, ptr}…}`.

| tab | page | items |
|---|---|---|
| 0 | Shooting Menu 1 | Card Setup 0x17, Reset/Myset 0x8E8, Picture Mode 0x6F, quality 0x0A, Image Aspect 0x10E, Digital Tele-converter 0x22 |
| 1 | Shooting Menu 2 | drive 0x81B, IS 0x127, Bracketing 0x25D, HDR 0x1D8, Multiple Exposure 0x10B, Time Lapse 0x1DE, RC Mode 0xB4 |
| 5 | Setup Menu | date/time 0x14, language 0x3F1, monitor 0x1F, Rec View 0x13, Wi-Fi 0x1390, Menu Display 0x11A, **Firmware 0x824** |

Labels are at 0x7E5B1C34 + 12·n (Setup from 0x7E5B1DC0), help at
0x7E5B1E14 + 12·n (Setup from 0x7E5B1FA0). These tables are only what the
menu draws; what a key does on an item is in the controller tables below.

## Menu code

Names are in `tools/labels.tsv` and the Ghidra project; `tools/menupages.py`
dumps the two tables this section turns on.

**Three layers.** A GUI app keeps a stack of up to eight frames `{class,
state, kind, u16 arg}`. A frame's state object gets every event
(`guiapp_onKey` 0x7E31EE5A → state vtable slot 0); for menus that is
`menustate_onKey` (0x7E322073, vtable 0x7E5C2678), which owns a *menu
control*: a controller (the cursor and key logic) and a data object (fills
the record the screen draws from). `menucontrol_create(kind, arg)`
(0x7E2CB552) builds both from one record:

- kind table 0x7E592F0C, 10 × `{u32 kind, records, u16 count}`;
- records, 24 bytes: `{arg, controller type, controller arg, data type,
  data arg, init callback}`; controller type 0x27 and data type 0x5C mean
  none. Controller types go through `menuctl_create` (table 0x7E593300, 31
  × `{type, ctor}`), data types through `guidata_create` (0x7E59DE78, 86 ×
  `{type, ctor}`).

| kind | records | what it opens |
|---|---|---|
| 0xF | 3 | 0: main MENU (controller 24 `mainmenu`, data 0x35 = the object at 0x7E2EE990); 1: Custom Menu, 2: Accessory Port Menu (controller 25, data 0x36) |
| 0xE | 52 | a menu page: controller 22 (page controller), controller arg = page number below, data 0x2E with the *view's* page number (Picture Mode list is arg 1 → page 3, view page 1) |
| 8 | 204 | single screens: Firmware is arg 0x67 → controller 4 (a list, arg 0x27), data 0x29 (ctor 0x7E2DB281, the provider described under Screens); date/time is 0x61 → controller 15, data 0x23 |
| 3, 0x10, 0x11, 0x12, 0x14, 0x15, 0x1A | 17, 2, 13, 125, 1, 1, 11 | not looked at; 3/0x10/0x11 have data only |

**Events** are u16 codes; the controller base class decodes them in
`menuctl_handleKey` (0x7E2CD1D0, vtable slot 0 of every controller) through
the hash table 0x7E593498 and calls one virtual per key:

| code | slot | key |
|---|---|---|
| 0x9004 / 0x9006 | +0x2C / +0x30 | Up / Down (0x9004 decrements the list index) |
| 0x9008 / 0x900A | +0x34 / +0x38 | Left / Right |
| 0x9032 / 0x9031 | +0x3C / +0x40 | the two dials (which is which not checked) |
| 0x900C, 0x900E, 0x9012, 0x9014, 0x9016, everything else | +0x44 | OK, MENU (back, named from what it does), other buttons; 0x9014 flips the help text on and off (setting 0x1B0) |

Odd codes (0x9005…) are the releases. Auto-repeat is here too: a held key
arms timer 0x219 (`gui_timerStart(id, ms)` 0x7E337A00, delays at obj+0x20/
0x22, enabled per key by the bits at obj+0x1C), whose tick 0xF802 replays the
key; a release stops it. A long OK (obj+0x24) becomes 0x903E. Internal
events: 0x971D refresh, 0xF803 close, 0xF804 and 0x9624 re-validate, 0x9AC6
the tick of the commit blink (timer 0x20A, 10 ms, twice), 0xF801 the end of
the 500 ms (timer 0x217) during which a dial turn that acted as Right is not
taken again.

A handler returns 0 not handled, 1 handled (redraw), 2 value committed,
3 backed out of this controller, 4 leave for another (kind, arg), which the
handler stored first with `menuctl_setNext` (0x7E2CD0A0, globals 0x6045E34C/
E). `menucontrol_handleKey` (0x7E2CB6DC) refreshes the data object on 1 and
hands 2/3/4 up as 1/2/3; `menustate_onKey` pops its frame on 1 or 2 (app
vtable +0xC), and on 3 reads the pair, ends the app if the kind is 0
(`guiapp_checkExit`, returns 0x9625), otherwise pushes a frame for it (app
vtable +8, which goes back to a frame already on the stack for the same
class, kind and arg instead of adding one). The frame's class comes from the 43
`{kind, arg, class}` entries at 0x7E5C2474 (`menustate_nextClass`), default
0 = another menu state; class → ctor is the 9-entry table 0x7E5C2338.

**Main MENU controller** (`mainmenu_ctor` 0x7E2EDA73, vtable 0x7E5B1528):
obj+0x30 is the tab list, obj+0x34 the open tab's page controller, obj+0x3A
whether the cursor is in the page. A tab id maps to a page number through
0x7E5B1478 (tabs 0-5 → pages 43-48). Custom Menu and Accessory Port are not
deeper levels of it: every row of pages 46 and 47 leaves to (0xF, 1) or
(0xF, 2), the tab-menu controller (vtable 0x7E59CB7C), which maps its 14 rows
(0x846-0x850, 0x8EF-0x8F1) to pages 49-62 through 0x7E59CB0C.

**Page controller** (`menupage_ctor` 0x7E2CEF24, vtable 0x7E5997F4;
obj+0x4C level: 1 item list, 2 value popup; obj+0x54/0x58 the two list
controllers). Its key handlers are not virtual but seven pointers in the
object (obj+0x2C…, copied from .data 0x6045E368), so a page can swap them.
`menupage_init` looks the page up in 0x7E595280 (28 pages with their own
init) and otherwise in the **page table 0x7E598C7C**, 73 × 0x24 bytes:

    {u32 page, u32 list type, u32 list arg,
     popups, u16 n,          12 bytes: {u32 list type, u16 item, u16 0, callback}
     right transitions, u16 n,
     ok transitions, u16 n}  24 bytes: {u32 level, u16 item, u16 value,
                                        action, u32 kind, u32 arg, target}

List types are `menuctl_createList`'s (0x7E5933F8): 0 a setting's value list
(arg = setting id, values and enabled flags read through the `menu_settings`
object 0x7E02EC5A), 3/4 an item list (arg = list id, per-list init table
0x7E59BB68), 1/2 another list class (vtable 0x7E59A8EC, not read).

- **Right** (`menupage_onRight` 0x7E2CF401): `menupage_runTransition`
  (0x7E2CFCEF) scans the right transitions for level, selected item and, at
  level 2, selected value. A match with an action calls it and stays unless
  it returns 4; then the pair is the record's (kind, arg), or whatever
  `target(this, &kind, &arg)` writes, and the page returns 4. No match at
  level 1: the item's popup entry opens the value list (list arg = the item
  id, eight ids aliased by the table at 0x7E5996C0) or calls its callback.
- **OK** (`menupage_onOther` 0x7E2CF58A): the same scan over the ok
  transitions; no match → OK goes to the current list. In a value list that
  is `menuvalues_onOther` (0x7E2D477D): `menu_settings->vt[0](value,
  setting, 0)` and return 2, after which the page blinks and closes the popup.
- **Left** closes the popup, or returns 3 at level 1 (back to the tab column);
  **MENU** the same.

So Setup (page 48) is: Rec View 0x13 is the only popup; date/time, language,
monitor, Menu Display and Firmware leave to (8, 0x61/0x62/0x63/0x66/0x67) and
Wi-Fi to (0xE, 0x2D), identically for Right and OK. A new row needs its id in
the tab's item list and label tables, plus either a popup entry (it is a
setting) or a right and an ok transition; an action callback is the hook for
running code without leaving the menu. All of these tables are counted, so
adding an entry means relocating the list and patching the page record's
pointer and count.

**Data object** (`menudata_ctor` 0x7E2EE990, vtable 0x7E5B2B00): given the
controller, its start (`menudata_start` 0x7E2EEA61) runs the seven fillers
listed at .data 0x6045F7AC (title and help, scroll bar, tab icons, item
rows, …) and publishes the result as data id 0x31, 0xE9E bytes at obj+0x137C.
It only asks the controller: slot +4 level, +0x1C the list at a level, and on
a list +4 cursor, +8 count, +0xC row disabled, +0x10 id of row i. The help
text is a separate object (global 0x6045E354, `menuhelp_update` 0x7E2EE799):
timer 0x1F6 shows it 2 s after the cursor settles, 200 ms once it has been
shown.

Not traced: what pushes (0xF, 0) when MENU is pressed in shooting or
playback, the item list class's per-list inits, and the other kinds.

## Screens

The GUI's screen factory (0x7E24FF41) hashes screen ids through
0x7E46C6A0 (`{u32 id, u32 case}`, 234 screens); per-screen layout records are
at 0x7E46C3C4+ (`{u16 id, …, rect table, …}`, 0x2C apart). Setup > Firmware
is screen **0x60C7**: component ctor 0x7E2873AF (vtable 0x7E4D899C), layout
0x87 (descriptors at 0x7E59E5C8: Body, Lens, Flash, Acc, title). Its draw
(0x7E287598) passes row values as data+0x12C+8·i and shows row i only when
the byte at data+0x128+i is 1; keys fall through to the base class (0x7E2873FC
returns -1), so the screen is display-only.

## `homebrew-menu` (tools/patch.py)

Setup > Firmware → **Setup > Homebrew**, opening a page titled
**Homebrew :3** with rows Build `1.4-ada`, Lens (live lens firmware), Clip
(`9h06m` when the build includes `video-29min`, else `29min`), By `ada`. All
text is stored over the `Disp_ImgUpdateScreen` trace messages
(0x7DC5416C–0x7DC54333, printed only at UI debug level ≥ 2): labels as
type-1 ASCII literals, row values as UTF-16 (they go through the screen's own
text calls), so no shared string id changes. Replaces `version-adabit` and `firmware-title` (same bytes);
the default `patch.py` run picks it instead of them.

Build adabit11: `patch.py video-29min menu-bg-paint homebrew-menu`, then
theme, font, icons, labels, tiles, pack → `patched/OLY_E_113_1400_adabit11.BIN`
(sha256 `5de71354…`, VALIDATE OK, all three blocks re-unpack identical).
On the camera (adabit11, 2026-10-05): the Setup item and the page open; the
four values render ("1.4-ada", lens "1.2", "9h06m", "ada"); labels showed one
letter (UTF-16 read as 8-bit, fixed in adabit12); rows 3–4 showed colon and
value but no label. The emulator shows the same page (`emu/keys.py "m d d d
d r d d d d d d o" out.png patched/OLY_E_113_1400.dissected patched/…BIN`)
and why: nothing on this screen is drawn from the layout directly. Its data
provider (0x7E2DB3B7, data id 135, 332 bytes: four 74-byte label records,
four visibility bytes at +0x128, four 8-byte values at +0x12C) asks each
device for its version (body 1, lens 7, flash 12, accessory 9) and fills a
row's label record from the layout's descriptor, its "%X.%X" value and its
visibility byte only when the device answers; the draw (0x7E287598) puts the
record's text on widgets 2–9, the colon widgets 10–13 follow the visibility
byte, the values go on 14–17. adabit12 forced the visibility byte in the
draw, which showed colon and value of a row whose label record was never
filled. adabit13 instead removes the provider's two skips for flash and
accessory (0x7E2DB51F, 0x7E2DB570), so Clip and By are always filled and Lens
shows only with a lens: `tools/build.sh adabit13 video-29min menu-bg-paint
homebrew-menu`, sha256 `5f18365a…`, correct in the emulator, not yet on the
camera.

With `plugins` the page became interactive through the Setup list
controller's key table, and since adabit49 the loader paints the whole page
itself over these rows (plugins.md, Setup > Homebrew); the rows are still
filled, only to make the GUI redraw.

## Picture Mode (setting 0x6F)

Setting records are 20 bytes: `{u32 flags, u32 id | 0x800000, u32 records,
u32 values, u16 bytes of records, u16 record size}`. Picture Mode's is at
0x7DC47DC8: 21 u32 values at 0x7DC382BC (Vivid 0, Natural 1, Muted 2,
Monotone 3, Portrait 5, Custom 6, i-Enhance 7, art filters 8-0x13,
e-Portrait 0x14, Color Creator 0x15) and 21 records of 64 bytes at
0x7DC406CC. A record lists the properties the value sets, in the order of the
setting's property list: word 0 is property 0x6F (the image processor's
mode: 7, 1, 2, 3, 4, 5, 6, 8, 9, 100-109, 119, 120) and word 1 is property
0x2A5 (1 only for Monotone). The current value is found again by building
the record from the stored properties (0x7DB6A7C8) and matching it, so every
value needs a distinct record. Settings 0x1F9 and 0x1FA have their own
copies of both tables (0x7DC38530 / 0x7DC42E0C, 0x7DC38584 / 0x7DC4334C).
A value is only offered if sub_7DB6F7A9 (table 0x7DC18578, 21 entries) finds
its "show this mode" switch; unknown values fall back to 0x7D0, which reads
as hidden.

MENU > Shooting Menu 1 > Picture Mode is `m r d o` in em10emu without a card
(`m r d d o` with one: the cursor starts a row higher); the list wraps.

Where a value is turned into a name or icon, and what `patch.py
picture-modes` extends (copies of each table with the new values appended,
in the block 00 padding at 0x7DCB0000):

| where | table | named by |
|---|---|---|
| MENU list rows | 36-byte option records 0x7E5C9928 `{value, {u16 type, u16 id, ptr} label, ...}`; new labels are 8-bit literals (type 1) | `{ptr, count}` at 0x7E5CB748 |
| control panel cell | `{value, string id}` at 0x7E5A9934 and its copy 0x7E5ABD14 | `mov table,a1; mov 0x15,d1` at 0x7E2E297D / 0x7E2E757C; the cells under it are gated by `cmp 7/0` chains at 0x7E2E295D / 0x7E2E755C |
| live-control strip | icons 0x7E5A5FA8, highlighted 0x7E5A60A4, names 0x7E5A61A0, 12 bytes `{value, u16 type, u16 id, ptr}` | 0x7E5A7EA0 `{icons, hl, count}`, 0x7E5A7EC0 `{names, count}` |
| shooting menu row icon | 0x7E5B1FF4, same 12-byte entries | `{u16 0x6F, u16 count, ptr}` at 0x7E5B257C |
| Right on a list row | page 3's right transitions (see Menu code) at 0x7E595460: level 1, item = value, → (0xE, arg), Natural → arg 4, art filters → 9-20; none for e-Portrait and Color Creator | `{ptr, count}` at 0x7E598CB4, in page 3's record 0x7E598CA0 |
| control panel sharpness/contrast cells | compare chains on the value at 0x7E2E2A7B, 0x7E2E2B36 (first panel) and 0x7E2E765E, 0x7E2E770B (other panel), same shape as the label's | code |
| control panel cell setting ids | six-entry `{value, u16 setting}` tables at 0x7E59D4A4.. (one per cell, count 6 in code), read after the value is fetched into (16,sp) at 0x7E2D97CB | code |

The pages a row opens (descriptors `{u16 page, items, count, title, footer}`
from 0x7E5CB730, 37 of them; page 1 is the list, 2-8 the adjustments of
i-Enhance, Vivid, Natural, Muted, Portrait, Monotone, Custom) list 36-byte
rows `{setting, label, values, count, icon, ...}`: Natural's are contrast
0x78, sharpness 0x79, saturation 0x7A, gradation 0x139. Choosing a mode runs
setting 0x6F's change callback (sub_7DB6EC2F), which hands the value to
sub_7DB71AD3; that copies the mode's own adjustments into the current ones
(properties 7 sharpness, 8 contrast, ...). It only knows the stock values.
A new value is mapped to its base mode (PMBASE in plugins/loader/fw.S) at the
callback, the cell tables and the gates, so it opens, shows and develops with
its base's adjustments. em10emu: the key queue backs up behind list
scrolling, so read results a few seconds after the last key; and em10emu
loads block 00 from the dissected folder, which must be the same build as
the BIN.

**Flat** (value 0x1F, adabit45) is Muted with fixed adjustments. Setting
0x6F's callback hands the value to sub_7DB71AD3(store d0, value d1), which
has sub_7DB71654 read that mode's own settings into 17 words (0 contrast, 1
sharpness, 2 saturation, 3-4 two that only Monotone and Custom have, 5
gradation, 6-7 two more per-mode ones, 8-16 the art filter's type and
variants) and stores them as the current ones: properties 8, 7, 0x3B, 0x82,
0x83, 0x69, 0x2EC, 0x133, 0x16A, .... `_tr_pmadj` overwrites words 0-2 with
-2 and word 5 with 1 for Flat. The adjustment settings hold the menu's numbers as signed words;
gradation is 0 Low Key, 1 Normal, 2 High Key, 3 Auto as a setting and
-1/0/+1 with an Auto flag as property 0x69 (records at 0x7DC47E68). Flat
has no Right transition, and it is left out of the control panel's cell
gates and of `_tr_cpcell`'s mapping, which is what kept the adjustment cells
empty for the Splash entries before adabit36. In Japanese the stock Muted is itself
called "Flat"; the new entry is the last of the list. em10emu
(`plugins/test/hooktest.py flat`): the entry is offered, selecting it stores
property 0x2A5 = 0x19 and contrast, sharpness, saturation -2. The menu
there takes no keys after a Picture Mode change, so the control panel with
Flat chosen has not been seen. Not yet on a camera.

New string ids 0x957.. go into every language entry of block 01 (all point
at one UTF-16 text each). New entries borrow Monotone's "M" icons. Tables in
the padding must be word aligned: an entry read at a 2-byte boundary works
in em10emu only because it reports instead of faulting (EMU_MISALIGN=stop).
Still drawn by code with no table: `sub_7E24DBF5(colorTone d0, flag d1)`,
the "GUI App picmode" label switch for playback info screens (colorTone
1-22), fed from the file's own metadata (the movie info caller at
0x7E24B725 maps a stored mode to it): a Splash picture shows as Natural
there until the capture writes something to tell them apart.
