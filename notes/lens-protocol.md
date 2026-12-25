# The Micro Four Thirds lens communication protocol, as the E-M10 implements it

Reverse engineered from the E-M10 (Mark I) v1.4 image alone — no bus capture,
no lens on a scope. Everything below is either read directly out of the code
(addresses given) or quoted from the firmware's own engineering debug shell,
which carries an unusually complete `lens` command with per-field usage text.
Where I am inferring rather than reading, it says so.

Two devices sit on the mount bus: the **lens** (device 0) and an **adapter**
(device 1) — the Four Thirds adapter (MMF-n) is a first-class peer with its
own ID, firmware version and data pages, not a passive tube.

Companion notes: `subsystems.md` (where the lens sits among the tasks),
`focus.md` (the focus primitives as a feature), `system.md` (memory map,
GPIO block, debug shells).

**The protocol in one paragraph.** The body powers the mount, handshakes on two
GPIO lines, and then runs a synchronous serial link at 500 kbit/s — or faster,
if the lens says it can — through a dedicated peripheral at 0x9BB00000. Every
exchange is one 4-byte command (`Type`, `Code`, `Param1`, `Param2`) with an
optional body of up to 129 bytes in either direction. `Type`'s high nibble
picks one of ten transfer formats and its low nibble the protocol generation;
`Code` is the operation. The body reads the lens's whole character — focal
lengths, aperture range, encoder divisions, distortion and shading
coefficients, IS and MTF tables, capability flags — as a set of numbered
"info pages", and then drives focus, aperture and zoom with one composite
command per video field.

## 1. Code map

| region | what |
|---|---|
| 0x7DAA_xxxx | lens task, request posting, per-device state, capability accessors |
| 0x7DAAF–0x7DAB5 | the `lens` debug-shell subcommands |
| 0x7DAB8093 | central request gate (state checks, "is this legal now") |
| 0x7DAB8E69 | class → command-builder dispatch |
| 0x7DAB9000–0x7DABC400 | the command builders: one per request class, plus their reply-chained follow-ups (27 submit sites in all) |
| 0x7DAC0000–0x7DAC6FFF | the SSC transaction layer and the MEC2 register driver |
| 0x7DBC3D00–0x7DBD6900 | all the lens strings: debug help, dumpers, tables |
| 0x7DBD3680, 0x7DBD3780, 0x7DBD3B68 | the aperture / focus / type-0xF0 mode tables |
| 0x7DBD533C–0x7DBD54B6 | the per-group electrical timing matrix |
| 0x7DBD54EC, 0x7DBD556C | the type → transfer-format tables |

The one function the firmware's own debug strings tie to a source file is
0x7DAC2922, from **`lens_mec2.h`** (`"please set LENS_MEC2_DEBUG_ENABLE:1 in
lens_mec2.h"`). MEC2 is Olympus's name for the mount-communication block; the
shutter's mechanics controller at 0x9BA00000 (`emu/mec.c`) is a different
peripheral despite the similar name.

## 2. Physical layer

### 2.1 The MEC2 register block — 0x9BB00000

Not in `system.md`'s memory map before this; the whole driver is in
`disasm/c/7dac.c`, and nothing outside 0x7DAC_xxxx touches the block.
Set-up is 0x7DAC122C: `FUN_7d9e3b7d(0x7DAC1569, 3, 3)` registers the handler
on **IRQ 3**, then two module-clock enables (`FUN_7d9ebbfd(1,0,4)` and
`(1,0,0x10)`).

| reg | role | evidence |
|---|---|---|
| +0x00, +0x04 | bus enable / restart. `+0x04 = 0x11` re-arms after a byte; both cleared to abort | 0x7DAC1275, 0x7DAC1A25, 0x7DAC1675 |
| +0x08 | interrupt status, read-modify-write-back to clear | 0x7DAC1569 |
| +0x0C | interrupt enable — always `0x11101133` | 0x7DAC142E, 0x7DAC232F |
| +0x10 | command timing: five 4-bit fields from a 5-byte array (shifts 0,4,8,12,16) | 0x7DAC1275 |
| +0x14 | receive block count (1 when a reply is expected, 0 when not); counts down, zeroed when drained | 0x7DAC1E36, 0x7DAC1675 |
| +0x18 | "last block" marker, set when +0x14 reads 1 | 0x7DAC1A25 |
| +0x1C | receive destination address | 0x7DAC1E36, 0x7DAC238E |
| +0x2C | **bit-clock divider** for this device (§2.2) | 0x7DAC1B3F |
| +0x30 | transfer mode/format, chosen by command type (§5) | 0x7DAC1C75… |
| +0x34 | **GO**: write 1 to start a transfer, 0 to stop | 0x7DAC142E |
| +0x38 | descriptor +0x14 (0 in every path I found) | 0x7DAC1BA2 |
| +0x3C | received byte count | 0x7DAC225B |
| +0x40 | write byte count (sent as count+1 for `F0 70/73/74/60/63/64` and `90 95/97`) | 0x7DAC2173 |
| +0x44 | **the command word**: type, code, prm1, prm2 packed little-endian | 0x7DAC1BA2 |
| +0x50 | receive length for high-speed reads (0 = default) | 0x7DAC1BA2 |
| +0x54 … +0xD4 | write data buffer, 4 bytes per word, 128 bytes | 0x7DAC2173 |
| +0x1AC | the 129th write byte | 0x7DAC2173 |
| +0xD8 … | receive data buffer, byte-addressable | 0x7DAC225B |
| +0x158 | clock/format config — always `0x03E700BF` | 0x7DAC1BA2, 0x7DAC232F |
| +0x15C … +0x184 | eleven timing registers, loaded per command group (§2.3) | 0x7DAC2015 |
| +0x190, +0x194 | set from the group handler's byte and 0 | 0x7DAC1BA2 |
| +0x198, +0x19C | the two autonomous poll channels, device 0 and 1 (§9) | 0x7DAC2820 |
| +0x1A4, +0x1A8 | `0x15060000` and `2` on every command | 0x7DAC1BA2 |

**Interrupt status bits** (0x7DAC1569, 0x7DAC16AA, 0x7DAC16E4):

| bit | meaning |
|---|---|
| 0x00000001 | error → result bit 0 |
| 0x00000002 | error → result bit 1 (the retryable one, §7) |
| 0x00000010 | poll channel 0 (lens) finished → its callback |
| 0x00000020 | poll channel 1 (adapter) finished → its callback |
| 0x00000100 | error → result bit 2 |
| 0x00001000 | error → result bit 3 |
| 0x00100000 | transfer phase complete |
| 0x01000000 | all data transferred |
| 0x10000000 | write-buffer drained; re-arm +0x04 |

`0x1103` is therefore the error mask and `0x1100000` the completion mask;
the handler clears with `0x11111103` / `0x11111133`.

### 2.2 Bit clock — negotiated, 500 kbit/s until the lens says otherwise

0x7DAC154D generates the divider: the requested rate is clamped to 12000 and
the register value is `ceil(96000 / rate) - 1`. The reference is therefore
**96 MHz** and the ceiling **12 Mbit/s**.

