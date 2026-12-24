# The RTOS

The kernel under everything on this camera is a **µITRON 4.01 kernel written by
Matsushita** (Panasonic), built for the three MN103S cores of the TruePic VII
(AM32, not AM33 — see README). Its version record at 0x7D9B0E64 is maker 0x000B (Matsushita in the ITRON
maker list), product id 2, spec 0x5401 (µITRON 4.01), product version 0x2222,
product number 0x3121 0x0032. Its error codes are the spec's: the shell prints
a legend for them at 0x7D9F7319, and the code returns -18 E_ID, -25 E_CTX,
-33 E_NOMEM, -42 E_NOEXS where the spec says to.

**There is no source for it.** The µITRON 4.0 specification is published and
free (tron.org, ertl.jp), and open kernels implement that API (TOPPERS/JSP,
eCos, RTEMS), but this is Panasonic's own in-house port for their own chip:
nothing of it has been released, it is not in any SDK that leaked, and it is
not the kernel any public ITRON project builds. What can be had is the API
contract from the spec plus what is written below, which is the kernel read
back out of the firmware: its objects, their control blocks, its static
configuration and the entry points of its service calls. `tools/kernel.py`
prints the configuration, `emu/rtos.py` the live state of a core dump, and
`notes/rtos-objects.txt` is the whole inventory as the image holds it.

## Reaching the kernel from the shell

The debug shell (`S_SHELL` on the console UART; in em10emu it is the console,
`-i` script lines) has a second command table besides the 59 subsystem
commands — "System Utility COM", whose `help` lists:

| command | what |
|---|---|
| `od tsk\|stk\|sem\|flg\|dtq\|mbx\|mtx\|cnd\|mbf\|mpf\|mpl\|cyc\|alm [id\|all]` | dump kernel objects; add `1`/`2` to the class for CPU1/CPU2 (`od tsk1 all`) |
| `oserr` | the service-call error log |
| `mdump4 / mdump2 / mdump1 [addr] (size)` | memory dump |
| `mem_get4 / mem_get2 / mem_get1 <addr>` | peek |
| `mem_put4 / mem_put2 / mem_put1 <addr> <val>` | poke |
| `OlyTaskDelete / OlyTaskStart / OlyTaskStop / OlyTaskWakeup <name>` | act on a task **by name** |
| `OlyEventDelete / OlyEventSet / OlyEventClear`, `OlySemaphoreDelete / OlySemaphoreWait / OlySemaphoreSignal` | the same for event flags and semaphores |
| `ps`, `initbuff`, `heaplist`, `dqsdelay`, `busmes`, `arbit` | memory/bus utilities |

Only `tsk`, `sem`, `flg`, `dtq`, `mbx` and `mbf` are implemented. `stk` answers
`NotSupport ... DEVELOP_PHASE => MP` (no stack dump in the multiprocessor
build) and `mtx`, `cnd`, `mpf`, `mpl`, `cyc`, `alm` answer `Not Support...Now!`,
so mutexes, condition variables, memory pools and cyclic/alarm handlers are in
the command set but not in this kernel build. (`cnd` is not a µITRON 4.0
object at all — it is a vendor extension.)

In em10emu a dump takes one console line and about 3 s of wall time:

```sh
printf '4.0 od tsk all\n5.2 od sem all\n' > /tmp/cmd
./em10emu -s 7 -i /tmp/cmd -N ../emu-state/nand.img \
    ../unpacked/OLY_E_113_1400.dissected ../orig/OLY_E_113_1400_0000_0000.BIN
```

Commands sent closer together than about a second interleave with the shell's
own echo and get lost, and a burst of them has wedged the shell
(`[RTOS]ServiceCallErr = -25 / Message = OlyQeWr` for ever). `tools/kernel.py
check LOG…` reads such a log back and checks it against the static
configuration.

## Object ids carry the core