The rate is not fixed — it is read out of the device. Each device has a
two-`u16` record at `0x606BB3C2 + 4·dev` (returned by `FUN_7DAAA2A9`): `[0]`
the rate, `[1]` the divider. 0x7DAC1B3F writes `[1]` into `+0x2C` before every
transfer, so the clock is re-selected per device, per command.

- On reset, and whenever a device is (re)initialised (0x7DAA67C2, 0x7DAA6807),
  the version word is forced to `0x0B0A` and the rate to **500**, i.e. divider
  191.
- When the `LENS_INFO_FOURTHIRDS` page comes back, 0x7DAA94CC takes the
  device's own declared rate out of it and recomputes the divider. The payload
  starts `u16 version` (bytes 0–1, little-endian) then `u16 kbps` (bytes 2–3);
  `kbps` is the firmware's own name for the field. Version `0x0B0A` is the
  legacy Four Thirds value and keeps the 500 default, anything else uses the
  declared `kbps`.

So a lens is addressed at 500 kbit/s until it has reported its capability, then
at whatever it asked for, up to 12 Mbit/s. What `+0x158 = 0x03E700BF` encodes
on top of that (framing, setup/hold) I did not decode.

### 2.3 Per-group timing matrix — 0x7DBD533C … 0x7DBD54B6

0x7DAC2015 loads +0x15C…+0x184 from twenty-one parallel 9-entry `u16`
tables, 0x12 bytes apart, indexed by the command group (§5). `CONCAT22(hi,lo)`
in the decompilation means the second table is the register's high half.

| register | low half | high half |
|---|---|---|
| +0x15C | computed command time | caller's arg |
| +0x160 | 0x7DBD5360 | 0x7DBD5396 |
| +0x164 | caller's arg | — |
| +0x168 | 0x7DBD53A8 | 0x7DBD53BA |
| +0x16C | 0x7DBD53CC | 0x7DBD53DE |
| +0x170 | 0x7DBD53F0 | 0x7DBD5402 |
| +0x174 | 0x7DBD5414 | — |
| +0x178 | 0x7DBD5426 | 0x7DBD5438 |
| +0x17C | 0x7DBD544A | 0x7DBD545C |
| +0x180 | 0x7DBD546E | 0x7DBD5480 |
| +0x184 | 0x7DBD5492 | 0x7DBD54A4 |

Groups 0–5 come from the type's high nibble (§5); groups 6–8 are the extra
ones types 0xF0 and 0x90 select per command code, and they line up with the
data direction: **6 = no body, 7 = DATA-OUT, 8 = DATA-IN**. Values by group:

```
0x533C comtime    600  250  250  400  250  250    400  250   250
0x534E rxlen        1    3    1    1    1    1      3    3     3
0x5360              1    1    1    1    1    1      1    1     1
0x5372 a3           0    1    0    0    1    0      0    1     0
0x5384              0    0    0    0    0    0      0    0     0
0x5396              0    0    0    0    0    1      0    0     0
0x53A8              0    0    0    0    0    1      0    0     0
0x53BA              0    1    0    0    0    0      0    0     0
0x53CC              0    1    0    0    0    0      0    0     0
0x53DE              0    0    0    0    0    0      0  200     0
0x53F0              0    0    0    0    0    0      0    1     0
0x5402              0    0    0    0    0    0      0    0   200
0x5414              0    0    0    0    0    0      0    0     1
0x5426              8    8    8 1000    0    8      8    8     8
0x5438              0    8    0    0    0    0      0    0     0
0x544A              0    0    8    0    0    0      0    0     8
0x545C              0    0    0    0 1000    0      0   12     0
0x546E             50   50   50   50   50   50     50   50    50
0x5480             20   20   20 1040 1160   20     20   30    40
0x5492              0 3005 1000    0    0  153      0 1727  5416
0x54A4              0  328    0    0    0   20      0 1040    19
```

The 0x533C row overrides to **750** for any type-0xD0 command (0x7DAC1E0F).
The debug log prints these as microseconds (`comtime [us]`), so µs is the
natural reading; I have not confirmed the register's own unit.

### 2.4 Mount pins

GPIO pin ids, through the block at 0x9B800000 and the pin table at
0x7D998364 (`emu/gpio.c`): `FUN_7D9E0FFC(pin,v)` writes, `FUN_7D9E0FE1(pin)`
reads, `FUN_7DAC27CC(0,dir,pin,v)` configures.

| pin | role | evidence |
|---|---|---|
| 0x14 | lens-mount detect switch (1 = lens present); reported as key 0x121C | `emu/gpio.c:81` |
| 0x3A | lens power enable — 1 to start the session, 0 to end it | 0x7DAC5B60, 0x7DAC1AB4 |
| 0xA5 | input from the device; the handshake/ready line polled during connect | 0x7DAC5C41, 0x7DAC5CFB |
| 0xA6 | strobe/select for the **lens** | 0x7DAC5C41, 0x7DAC1B3F |
| 0xA7 | strobe/select for the **adapter** | 0x7DAC1B3F, 0x7DAC1953 |
| 0xA8, 0xAA | the serial data/clock pair | 0x7DAC1B3F, 0x7DAC1AB4 |

Before a transfer 0x7DAC1B3F switches 0xA6-or-0xA7, 0xAA, 0xA8 and 0xA5 to
mode `0xFFFFFFF1` (peripheral/alternate function); after it 0x7DAC1953 and
0x7DAC1AB4 put them back to mode 1 (GPIO) and drive them low. Which of 0xA8
and 0xAA is clock and which is data I could not tell apart from the code —
they are always configured together.

## 3. Frame format

The firmware's own vocabulary, from `lens flash comm [mode] [type] [code]
[prm1] [prm2] [data]` and `lens com : set command type and command cord and
parameter`:

```
  ┌────────┬────────┬────────┬────────┐
  │  Type  │  Code  │  Prm1  │  Prm2  │   → 0x9BB00044, one 32-bit write
  └────────┴────────┴────────┴────────┘
     byte0    byte1    byte2    byte3

  then, depending on the command:
    DATA-NONE  (dn)   nothing more
    DATA-OUT   (dout) N bytes body → lens   (+0x40 count, +0x54 buffer, +0x1AC)
    DATA-IN    (din)  N bytes lens → body   (+0x3C count, +0xD8 buffer;
                                             armed via +0x14 and +0x1C)
```

**Type** is the group: the high nibble selects the transfer format, the low
nibble selects a variant (mostly a protocol generation — see §4.3). Only
0x6_ through 0xF_ exist; the dispatch at 0x7DAC1BA2 range-checks
`0x5F < (type & 0xF0) < 0xF1` and falls through to the default otherwise.

Writes (DATA-OUT) all take one path: 0x7DAC2173 puts the length in +0x40 and
packs the body four bytes per word into the buffer at +0x54, with a 129th byte
at +0x1AC — so **129 bytes is the largest body the hardware path can carry**.
It runs only for the data-out commands: type 0x6_, `F0 70/73/74/60/63/64` and
`90 95/97` (0x7DAC1531, its only call site, gates on exactly those).

Reads (DATA-IN) are armed by 0x7DAC1E36, which sets +0x14 = 1 and +0x1C to the
destination address for exactly the groups that return data — 0xB_, 0x7_, 0xC_,
0x8_, plus `F0 75/77/65/67` and `90 93/94/90/96` — then forces +0x14 back to 0
for `70 C8` and for a split 0xB0 transfer. 0x7DAC225B afterwards copies the
reply out of the +0xD8 staging buffer into the caller's buffer, with the length
decided per command:

| command | bytes delivered |
|---|---|
| type 0xCx, 0x8x; 0xF0 with code 0x75/0x77/0x65/0x67; 0x90 with code 0x90/0x96 | `+0x3C − 1` |
| type 0xD1, 0xD2, 0xD3 | 4, fixed |
| 0xF0 with code 0x70/0x73/0x74/0x60/0x63/0x64 | 1 |
| everything else | `+0x3C` |

## 4. Transaction layer

### 4.1 The two structures

A caller posts a **lens request** (0x68 bytes from the lens pool,
`lens_req_alloc` 0x7DAC29B7, queued by `lens_req_post` 0x7DAA5FC4):

| off | field |
|---|---|
| +0x00 | the caller's own request block |
| +0x04 | reply handler |
| +0x08 | `u16` **class** (0–10, §4.2) |
| +0x0A | flags |
| +0x0C | `s16` mode / sub-command |
| +0x0E | `u16` value |
| +0x10 | pointer to the parameter block (= caller's +0x0C) |
| +0x14 | `s16` status, filled in on completion |

The class builder turns that into a **command block** (0x2C bytes) and submits
it with `FUN_7DAC554A`:

| off | field |
|---|---|
| +0x00 | back-pointer to the lens request |
| +0x08 | reply handler |
| +0x0C | `u16` device: 0 = lens, 1 = adapter |
| +0x0E | `s16` transfer kind: 0 ordinary command, 1 connect, 2 disconnect |
| +0x12 | **Type** |
| +0x13 | **Code** |
| +0x14 | **Prm1** |
| +0x15 | **Prm2** |
| +0x1C | receive buffer (set by `FUN_7DAA6C07`) |
| +0x20 | write length |
| +0x24 | write buffer |

Only one command block is in flight at a time (`0x606C4CC8`); a second
submission faults with 0x1400F002. `FUN_7DAC5802` then branches on the kind,
and for an ordinary command 0x7DAC5848 re-packs the block into the **SSC
descriptor** (0x34 bytes) that the MEC2 driver reads through the global
`0x606BB974`:

| off | from | field |
|---|---|---|
| +0x00 | — | back-pointer to the command block |
| +0x04 | — | completion callback, 0x7DAC5A5D |
| +0x08 | blk +0x0C | `u16` device |
| +0x0A | blk +0x12 | Type |
| +0x0B | blk +0x13 | Code |
| +0x0C | blk +0x14 | Prm1 |
| +0x0D | blk +0x15 | Prm2 |
| +0x0E | — | receive length: 1, or the device's high-speed byte count → +0x50 |
| +0x10 | — | the device's high-speed time, or 1 |
| +0x12 | — | extra 16-bit field from 0x7DACA502, for `C1 80`, `81 E3` and `D1 AD` only |
| +0x14 | — | 0 → +0x38 |
| +0x15 | — | receive block count, 1 → +0x14 |
| +0x18 | blk +0x1C | receive destination → +0x1C; **must be 64-byte aligned**, otherwise fault 0x1400F004 |
| +0x1C | blk +0x20 | write length → +0x40 |
| +0x20 | blk +0x24 | write buffer |
| +0x24 | — | received length (written back) |
| +0x28 | blk +0x1C | where 0x7DAC225B copies the reply |
| +0x30 | — | split/continued flag, set for `B0 A1` and `B1 A1` |
| +0x32 | — | measured command time (written back) |

### 4.2 Request classes

Dispatched by 0x7DAB8E69 on the class word at request +0x08:

| class | builder | what it does |
|---|---|---|
| 0 | 0x7DAB8FF9 / 0x7DAB8FA3 | session: mode 0 → disconnect (kind 2), mode ≠ 0 → connect (kind 1) |
| 1 | 0x7DAB9042 | type 0xA0, code 0xB1 (mode 0) or 0xB0 |
| 2 | 0x7DAB9128, 0x7DABA5C9 | **aperture** (§6.2) |
| 3 | 0x7DAB98F2 | **focus** (§6.1) |
| 4 | 0x7DABAEAA | lens stop / wake: type 0xB0 or 0xB1, codes 0xA0, 0xD0, 0xF2, 0xFE, 0xFF |
| 5 | 0x7DABB189 | **askdata** — every data read (§6.3) |
| 6 | 0x7DABB8E9 | type 0xD1 code 0x00, no parameters |
| 7 | 0x7DABBBDF | type 0xF0 block group (§6.5) |
| 8 | 0x7DABBF28 | type 0xF0 codes 0x78–0x7E, bulk data (§6.5) |
| 9 | 0x7DABC07E | **lens firmware flash** (§6.4) |
| 10 | 0x7DABC2B3 | **raw passthrough** — Type/Code/Prm1/Prm2 straight from the caller |

Class 10 is the escape hatch and the most useful single fact here: the caller
hands over four bytes at parameter-block +0x0C…+0x0F verbatim, plus a mode
(0/1/4 = no body, 2/3 = body with a length at +0x10 and buffer at +0x04).
That is the path `lens com` and `lens flash comm` use, and it can emit any
frame the hardware can.

### 4.3 Type low nibble = protocol generation

Most builders pick between two type bytes that differ only in the low nibble:

- `0xB0` vs `0xB1`, `0xC0` vs `0xC1` — `0x_1` when either
  `FUN_7DAAA272(dev)` or `FUN_7DAA80F9(dev)` is true.
- `FUN_7DAA80F9(dev)` is the device's **high-speed transfer enable**, one of
  the three fields of the `LENS_HIGH_SPEED_TRANSFER_DATA` page
  (`enable`, `byte`, `time`; accessors 0x7DAA80F9 / 0x7DAA80D8 / 0x7DAA80E7
  over a 6-byte-per-device array at ~0x606BB450).
- `FUN_7DAAA272(dev)` tests the device's **Four Thirds version** word
  (`u16` array at 0xA0A650E6, the `LENS_INFO_FOURTHIRDS.version` field):
  false for exactly `0x0B0A`, otherwise true if a bit of 0x0A is set. 0x7DAAA291 reports the same word, mapping `0x0B0A` → `0x1000`.

So `0x_0` is the old Four Thirds generation and `0x_1` the newer/mFT one, and
`0x0B0A` is a specific legacy version the firmware special-cases throughout.

### 4.4 Timeouts

Set in 0x7DAC5848 as a software watchdog (`FUN_7D9E3D68`, milliseconds):

| condition | timeout |
|---|---|
| ordinary command | 1500 ms |
| after a 0xB0/0xB1/0xB2/0x70 command has been issued | 3500 ms |
| type 0xF0 or 0x90 (flash) | 31000 ms |

## 5. Transfer format per command group

0x7DAC1BA2 hashes `type & 0xF0` through the table at **0x7DBD54EC**
(`{key = group − 0x5F, handler}`) and the handler writes +0x30:

| type | +0x30 | group index |
|---|---|---|
| 0x6_ | 0x2621 | 5 |
| 0x7_ | 0x3721, but **0x0021** for exactly `70 C8` | 1 |
| 0x8_ | 0x0421 | 2 |
| 0x9_ | per code, see below | 0, 1, 2, 7, 8 |
| 0xA_ | 0x0021 | 0 |
| 0xB_ | 0x3721, or 0x0021 when the split flag is set | 1 |
| 0xC_ | 0x0421 | 2 |
| 0xD_ | 0x0021 and index 3 for `D0`, else 0x0051 and index 4 | 3 / 4 |
| 0xE_ | 0x0021 | 0 |
| 0xF_ | per code, see below | 0, 6, 7, 8 |
| connect probe | 0x0007 | — |

(The two selectors are swapped relative to what their addresses suggest:
0x7DAC1F8E handles type 0x90 and 0x7DAC1F35 type 0xF0.)

**Type 0x90**, by code (0x7DAC1F8E):

| code | +0x30 | group |
|---|---|---|
| 0x91, 0x92 | 0x0021 | 0 |
| 0x93, 0x94 | 0x3721 | 1 |
| 0x90 | 0x0421 | 2 |
| 0x95, 0x97 | 0x5821 | 7 |
| 0x96 | 0x9421 | 8 |
| other | unchanged | 0 |

**Type 0xF0**, through the table at **0x7DBD556C** indexed by `code − 0x60`,
covering codes 0x60–0x77 (0x7DAC1F35). The adapter's 0x6x codes and the lens's
0x7x codes map identically, which is further evidence they are the same
operations on the two peers:

| code (adapter / lens) | +0x30 | group | direction |
|---|---|---|---|
| 0x61/0x71, 0x62/0x72, 0x66/0x76 | 0x0021 | 6 | no body |
| 0x60/0x70, 0x63/0x73, 0x64/0x74 | 0x5821, and +0x190 = 1 | 7 | DATA-OUT |
| 0x65/0x75, 0x67/0x77 | 0x9421 | 8 | DATA-IN |
| 0x68–0x6F, and anything outside 0x60–0x77 | unchanged | 0 | — |

0x7DAC238E (a 0x0003 mode) and 0x7DAC232F (0x0007) are the two fixed set-ups
used for the connect/probe paths.

## 6. The command catalogue

### 6.1 Focus — class 3

Jump table at **0x7DBD3780**, 64 slots, open addressing on `(mode + 1) & 0x3F`.
`B` below is 0xB0 or 0xB1 per §4.3; modes are the `LENS_FOCUS_MODE_*` names
the shell prints.

| mode | name | Type Code |
|---|---|---|
| 0x0000 | RESET | `B A0` |
| 0x0001 | DEF_AF | `B A1` (split transfer; extra payload when 0x7DAAA272 = 1) |
| 0x0002 | PLS_ABS | `B A2` |
| 0x0003 | DST_ABS | `B A3` |
| 0x0004 | PLS_OFST | `B A4` |
| 0x0008 | LIMIT | `B AA` |
| 0x000A | DEF2PLS | `B AC` |
| 0x000B | ASK_LD_PLS | `B AD` |
| 0x000C | — | `B0 F2` |
| 0x000D | W_CONTAP_APX_ABS | `B2 D1` |
| 0x000E | W_CONTAP_APX_RST | `B2 D2` |
| 0x000F | W_CONTAP_OPN | `B2 D7` |
| 0x0010 | CAF_LIMIT_TIME | `A0 40` |
| 0x0011 | — | `A0 D0` |
| 0x0013 | — | `A0 D2` |
| 0x0014 | — | `A0 D4` |
| 0x0015 | — | `A0 D5` |
| 0x0017 | CONTLD_SET_NEAR_LD | `A0 B8` |
| 0x0018 | CONTLD_SET_FAR_LD | `A0 B9` |
| 0x0019 | CONTLD_SET_DST_LD | `A0 BA` |
| 0x001A | CONTLD_SET_NEAR_LD_DEF | `A0 B6` |
| 0x001B | CONTLD_SET_FAR_LD_DEF | `A0 B7` |
| 0x0040 | ASK_AFL_LD_PLS_C | `C1 A0` |
| 0x0060, 0x0061, 0x0063, 0x0066 | SET_ACT_LV family | built by 0x7DABA381 (§8) |
| 0x0064 | — | 0x7DAB9D30 |
| 0x0065 | — | 0x7DAB9C88 |
| 0x0800 | DEF_OBJ | `D1 A7` |
| 0x0801 | PLS_OBJ | `D1 A8` |
| 0x0802 | SCAN_DP | `D1 AC` |
| 0x0803 | — | `D1 AD` |
| 0x1000 | DEF_OBJ_RE | `D0 A7` |
| 0x1001 | PLS_OBJ_RE | `D0 A8` |
| 0x1002 | DEF2PLS_RE | `D0 A9` |
| 0x8000–0x8007 | LAF_CHG, LAF_SET_SPEED, LAF_ASK_STS, LAF_CONT_NEAR, LAF_CONT_FAR, LAF_SCAN_NEAR, LAF_SCAN_FAR, LAF_ASK_POS | 0x7DAB9E7D… (0xA0/0x70 family) |

Two modes the help text lists are **not in this build's table**: `0x00F0`
SET_INIT_ACT_LENS and `0x1003` ASK_LD_PLS_RE. Their hash slots are empty, so
they return 0x6502. The help is shared across bodies.

`lens focus [command] [value]`: for DST_ABS the value is a distance in mm and
the posting code divides it by 5 (0x7DAC0AB2); `0xFFFFFFFF` means infinity.
PLS_OFST (0x0004) is the relative pulse move the plugin loader's
`api->focus_step()` and `exec_focus.cgi` already use (`focus.md`).

Reply fields, as the shell's dumper names them: `STATUS`, `RESULT`, `ZM_ENC`,
`FC_ENC`, `OBJ_DST`, `AF_POS`, `POS_TIME`, `STATE`, `LD_PLS_DEF`, `RECV_LDP`,
`S_AMOUNT`, `RECV_ZMENC`, `PREDICTION_INFOCUS`.

### 6.2 Aperture — class 2

Jump table at **0x7DBD3680**, 32 slots, `(mode + 1) & 0x1F`. `B` is 0xB0/0xB1
per §4.3. Prm1/Prm2 are the 16-bit `av_target`.

| mode | name | Type Code |
|---|---|---|
| 0x000 | — | `B D0` |
| 0x001 | OPEN | `B D7` |
| 0x021 | AV_ABS | `B D1` |
| 0x022 | AV_ABS_RESET | `B D2` |
| 0x024 | — | `B DC` |
| 0x025 | — | `B DD` (+ reports the high-speed flag) |
| 0x031 | AV_ABS_RESET_DS | `B D2` |
| 0x032 | AV_ABS_RESET_SHDS | `B D2` + deferred callback |
| 0x033 | AV_ABS_DS | `B D1` |
| 0x034 | AV_ABS_SHDS | `B D1` + deferred callback |
| 0x041 | — | `A0 AE` |
| 0x800 | — | `D1 D1` |
| 0x801 | — | `D1 D2` |
| 0x803 | — | `D1 DC` |
| 0x804 | — | `D1 DD` |
| 0x805 | — | `D1 AE` |
| 0x806 | — | `D1 DE` |
| 0x811 | — | `D1 D2`, phase 1 |
| 0x812 | — | `D1 D2`, phase 2 + callback |
| 0x813 | — | `D1 D1`, phase 1 |
| 0x814 | — | `D1 D1`, phase 2 + callback |

`LENS_APERTURE_MODE_STOP` (0x50) is in the help but not in this table — same
story as the focus gaps.

For some modes 0x7DAB8E69 diverts to a second builder, 0x7DABA5C9, when
`FUN_7DAAA9BA(mode)` is non-zero. That one runs a short pre-sequence first:
`A0 A0`, then `A0 B8` or `A0 B9` depending on a flag, before the aperture
command proper, and retries up to three times if the lens is still connected
(`0x606BB7B4` is the retry counter).

Reply fields: `STATUS`, `AV_TARGET`, `AV_EFFECT`, `ZM_ENCODER`, `LENS_STATUS`,
plus a shading status/data pair.

### 6.3 Askdata — class 5, the whole read side

0x7DABB189, a flat switch on the `LENS_ASKDATA_MODE_*` number. `C` = 0xC0/0xC1
by high-speed only; `C'` = 0xC0/0xC1 by either test; `B` = 0xB0/0xB1.
Prm1/Prm2 default to the request's `value` as `prm2<<8 | prm1`.