An object id is **`cpu << 12 | local id`**, with bit 15 set for the "L" class
of tasks. `ref_tsk` (0x7D9A546B) validates the core number against the
kernel block +0x17C (3 here) and the local id against the per-class limit, so
any task on any core can name any object on any other; the wrappers below turn
a call on a remote object into a request to that core. The static tables hold
the whole id (0x1001 is CPU1's task 1), while the `od` dump prints the local
part and a CPU column.

## What the kernel actually holds

Counted from `od <class> all` on a stock v1.4 boot to live view:

| | tasks | semaphores | event flags | message buffers | data queues | mailboxes |
|---|---|---|---|---|---|---|
| CPU0 | 152 = 144 configured + 8 made at run time | 111 | 200 | 226 | 1 | 1 |
| CPU1 | 30 = 29 of its 46 configured + 1 at run time | 7 | 18, one made at run time | 17 | – | – |
| CPU2 | 16 | 5 | 13 | 17 | – | – |

Message buffers are the camera's main IPC: most tasks sit in `RMBF` wait.
Data queues and mailboxes exist but are used once each.

The eight tasks CPU0 creates at run time are `BF_Timer`, `HLS_CALLBACK`,
`HLS_EYEFI`, `HLS_EVENT`, `CAM_APP`, `PC_APP`, `GUI_TASK`, `GPI_TIM_TASK`;
CPU1 adds `DMP_RD_MGR` (the GPU's read manager) and the event flag
`FLG_DMP_RM`. CPU1's 16 configured-but-not-created tasks are the network and
AV codec side: ids 31–43 are thirteen identical priority-14 workers on one
trampoline (0x7E7F1221, which calls a function pointer out of its control
block — a generic thread wrapper, not a camera task), then `AvScaTask` and
four more around 0x7E81–0x7E85. They appear when the radio and the codec come
up, which is worth knowing before adding a task of one's own on CPU1.

## Static configuration

Each core's task parameters are a flat table, pointed at by its kernel block
+0x7C, ending at a zero id:

```c
struct cfg_tsk {          /* 0x1C bytes */
    u32  id;              /* cpu << 12 | local id, bit 15 = class L */
    u32  tskatr;          /* 2 = TA_ACT (only BOOT_CPUn); 0 = created dormant */
    u32  flags;           /* 0, 1 or 3; not worked out */
    void (*task)(void *);
    u32  itskpri;         /* 1..16 */
    u32  stksz;
    void *stk;            /* 0 = the kernel takes one from its own pool */
};
```

| core | table | rows |
|---|---|---|
| CPU0 | 0x7D9A9330 | 144 |
| CPU1 | 0x7D9ACD5C | 46 |
| CPU2 | 0x7D9AC700 | 16 |

Every task but `BOOT_CPUn` is created dormant and started later by the user
start phases. Priorities run 1 (highest) to 16, which is the lowest the kernel
takes (`acre_tsk` refuses anything outside it against the word the kernel
block's +0x180 points at); 16 belongs to `BOOT_CPU0`, which drops itself there
after boot and becomes the idle task. Only the three class-L tasks
(`DBG_OUT`, `AUD_BRIDGE`, `AUD_BRIDGE_LITE_CPU0`) are given a fixed stack
address, and their control blocks live in the uncached DRAM alias
(0xA0AA4xxx) rather than with the rest — a tool that filters TCB pointers to
0x6xxxxxxx misses exactly those three.

Names come from a registry per class and core, which is also how
`OlyTaskStart NAME` and the `od` dump resolve a name:

```c
struct reg_ent { char name[24]; u16 id; };   /* 26 bytes, name not
                                                NUL-terminated if it fills */
```

| class | CPU0 | CPU1 | CPU2 |
|---|---|---|---|
| tasks | 0x7D9F0B88 (145) | 0x7D9F1C86 (30) | 0x7D9F200A (17) |
| semaphores | 0x7D9F2208 (112) | 0x7D9F2F28 (8) | 0x7D9F3018 (6) |
| event flags | 0x7D9F30CC (201) | 0x7D9F485A (20) | 0x7D9F4AB2 (14) |
| message buffers | 0x7D9F4DDC (227) | 0x7D9F6876 (18) | 0x7D9F6A92 (18) |

The last entry of each is a terminator named `0` with id 0, so a registry
names one fewer object than it has rows. The id is the kernel id the object
gets at boot, *not* the row's position: the three class-L tasks are ids
135–137 and sit at the front of the task registry, and the ids skip 135–137
in the configuration table. **The field order matters** — read it as
`{u16 id; char name[24]}` and every name comes out shifted by one entry,
which looks plausible all the way down the list (`S_SHELL` named `SAICAS`,
and so on). The lookup the kernel itself uses is at 0x7D9C8256 (tasks) and
0x7D9C82D0 (message buffers): a linear scan of up to 145 registry entries,
then of the dynamic table below, then `???`.

Objects created at run time are named in RAM instead, at
**0xA0A3E6D0 + 0x480 × cpu**, 64 entries of `{char name[16]; u16 id}` with
the id at +0x10. These hold the whole id, so CPU1's `DMP_RD_MGR` reads 0x1032.

## Control blocks

TCB, 0x78 bytes; the table of pointers is at the kernel block +0xCC and is
indexed by *local id − 1*:

| offset | field |
|---|---|
| +0x00, +0x04 | wait-queue links (point at the TCB itself when not queued) |
| +0x08 | u16 current priority |
| +0x0A | u16 base priority |
| +0x0C | u16 state: TTS_RUN 1, RDY 2, WAI 4, SUS 8, WAS 0xC, DMT 0x10 |
| +0x0E | u16 wait type: 1 slp, 2 dly, 4 sem, 8 flg, 0x10 sdtq, 0x20 rdtq, 0x40 mbx, 0x80 mtx, 0x100 smbf, 0x200 rmbf, 0x1000 mpf, 0x2000 mpl |
| +0x10 | u16 id |
| +0x14, +0x15, +0x16 | activation, wake-up and suspend counts |
| +0x18 | saved sp while not running (the return-address chain above it is the task's stack trace) |
| +0x24 | timeout |
| +0x4C | entry point |
| +0x50 | initial priority |
| +0x54 | stack size |
| +0x58 | stack |

Kernel block, 0x18C bytes, one per core at 0x7D9B0930 / 0x7D9B0ABC /
0x7D9B0C48, with the pointers to them at **0x8FF00004 + 4 × cpu**:

| offset | what |
|---|---|
| +0x1C | → two flag bytes: in-kernel and dispatch-disabled (what makes a call answer E_CTX) |
| +0x3C | → per-class id limits as u16 (+2 is the highest task id) |
| +0x60 | → the running task's TCB pointer |
| +0x7C | → the static task table above |
| +0x80 … +0xC8 | → the other classes' static tables |
| +0xCC … +0x100 | → the per-class control-block pointer tables |
| +0x17C | number of cores (3) |
| +0x180 | → the lowest priority the kernel takes (16) |

`ref_tsk` fills a packet out of those fields, but **not in the spec's field
order**: +0x00 tskstat, +0x02 tskpri, +0x04 tskbpri, +0x06 tskwait, +0x08
wobjid, +0x10/+0x14/+0x18 the activation, wake-up and suspend counts (the
`act wup sus` columns of the dump). Pass the spec's `T_RTSK` to it and the
fields land in the wrong places.

## Service calls

Entry points found so far. Everything here is in block 00 except the ones in
on-chip SRAM, where the kernel keeps its hot paths (0x47001000 onwards, along
with the memcpy and memset helpers).

| call | address |
|---|---|
| `acre_tsk` | 0x7D9A06D3 (a0 = T_CTSK → id, or E_PAR/E_NOMEM) |
| `dly_tsk` | 0x7D9A173B (d0 = ms) |
| `ext_tsk` | 0x7D9A19CA |
| `set_flg` | 0x7D9A682B |
| `clr_flg` | 0x7D9A0C1D |
| `twai_flg` | 0x47001E45 (the blocking path, in on-chip SRAM) |
| `sig_sem` | 0x7D9A6935 |
| `twai_sem` | 0x7D9A8156 |
| `tsnd_mbf` | 0x7D9A7F81 |
| `trcv_mbf` | 0x7D9A7BA0 |
| `ref_dtq` | 0x7D9A4FFF |
| `ref_flg` | 0x7D9A50E6 |
| `ref_mbf` | 0x7D9A51B8 |
| `ref_mbx` | 0x7D9A52C1 |
| `ref_sem` | 0x7D9A5399 |
| `ref_tsk` | 0x7D9A546B |
| lock / unlock the kernel | 0x47001B7F / 0x47001BFE (called as a pair around every object access) |

`T_CTSK` is `{u32 tskatr; void *exinf; void (*task)(void *); u16 itskpri;
u16 pad; u32 stksz; void *stk}` — the same shape as the static rows, and the
form `plugins/immich/fw.h` already builds for `acre_tsk`. A task starts with
`sp = stk + stksz - 0x14`.

## The Oly wrapper layer

Nothing in the camera calls the kernel directly. Seven wrappers do, each
taking a core number and routing to that core:

| wrapper | kernel call | address |
|---|---|---|
| `OlyQeWrCpu` (`OlyQueueWrite`) | `tsnd_mbf` | 0x7D9C1429 |
| `OlyQeRdCpu` (`OlyQueueRead`) | `trcv_mbf` | 0x7D9C132D |
| `OlyEvStCpu` (`OlyEventSet`) | `set_flg`, `iset_flg` from a handler | 0x7D9C106E |
| `OlyEvWtCpu` (`OlyEventWait`) | `twai_flg` | 0x7D9C1138 |
| `OlyEvClCpu` (`OlyEventClear`) | `clr_flg` | 0x7D9C1250 |
| `OlySmWtCpu` (`OlySemaphoreWait`) | `twai_sem` | 0x7D9C1606 |
| `OlySmSiCpu` (`OlySemaphoreSignal`) | `sig_sem` | 0x7D9C16F9 |

The bracketed names are what the shell and the trace call them; the function
the debug strings put the name `OlyQueueWrite` on (0x7D9C4FAE) is a different
routine that dispatches on a channel number, not the wrapper itself.

Each one brackets the call with a trace (0x7D9C3FA8 in, 0x7D9C3E02/0x7D9C3E10
out) that records kind, task, object, wait bits and time per core; the shell
prints it with the legend at 0x7D9F0180 ("DataPacketInfo", "DataStateInfo",
`1:Reserve 2:CallInt 3:Call 4:CallSvc 5:Return 6:RetSvc`) in the cross-core
form `[cpu]id -> [cpu]id`. A failed call is printed as
`[RTOS]ServiceCallErr = <code> / Message = <wrapper>`, which is the line to
grep for when something goes wrong in the emulator. Running code on another
core outright is `cpu_call` (0x7D9C9CD8, already in `fw.h` as
`FW_CPU_CALL`); the `CPUCONN_CPUn` / `CPUCALL_CPUn` / `CONTEST_CPUn` tasks are
the other end of it.

## Tools

- `tools/kernel.py tasks [CPU]` — the static task configuration with the
  entry point's symbol; `names [CLASS]`, `scan`, and `check LOG…` against an
  `od` log. The scan also finds five false registries around 0x7DF716FA:
  they are the FAT self-test's filename lists, not kernel objects.
- `emu/rtos.py CORE [-f]` — the live task list of an `em10emu -m` core dump.
  It had three faults, all fixed: it read the registry with the fields the
  wrong way round (so every name was one entry off), took the priority from
  the id word instead of +0x08, and skipped the three class-L tasks whose
  TCB pointer is an uncached address. It now agrees with `od tsk all` on all
  124 live tasks of CPU0, names included.

Both were checked against the firmware's own dump: `tools/kernel.py check`
reports 0 wrong names for 144+46+16 tasks, 111+7+5 semaphores, 200+18+13
event flags and 226+17+17 message buffers, with the run-time objects listed
separately.

## Other third-party code in the firmware

Looking for the kernel's provenance turned up what else the camera carries.
Only two of these have public source, and that is worth knowing because it
means their structures can be read out of a header instead of guessed:

| component | evidence | source |
|---|---|---|
| **Expat 1.95.5** XML parser | `expat_1.95.5` at 0x7E895893, `requested feature requires XML_DTD support in Expat` | public, MIT, that exact version |
| **Broadcom BCM43362** Wi-Fi | `BCM43362` at 0x7E8A8E15, the nvram text block (`boardtype=0x0598 boardrev=0x1309 boardnum=777 boardflags=0xa00 ofdmpo=…`), `wl` ioctl and iovar names | the driver is Broadcom's `bcmdhd`/`brcmfmac`, whose `wlioctl.h` gives the WLC\_\* numbers and `wl_join_params` the firmware uses |
| **OMRON OKAO Vision** face detection | `face_dbg_okao_pt_version`, `face_dbg_okao_ss_version`, the `face okao` shell commands | commercial, closed |
| **DMP SMAPH-H** GPU driver | `SMAPHA-H`, `SMAPH-H VG`, the `GL_OES_*` / `VG_DMP_*` / `EGL_DMP_*` extension strings, `vgCreateImageDataDMP` | commercial; the extensions are documented by DMP |
| Olympus's own | `dosfat.c`, `cam_*.c`, the `Cmp_*` GUI C++ layer, the TPC/PTP stack | none |

The only copyright string in block 00 is `Copyright (c) 2004-2005 OLYMPUS
IMAGING CO.,LTD.` (the USF debugging shell). There is no `GCC:` build note, no
`libstdc++`, and no mangled C++ or RTTI anywhere, so the C++ was built with a
commercial compiler — Panasonic's own for the MN103, most likely — with
run-time type information off.