| mode | name | dev | Type Code |
|---|---|---|---|
| 0x00 | ALLRESET | 0 | `B0 F2` |
| 0x01 | 43RDSVER | 0 | `C F6` |
| 0x02 | FIRMVER | 0 | `C' F8` |
| 0x03 | CONFDATA | 0 | `C' F9` |
| 0x04 | SHADING | 0 | `C' FA` |
| 0x05 | LENSSTOP | 0 | `B FE`, prm 0,0 |
| 0x06 | CHANGESPEED | 0 | `A0 F5` |
| 0x07 | DATAB | 0 | `C2 F3` |
| 0x08 | LAF | 0 | `A0 FF` with an adapter under 0x1400 focal, else `8_ 12` |
| 0x09 | HIGH_SPEED | 0 | `C0 F4` |
| 0x10 | STATUS_A | 1 | `C' E1` |
| 0x11 | BUF_A | 1 | `A0 E2` |
| 0x12 | 43RDSVER_A | 1 | `C E6` |
| 0x13 | FIRMVER_A | 1 | `C' E8` |
| 0x14 | CONFDATA_A | 1 | `C' E9` |
| 0x15 | CHANGESPEED_A | 1 | `A0 EB` |
| 0x16 | HIGH_SPEED_A | 1 | `C0 EA` |
| 0x20 | DATA | 0 | `C F0`, prm1 = 0x20 |
| 0x21 | STATUS | 0 | `C F1` |
| 0x22 | — | 0 | `8_ F1` |
| 0x23 | DISTORTION | 0 | `C FB` |
| 0x24 | STILLEXP_STATUS | 0 | `C F1` |
| 0x30 | DATA_A | 1 | `C E0`, prm1 = 0x20 |
| 0x40 | M_DATA | 0 | `C3 F0` |
| 0x41 | M_DIST | 0 | `C1 F2` |
| 0x42 | M_SYNC | 0 | `C1 FC` |
| 0x43 | M_REFDATA | 0 | `C2 F5` |
| 0x44 | M_LDDATA | 0 | `C2 F5` |
| 0x45 | M_STATUS_LV | 0 | `C1 80` |
| 0x46 | M_LAF | 0 | `C1 12` |
| 0x47 | M_LIFT | 0 | `C1 FE` |
| 0x48 | M_LENSSTOP_2 | 0 | `B1 FF` |
| 0x49 | M_START_SYNC | 0 | `B1 88` |
| 0x4A | M_END_SYNC | 0 | `B1 89` |
| 0x4B | M_STILLEXP_STATUS_LV | 0 | `C1 80` |
| 0x4C | M_WOB_MAG | 0 | `81 E4` |
| 0x4D | M_WOB_POSSIBLE | 0 | `C1 01` |
| 0x4E | M_3D_ASK_DATA_M | 0 | `C1 20` |
| 0x4F | M_EZ_ASK_DATA_M | 0 | `C1 D0` |
| 0x50 | M_ASK_FUNC_PRIVATE | 0 | `C1 02` |
| 0x51 | M_ASK_STATUS_LV_PRIVATE | 0 | `C1 00` |
| 0x52 | M_ASK_SET_LIMIT_TIME | 0 | `A0 42` |
| 0x53 | M_DATA_PANA | 0 | `81 10` |
| 0x54 | M_STATUS_LV_PANA | 0 | `81 E3` |
| 0x55 | M_DATA_CA | 0 | `C1 F7` |
| 0x56 | M_ZAF | 0 | `C2 F7` |
| 0x57 | M_ZAF_PRIVATE | 0 | `C1 FF` |
| 0x58 | — | 0 | `C1 00` |
| 0x59 | — | 0 | `C1 2F` |
| 0x60 | M_DATA_A | 1 | `C2 E0` |
| 0x61 | M_DIST_A | 1 | `C1 E2` |
| 0x62 | M_B2A_SYNC_OK_A | 1 | `A0 80` |

`M_ASK_FUNC_PRIVATE` (0x50) sub-selects with `value`, and the help enumerates
them: ring count 0x0001, all lens data 0x0201, IS macro 0x0301, lift 0x0401,
wobble magnification 0x0501, EZ 0x0601, wobble-possible 0x0701, ZAF 0x0801,
ZAF default-EL 0x0901, ZAF cont 0x0A01, CA 0x0B01, MTF 0x0C01, default-EL KK
0x0D01, MTF again 0x1801. `M_ZAF_PRIVATE` (0x57) takes 0x0001 / 0x0002.

Three commands get an extra 16-bit field from 0x7DACA502: `C1 80`, `81 E3`,
`D1 AD`.

### 6.4 Lens firmware flash — class 9

Type **0x90** throughout (0x7DABC07E). This is what the `LENS_FIRM_UP` task
and `lens firmup` drive, and why 0xF0/0x90 get the 31-second timeout.

| mode | Type Code | body |
|---|---|---|
| 0 | `90 90` | — |
| 1 | `90 91` | prm 0,0 |
| 2 | `90 91` | prm 0x43, 0x4B |
| 3 | `90 92` | prm from `value` |
| 4 | `90 93` | prm from `value` |
| 5 | `90 94` | — |
| 6 | `90 95` | 4-byte body (address), 0x2000 buffer |
| 7 | `90 96` | — |
| 8 | `90 97` | body up to 0xFFF bytes |

`lens flash [command] [address]` only implements `read`; the help says
"[write] is not support now" in the body's own shell.

### 6.5 Type 0xF0 — the block/memory group

**Class 7** (0x7DABBBDF), table at **0x7DBD3B68**, `(mode+1) & 0x1F`:

| mode | dev | Type Code |
|---|---|---|
| 0x0000–0x0007 | 0 | `F0 70` … `F0 77` |
| 0x1000–0x1007 | 1 | `F0 60` … `F0 67` |

So the lens uses codes 0x7x and the adapter the parallel 0x6x — the same
operation on either peer. Modes 0x04 and 0x1004 allocate a 0x2000 buffer, so
those two are the bulk reads.

**Class 8** (0x7DABBF28): `F0 78` (4-byte body), `F0 79` (0x81-byte body —
exactly the 129 bytes the hardware buffer holds), and `F0 7A`–`F0 7E` with no
body.

The read-length rules in §3 single out `F0` codes 0x60/0x63/0x64/0x70/0x73/
0x74 as 1-byte replies and 0x65/0x67/0x75/0x77 as counted replies, which
reads like a read/write/erase/status command set over the lens's own flash.

## 7. Session: attach → connect → talk → sleep → detach

`lens reset [com]` names the six session operations, and 0x7DAAF431 maps them
to 1…6: **LENS_SETUP, LENS_SETDOWN, LENS_SLEEP_SHIFT, LENS_SLEEP_RETURN,
LENS_COM_PAUSE, LENS_COM_RESTART**. They go through the generic cross-core
call 0x7D9C5599, because the lens module does not run on the core the UI does.

The connect handshake itself (class 0, kind 1) is 0x7DAC5B60 onward:

1. **0x7DAC5B60** — drive pin 0x3A high (lens power on), wait 10 ms.
2. **0x7DAC5C41** — read pin 0xA5.
   - 0xA5 low → no device answering: go to 0x7DAC5EB4, which builds an
     all-zero descriptor (Type 0, Code 0) and runs 0x7DAC1356, the bare-bus
     probe with +0x30 = 7. Its status tells the caller what is there.
   - 0xA5 high → drive pin 0xA6 high, poll 0xA5 every 1 ms (0x7DAC5CFB) with
     a 20 ms backstop (0x7DAC5D89).
3. **0x7DAC5CBB** — when 0xA5 falls, drop pin 0xA6 and record the connection
   state in `0x606C4CD2`: 3 normally, 1 if the state was not 2 coming in.
4. **0x7DAC5D89** — on the 20 ms timeout, state 4 retries once (state 5,
   counter `0x606C4CD6`) by going back to step 2.
5. **0x7DAC5E11** — publish the state word into the request at +0x10 and
   complete.
6. **initial_connection** (0x7DAC55F3, the one function in the module its own
   strings name) logs the result and turns the status bitmask into a code.

Observed connection states in `0x606C4CD2`: 0 initial, 1 and 3 connected,
2 an intermediate, 4 no answer, 5 retrying.

Teardown (class 0, kind 2) is 0x7DAC1AB4 + 0x7DAC12DA: drive 0x3A, 0xA7, 0xA6,
0xAA, 0xA8 low, return all five to GPIO outputs and 0xA5 to an input.

**Status codes.** The reply status is a 16-bit word; the low five bits are
error flags and the connect path maps them to names:

| status | meaning |
|---|---|
| 0x0000 | success |
| bit 0x01 → 0x6C21 | hardware error bit 0 (status reg bit 0) |
| bit 0x02 → 0x6C22 | hardware error bit 1 (status reg bit 1) — the retryable one; 0x7DAC5F03 re-runs the handshake |
| bit 0x04 → 0x6C23 | hardware error bit 2 (status reg bit 8) |
| bit 0x08 → 0x6C24 | hardware error bit 3 (status reg bit 12) |
| bit 0x10 → 0x6C25 | fifth error flag |
| any other non-zero | 0x6C20 |
| 0x6CF0 | the connect path's own distinguished result |
| 0x6502 | unsupported command / mode not in the table |
| 0x6505, 0x6508 | rejected because the lens is in the wrong state (0x7DAB8093) |
| 0x6408 | rejected on a version/capability check |

Internal faults (`FUN_7D997B14`) rather than protocol errors: 0x1400F002
second command in flight, 0x1400F003 bad transfer kind, 0x1400F004 unaligned
receive buffer, 0x1400F005 both poll channels busy, 0x1400F006 completion
with nothing in flight, 0x1400D001 class above 10, 0x14001008 missing reply
handler.

The device can also report its own trouble bits, which `lens trouble set`
documents: bit 0 still-disable state, bit 1 manual sink, bit 2 electric sink,
bit 3 step-out, bit 4 actuator trouble.

## 8. The real-time path: SetActLv

Focus modes 0x0060/0x0061/0x0063/0x0066 build a **type 6** command — the one
frame sent every video field to drive focus, aperture and zoom together.
`lens ctrl [0x60] [cord] [val…]` documents it completely; `cord` 0x0080 takes
12 values, 0x0081 (EZ) 14, 0x0000 (EZ + private) 16.

| val | field |
|---|---|
| 0 | command type, fixed 0x60 |
| 1 | command code: 0x0080 SetActLv, 0x0081 SetActLv_EZ, 0x0000 setActLV_EZ_Private |
| 2 | `fcs_act_mode`: 01 WOBBLING, 02 OFSET, 03 ABS, 04 SCAN, 05 DST, 06 MF, 07 DEF, 13 ZMENC_ABS, 14 ZMENC_SCAN, 15 ZMENC_DST, 17 ZMENC_DEF, FE keep, FF stop |
| 3 | `apert_act_mode`: 01 with hysteresis, 02 without |
| 4 | `exp_delay` — the LSEXP delay, 16-bit |
| 5 | `ap_target` — 16-bit aperture target |
| 6 | `ap_speed` — 8-bit |
| 7 | `lens_set`: bit0 low-power actual mode, bit1 low-power mode 2, bit2 movie mode |
| 8 | mode-dependent: wobble amplitude / offset time / I-AF target position (signed) / I-AF distance / MF flags (bit0 reverse direction, bit1 silent) / defocus target |
| 9 | mode-dependent: wobble amplitude / offset move distance (signed) / I-AF actual flag (bit0 hysteresis direction, 0 near→far, 1 far→near) / scan speed |
| 10 | I-AF speed, or EZ mode: 01 BEZ_MODE_KEY, 02 BEZ_MODE_F_LENGTH, 03 BEZ_MODE_ENC, FE NO_ACT, FF STOP |
| 11 | `dis zmenc`, or EZ setting: bits 0–2 body zoom speed (0 slowest … 7 "more fast, zoom priority"), bits 3–4 lens zoom speed (2 normal, 3 fast), bit 6 lens EZ zoom ban, bit 7 silent drive |
| 12 | EZ zoom direction (0 tele→wide, 1 wide→tele), or focal length, or zoom encoder |
| 13 | `dis zmenc` (cord 0x0081) / private `func_mode` (cord 0x0000) |
| 14 | `func_set`, a 32-bit private function flag |
| 15 | `dis zmenc` |

Around it sits a **sync engine**: `lens sync [com]` drives LENS_SYNC_COM_
START / END / PAUSE / RESTART / UPDATE, the camera parameters it shares are
`cam_1vd_cycle_hd`, `cam_1vd_cycle_time`, `cam_1exp_cycle_hd`,
`cam_vd_eddge_to_center_hd`, `cam_vd_eddge_to_end_hd`, and `lens timing
[mode] [position] [capture]` sets LSEXP/LSLDP alignment
(LENS_SYNC_LSEXP_LSLDP_NORMAL, …_MV_LSLDP_CENTER, …_MV_LSLDP_Y_PERCENT,
…_MV_LSLDP_LSEXP). There is a 240 fps sync/async state as well.

## 9. The autonomous poll channels

Registers +0x198 and +0x19C are a two-channel hardware sequencer, one per
device, programmed by 0x7DAC2820 from a descriptor: `period<<16 | flag<<4 | 1`
(bit 0 enables). Channel completion raises status bit 0x10 or 0x20, and
0x7DAC1911 calls the registered callback. 0x7DAC5FDF allocates a free channel
and faults 0x1400F005 if both are taken. This is what `lens polling` reports
and what keeps encoder/state reads flowing without the CPU issuing each one.

## 10. The data model

`lens data lens [n]` dumps the lens's pages and `lens data adapter [n]` the
adapter's; this is the structure the askdata replies populate. Page numbers
and their fields, exactly as the firmware's dumpers name them:

| # | page | fields |
|---|---|---|
| 0 | LENS_INFO_STATE | `state, zm_enc, fc_enc, obj_dst, av_effect, dis_zm_enc, dis_fc_enc, laf_dis_m[], valid_pls_num, pulse, state_ez, speed_ez, state_time, status_private` |
| 1 | LENS_INFO_CHARACTER | `ref, id, name, mag, zm_enc_div, zm_prm_num, fc_enc_div, dis_zm_enc_num, dis_fc_enc_num, dis_zm_num, focal_length_w, focal_length_t, serial_number, firm_version` |
| 2 | LENS_INFO_CHARACTER_ZM | per zoom step: `focal_length_center, av_official[2], av_effect[2], af_judge, ld_max_min, dst_min` |
| 3 | LENS_INFO_RESERVED | — |
| 4 | LENS_INFO_MAKERNOTE | `transcmp[], brank, CCIb, CCIg, CCIr, out_e[]` |
| 5 | LENS_INFO_SHADING | `index[]` |
| 6 | LENS_INFO_DISTORTION | `c3, c5, c7` at near / infinity / now |
| 7 | LENS_INFO_FOURTHIRDS | `version` (bytes 0–1), `kbps` (bytes 2–3), `count` — the clock negotiation of §2.2 reads this page |
| 8, 13 | LENS_INFO_AF_CON | — |
| 9 | LENS_INFO_IS | `flact_k0..k2, lat_mag_k1, lat_mag_k2, obj_princ_k0..k2, ld_inf`, plus a macro set |
| 10 | LENS_INFO_LAF | `min_pulse[], max_fspeed[], min_fspeed[], af_data_pos[]`, and vh/vl/vv/hk × af_c/af_u_d/af_l_r tables |
| 11 | LENS_INFO_LAF_CON | — |
| 12 | LENS_INFO_AF | — |
| 14 | LENS_INFO_DIST | `dis_lc_0/1/2[], dis_r[], dis_m[], dis_e_0/1/2[]` |
| 15 | LENS_INFO_SYNC | `exp_flg, wob_amp_max/min[], wob_mov_max[], foc_mov_max[], ap_speed_max/min/sil[], ap_sw_w/n/t[], td_ld_max, td_ld_min, n_ldp_max, td_ld_min_hi, foc_mov_min_time` |
| 16 | LENS_INFO_DIST_PARAM | `dis_zmenc[], dis_fcenc[], dis_c_0..2[], dis_d_0..2[], dis_m[], dis_m_2[]` |
| 17 | LENS_INFO_LIFTM | `lift_k_m[]` |
| 18 | LENS_INFO_WOB_MAG | `wob mag[]` |
| 19 | LENS_INFO_WOB_POSSIBLE | `wob possible[]` |
| 20 | LENS_HIGH_SPEED_TRANSFER_DATA | `enable, byte, time` |
| 21 | LENS_INFO_3D | `convergence_angle, baseline_length, opt_convergence_distance, axis_pos, left/right_diff_h/v, available_area_diameter/right/left/up/down` |
| 22 | LENS_INFO_EZ | `ez_enc[]` |
| 23 | LENS_INFO_PRIVATE | Olympus: `func_flag_page, func_flag[]`; Panasonic: `l_func_flag_pana` |
| 24 | LENS_INFO_PRIVATE_STATE | Olympus: `status_private[], ring_cnt`; Panasonic: `l_stat_pana` |
| 25 | LENS_INFO_LENS_OIS | `ois_info` |
| 27 | LENS_INFO_CA | `ca_wl_n, ca_zmenc_n, ca_fcenc_n, ca_tr[], ca_ld[][][][], ca_wl_pos, ca_zmenc_pos[], ca_fcenc_pos[]`, plus a macro set |
| 28 | LENS_INFO_CA_PARAM | `ca_param_zmenc_n, ca_param_fcenc_n, ca_param_zmenc_pos, ca_param_fcenc_pos, ca_param_ld[][][][]`, plus macro |
| 29 | LENS_INFO_MTF | `mtf_freq_n, mtf_zmenc_n, mtf_ap_n, mtf_fcenc_n, mtf_freq_pos[], mtf_zmenc_pos[], mtf_ap_pos[], mtf_fcenc_pos[], mtf_ld[][][][][]`, plus macro |
| 30 | LENS_INFO_ENABLE | `laf, is, is_macro, wob_mag, three_d, ez, ca, ca_macro, mtf, mtf_macro, current_consumption, wob_possible` |
| 33 | LENS_INFO_CURRENT_CONSUMPTION | still and movie draw, in units of 100 mA |
| 255 | LENS_INFO_ALL_DATA | everything |

Page 33 is **not in firmware 1.1** (`orig/OLY_E_113_1104_0000_0000.BIN`): there
the list ends at 30 `LENS_INFO_ENABLE` with 31 as the terminator, and the
`LENS_INFO_ENABLE` dump has no `current_consumption` field — every other name
in it is padded 7 characters narrower, exactly the width the longer name
needs. So the body learned to ask a lens what it draws somewhere in 1.2-1.4,
which is the set of releases whose notes are "AF precision with the 40-150mm
F2.8 PRO", "compatible with Olympus lens with a built-in image stabilizing
function" and the Panasonic H-ES200 / H-ES50200 AF fix. 1.1 also still had a
`ft_caf_infocus_info[0].pos` C-AF debug print that 1.4 has dropped.

The adapter's pages are a shorter set: 0 LENS_INFO_STATE_A (`state, enc,
adp_dst, damage`), 1 LENS_INFO_CHARACTER_A (`ref, name, mag, apmin, flmin,
enc_div, flmax, mag_official`), 2 RESERVED_A, 3 MAKERNOTE_A, 4 FOURTHIRDS_A,
5 DIST_A (`dis_tc[]`), 6 ADAPTER_HIGH_SPEED_TRANSFER_DATA, 255 ALL_DATA_A.

`LENS_INFO_ENABLE` is the capability word: it is what tells the body whether
this lens has LAF, IS, EZ, CA, MTF, 3D, wobble magnification and current
reporting at all, and the askdata map in §6.3 is gated on it in places.

### The type word, and what the body calls a Four Thirds lens

Separately from the pages above, the askdata parser keeps a 16-bit **type word**
per device at RAM `0xa0a650e6 + 2*device` (0x7daa94cc, two bytes straight out of
a reply; 0x0b0a is what attach/detach initialise it to, i.e. nothing known).
`api_rec_Judge_Fourthirds_Lens` (0x7dba1f75 -> 0x7daaa272) reads it and answers
yes when a bit of **0x0A** is set (`btst 10`) and the word is not 0x0b0a. The
same answer picks the Micro Four Thirds start-up (0x7DAA1B51) and allows
live-view sync, and em10emu's lens (word 0x130a) gets it while stock firmware
still offers C-AF, so by itself it does not mean an old Four Thirds lens. A
second reader (0x7daaa291) turns the 0x0b0a case into 0x1000. That answer is
`Shooting::isFtsLensMount`, which the body uses to take C-AF and All-target AF
away — see `autofocus.md`, which is also why a smart EF adapter (it answers as a
Four Thirds lens) loses both. The rest of the word's bits are
not worked out.

`lens confdata` reads the smaller identity block — `id` (three words),
`serial_number` (a character string) and `firm_version` — for either device.
A "My Favorite Lens" store keeps `revision, id, serial_num, firm_version,
telecon, check_sum` per remembered lens plus an adapter record, with its own
checksums (0x7DAA98A9 / 0x7DAA9DD8).

## 11. Using this on a bench

Everything above is reachable at runtime without flashing:

- **`lens com` / `lens ctrl` / `lens flash comm`** on the engineering shell
  send an arbitrary Type/Code/Prm1/Prm2 with an optional body, through request
  class 10. That is a complete protocol exerciser.
- **`lens ssc set 3` / `lens ssc log`** record and dump the command log:
  `command | comtime [us] | interval [us] | status | comptime [us]`, plus
  LAST_COM / EXEC_TIME / RES_TIME / NOW_TIME. `lens ssc set 5` adds the
  received bytes; `lens set 9` prints each command's send data and `lens log
  set 7` the receive data.
- **`lens data lens 255`** dumps every page named in §10 off a real lens.
- The shell needs the engineering UART (opening the body) or the Wi-Fi telnet
  path in `system.md`.

In em10emu, `EMU_LENS=1` mounts a simulated lens (`emu/lens.c`,
`emu/README.md`) and `EMU_LENS_LOG=1` prints every command the body sends it.
It is built from the body's parsers, so it confirms the body's half of this
file and nothing about a real lens.

### What the body sends a Micro Four Thirds lens (traced in em10emu)

Start-up, in order: probe, `B0 F2`, `C0 F6` (version, kbps), `C0 F4`
(high speed), `A0 F5`, `C1 F9`, `C3 F0` (the character page), `C2 F3`,
`C1 FE`, `81 E4`, `C1 01`, `C1 D0` (with the motor-zoom flag), `C1 02`,
`C1 2F`, `60 F0`, `C1 80`, then `B1 88` to start live-view sync. From there
`C1 80` reads the status every other frame. Entering the menu ends sync with
`B1 89`; without it the status is read every 100 ms.

- **The `C3 F0` page's length is checked** (0x7DAAB688) against its own zoom
  and aperture counts, fault 0x14001003 when it is wrong.
- **A reply's last byte is not delivered** for `C_` and `8_` commands (§3).
- **Sync needs the mechanics controller**: 0x7DA951B1 refuses to start or stop
  the sync generator (0x9BA00174-0x9BA00240) when its state register
  (0x9BA00198) is not what it expects, fault 0x15008002, and start-up then
  waits for ever.
- **Focus goes out as `60 80`** (§8), mode 3 or 4 to move and FF to stop, for
  the AF as well. Selecting MF sends mode 6, once.
- **The connection only needs pin 0xA5 low** and a probe without an error bit.

### The gate on every request (0x7DAB8093)

It can finish a request with status 0 without sending anything:

- focus modes 2, 3, 4, 8, 0x60 and 0x65 while **status bit 15 is clear** (the
  lens is not ready), unless 0x606C4B52 is set. The list is at 0x7DBD3564;
- focus modes 1-7, 0x800-0x801, 0x1000-0x1002 and moving 0x60s while **status
  bit 28 is set**;
- mode 0x60 while sync is off, and everything but class 0 with no lens.

On stock firmware, `lens trouble set 1` (clears bit 15) and `lens focus 4 14`
print `STATUS 0`, `RESULT 0` with no command on the bus. So status 0 does not
mean that a lens moved.

## 12. What is not established

- The line encoding, and what `+0x158 = 0x03E700BF` sets on top of the clock
  divider. The rate itself is settled (§2.2): 500 kbit/s until the lens
  declares its own `kbps`, ceiling 12 Mbit/s.
- Why a reply appears both at the +0xD8 staging buffer (which 0x7DAC225B copies
  out of) and at the address handed to +0x1C. Both point at the same caller
  buffer, so one of the two is probably the high-speed/DMA path and the other
  the ordinary one, but I did not prove which.
- Which of pins 0xA8 / 0xAA is clock and which is data, and what 0xA5 is
  called on Olympus's own schematic. They are only ever configured as a set.
- The unit of the §2.3 timing matrix (µs is the natural reading from the
  log's column headers, not a confirmed register unit) and the meaning of
  individual +0x15C…+0x184 fields.
- The byte layout *inside* each askdata reply. §10 lists the fields and their
  order as the dumpers print them, which is strong evidence for the order, but
  I did not verify each field's width and offset against the parser.
- The `+0x30` mode words (0x0021/0x3721/0x0421/0x2621/0x0051) are read
  straight from the code; I have not worked out what their bits select.
- None of it is checked against a real lens on a bus. Every command code here
  comes from the body's own tables, so the mapping body-side is solid; what a
  lens actually *does* with, say, `D1 DE` is not something the firmware says.
