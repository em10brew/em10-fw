# An open-source kernel on the E-M10

`openkernel/` is **FreeRTOS V11.3.2 (MIT) ported to the MN103S cores of the
TruePic VII**, booting on the camera's SoC from the address the stock firmware
boots from, with the tick coming out of the camera's own timer and **all three
cores running**. It takes the camera's own kernel configuration — every task,
semaphore, event flag and message buffer the stock kernel creates at boot,
with the ids it gives them — offers the interrupt-registration facility the
camera's drivers install their handlers through, and answers the stock
kernel's service calls **at the addresses the camera's compiled code calls
them at**, in that code's own register convention.

**It runs the camera's own software.** `./splice.sh` puts this kernel inside a
real firmware image in place of the stock one and boots it in em10emu: the
camera's boot tasks run on it, on all three cores, and get as far as the
display and touch-panel bring-up before the start-up sequence stops advancing
(the section on the splice has exactly how far, and what is known about why).
Every service call that boot asks for is answered — 37 of the kernel's 92
entry points, 78% of the call sites — and a trap stub at each of the other 53
makes the boot itself name the next one it wants.

```sh
cd openkernel && ./run.sh 10        # the kernel alone, 10 virtual seconds
cd openkernel && ./splice.sh 5      # the camera's own software on it
```

```
[uart0] open kernel on the E-M10 (TruePic VII, MN103S)
[uart0] FreeRTOS V11.1.0+, 3 cores, tick 1000 Hz   <- version string V11.3.2 ships
[uart0] cam: created 206 tasks, 123 semaphores, 231 event flags, 260 message
        buffers, 6 data queues, 1 mailboxes (0 refused, 6 stacks grown to the minimum), 760 KiB of heap
[uart0] cam: chg_pri on CPU0 task 57 ok, on CPU2 task 1 ok, CPU1 task 60 (not
        configured) refused
[uart0] cam: event flag 1 on each core set and taken
[uart0] cam: message buffer 1 on CPU0 took a 16-byte message, a 17-byte one
        refused, over its 16-byte maxmsz
[uart0] itron: 30 passed, 0 failed
[uart0] abi: 51 passed, 0 failed
[uart0] smp: 6000 == 6000 increments across 3 cores under one mutex
[uart0] irq: IRQ 59 at level 2 fired 199 times in 200 ms (want ~200), counted
        199 by the dispatcher
[uart0] irq: stopped cleanly after unregister
[uart0] [t=100ms cpu1] producer: send 1
[uart0] [t=101ms cpu0] consumer: got 1, stack left 193, heap 1309192
[uart0] [t=250ms cpu2] ticker
```

Verified: producer/consumer round trips at exactly 100 ms with no tick drift,
the higher-priority consumer preempting the producer, three tasks pinned one
per core and reporting the core they are on, 6000 increments of one counter
from all three cores under one mutex coming out exact, a steady stack
high-water mark, the camera's whole configuration instantiated with the ids it
really uses, every one of the stock kernel's 37 answered entry points
answering at the address the camera calls it at, a registered handler at a
*higher*
interrupt level than the kernel's own firing 199 times in 200 ms and stopping
dead on unregister,
`EMU_MISALIGN=stop` quiet (the MN103S cannot do misaligned accesses and this
makes none) and `tools/isacheck.sh` clean, so the image holds no AM33
instruction the real core lacks.

And the spliced boot, which is the camera's own software on it:

```
[uart0] open kernel spliced into the E-M10's own firmware
[uart0] FreeRTOS V11.1.0+, 3 cores, tick 1000 Hz, heap 1536 KiB
[uart0] splice: created 206 tasks (the camera's own entry points), 123
        semaphores, 231 event flags, 260 message buffers, 6 data queues,
        1 mailboxes (0 refused), 833 KiB of heap, 702 KiB left
[uart0] splice: starting the scheduler; the camera's boot tasks take it from here
[uart0] K.R.
[uart0] 10/23 16:31
[uart0] prm
[uart0] FlD.!!
[uart0] Usr0
[uart0] proc
[uart0] BlD.Nr
[uart0] ElD.MlD.
[uart0] CMI
[uart0] [DISPLAY] COLOR MODE PRM ERROR!!
[uart0] :-)
[uart0] stbd 2300073E 00000001 00000000 00000000
[uart0] TP INT TIME OUT
[uart0] [trap] 0 entry points wanted, 0 calls:
[uart0] [tasks] t=3012ms  2 running, 7 ready, 35 waiting, 164 dormant, 0 gone;
        cpu0=PER_EYE_SENSOR cpu1=trapwatch cpu2=BOOT_CPU2: …
```


## What the port had to provide

`openkernel/board/` is the hardware, all of it from the reverse engineering in
`system.md` and `rtos.md`:

| piece | how |
|---|---|
| console | a byte to 0x98700000 + 0x18, the pad `S_SHELL` prints from |
| tick | timer channel 0 as the 1 MHz prescaler, channel 1 with compare 999, interrupt enabled at +0x78, raising IRQ 58 |
| delivery | IRQ 58 routed to CPU0 at level 4 by writing 1 << 4 to 0x99200000 + 4·58; the group that carries level-L IRQs is 16 + L, so GxICR 0x8900 + 4·(16 + L) gets LV = L and IE. Every core unmasks all seven groups for itself at init, so registering an IRQ for another core never has to reach into that core's registers |
| which IRQ | 0x99200000 + 0x200 + 4·(L % 6) reads (irq + 1)·4 for the lowest IRQ pending at level L |
| yield | the core's own mailbox: 1 to 0x99200000 + 0x310 raises its private IRQ 120, cleared through +0x30C. It is the one software-raised interrupt this SoC has, and the stock RTOS uses the same register for cross-core requests |
| vectors | IVARn at 0x8000 + 4·n takes the low half of the handler and 0x801C the base, so the vector page is linked 64 KiB-aligned just past the code and every core points at the same one. em10emu used to hard-code a base per core; it honours 0x801C now, the way the silicon does, and the stock firmware's boot is byte-identical across that change |
| handlers | one entry point per level (seven), each noting its level and joining a common path, so levels nest: the context is parked in the TCB on the way into the outermost handler only, and the switch is taken on the way out of that one only, because the frame a nested handler returns to is not a task's |
| idle | CPUM (0x8040) bit 3 halts the core until an interrupt, as the camera's own idle tasks do; em10emu then jumps virtual time to the next timer event |
| the other two cores | their reset vector goes in the NAND controller's register window (0x98D00140 for CPU1, 0x98D00144 for CPU2) and bits 24 and 25 of the system controller's 0x988000D8 let them run — in that order |
| spinlocks | `bset Dm,(An)` ORs a mask into a byte and sets Z when those bits were clear, so it is an atomic test-and-set; `bclr` releases. The stock kernel's own cross-core lock is exactly this, on **0x8FE00000** bit 0 (0x47001B6D, reached from `set_flg` through 0x7D9A7730), so this kernel uses bits 1 and 2 of the same word and the two can never collide |
| inter-core yield | one core yields another by writing that core's mailbox, the same register the stock RTOS posts cross-core requests to |

A context is the frame the hardware and `movm` build between them: the core
pushes PSW then PC, and `movm [other,d2,d3,a2,a3],(sp)` pushes d2 d3 a2 a3 d0
d1 a0 a1 mdr lir lar and one word it steps over on the way back — 14 words in
all, restored by `movm (sp),[...]` and `rti`. `port/portasm.S` has the map.
Three things cost time and are worth knowing:

- **`mov sp,(a0)` and `mov (a0),sp` are not instructions.** Save and load SP
  through an address register that the frame already holds (a1).
- **`rti` restores only the low half of PSW**, so the initial PSW a task starts
  with has to fit there: 0x0F00 is interrupts enabled with every level
  unmasked.
- **Read-only data belongs in its own section.** `tools/isacheck.sh`
  disassembles anything executable, and a pointer table in `.text` decodes as
  AM33 and fails the check.
- **The two kernel spinlocks have to be recursive per core.** FreeRTOS's
  `vTaskSuspendAll` takes the task lock and keeps it, and a critical section
  entered while the scheduler is suspended asks for it again; a bit in a word
  cannot tell that from another core holding it. The symptom was all three
  cores spinning on the same bit with nobody holding it, and
  `EMU_IOTRACE=0x8fe00000,4` showing the sequence plainly: take task, take
  ISR, release ISR, take task again. The owner and depth now sit beside the
  lock, which is safe because only the owning core reads its own entry and it
  has interrupts off while it holds the lock.
- **Writable data is linked at the uncached view of the same bytes**
  (+0x40000000; load address stays in the cached window so the image is one
  block). Three cores share the ready lists, the TCBs, the heap, the stacks
  and the locks, the data cache is not coherent between cores — the firmware
  carries a flush routine at 0x7D9DBDFA and its own plugin loader links
  `.data` this way for the same reason — and **em10emu models no data cache**,
  so a coherency bug here would not show up in the emulator at all. Doing it
  by construction was the only way to not be guessing.

## The µITRON layer

`openkernel/itron/` is the service-call set the camera's code actually uses —
every call the ABI section lists, which is the tasks (`acre_tsk`, `act_tsk`,
`ext_tsk`, `exd_tsk`, `del_tsk`, `sus_tsk`, `rsm_tsk`, `wup_tsk`, `iwup_tsk`,
`slp_tsk`, `dly_tsk`, `chg_pri`, `get_tid`), the flags, semaphores, message
buffers, data queues, mailboxes, mutexes and both kinds of memory pool, the
dispatch pair and `get_tim` — on top of FreeRTOS, with µITRON's error codes,
its 1..16 priority range (inverted onto FreeRTOS's scale) and its ids. 30
checks in `itron/selftest.c` run at boot and pass.

Four places where µITRON's semantics needed something FreeRTOS does not have:

- **`ext_tsk` leaves a task dormant, not gone.** A µITRON task that exits can
  be activated again, and the camera's code does that; FreeRTOS has no dormant
  state, so what a task was created with — entry point, exinf, stack size,
  priority — is kept beside its slot and the next `act_tsk` builds it afresh.
  `exd_tsk`, which the camera's dynamically created tasks end with, is the one
  that gives the slot back for good.
- **`wup_tsk` is counted**, so it maps onto a counting task notification
  rather than a suspend/resume pair: a wake-up that arrives before the sleep
  is not lost, which is what the count is for.
- **`TSK_SELF` and `TPRI_INI`** (both 0) are what the camera passes most
  often: the running task, and the priority it was created with.
- **`chg_pri`, `act_tsk` and `get_tid` need a handle-to-id lookup**, which is
  a scan of the per-core table; it is short because the tables are indexed by
  the local id.

**An id means on this kernel what it means on the camera**: `cpu << 12 |
local`, so every class has a table per core indexed by the local part, and an
id with no core field is the calling core's own — which is what the camera's
code passes when it means "mine". `set_flg` on the camera reads the core out
of the id the same way (`(id & 0x7000) >> 12` checked against the kernel
block's core count at +0x17C, `id & 0xFFF` against the per-class limit at
+0x3C), so the arithmetic is not an invention of this port. Each class has a
`cre_*(id, pk)` taking the id the configuration gives it beside the
`acre_*(pk)` that picks a free one on the calling core, and a task created by
either gets the core affinity its id names. One thing FreeRTOS does not carry
is µITRON's `maxmsz`: a message buffer's cap is kept beside the handle and
`tsnd_mbf` answers `E_PAR` over it, the way the camera's does.

**Event flags are written out by hand rather than mapped onto FreeRTOS event
groups.** An event group carries 24 bits; `od flg all` on a stock boot shows a
0x80000000 pattern in use, so the camera needs all 32. The implementation is a
pattern plus a waiter list, where each waiter is a frame on the waiting task's
own stack, released by `set_flg` under a critical section — including
`TA_WSGL|TA_CLR`, which is the attribute every one of the camera's own flags
carries.

Message buffers map onto FreeRTOS message buffers, which keep message
boundaries the way µITRON's do; semaphores onto counting semaphores.

**Every class the camera's kernel offers is implemented**, because its drivers
use far more than flags and message buffers (`notes/ksurface.txt` counts the
callers):

| class | how |
|---|---|
| data queues | a FreeRTOS queue of one word per item, which is what a µITRON data queue carries. `dtqcnt` 0 means a queue with no buffer, where a sender waits for a receiver; that is approximated with room for one, and the only difference a caller can see is that its first send does not block. `fsnd_dtq` drops the oldest to make room, as the forced send must |
| mailboxes | written out here rather than mapped: a mailbox copies nothing, the queue is threaded through a header at the front of each message, and `TA_MPRI` orders the messages by the priority in that header (the camera's `TAKE_UTIL_IN` is `TF\|MF`). A counting semaphore carries the waiting |
| mutexes | a FreeRTOS mutex, which is `TA_INHERIT` exactly. `TA_CEILING` is refused with `E_NOSPT` rather than quietly locking like an ordinary mutex — and the protocol is a two-bit field, not a flag, so the check is `(atr & 3) == TA_CEILING`; as a mask it refused `TA_INHERIT` too |
| fixed-size pools | one allocation at creation, carved into blocks on a free list threaded through the blocks themselves, with a counting semaphore for the waiting; a release from outside the pool's own memory is `E_PAR` |
| variable-size pools | the kernel heap against a byte budget per pool, with the size in a word in front of each block. Not the camera's allocator and it does not fragment the same way, so a pool that fits here might not fit there |

The budget of a variable pool moves under a critical section but the
allocation itself happens outside one: heap_4's `pvPortMalloc` suspends the
scheduler, and suspending the scheduler with interrupts off and the task lock
held is a deadlock — which is how the first run of this hung.


The register-level signatures the thunks need, read off the stock wrappers'
call sites — the ABI section below has the finished table, with the frames
and the two timeouts that were inferred here confirmed:

| call | arguments | frame |
|---|---|---|
| `set_flg` 0x7D9A682B | d0 id, d1 setptn | `[d2,d3,a2,a3],0x14` |
| `clr_flg` 0x7D9A0C1D | d0 id, d1 clrptn | `[d2,d3,a2,a3],0x14` |
| `twai_flg` 0x47001E45 | d0 id, d1 waiptn, a1 mode (byte), a0 &flgptn, (4,sp) timeout | `[d2,d3,a2,a3],0x28` |
| `sig_sem` 0x7D9A6935 | d0 id | `[d2,d3,a2],0x10` |
| `twai_sem` 0x7D9A8156 | d0 id, d1 timeout | `[d2,d3,a2,a3],0x18` |
| `tsnd_mbf` 0x7D9A7F81 | d0 id, a0 msg, d1 size, a1 timeout | `[d2,d3,a2,a3],0x28` |
| `trcv_mbf` 0x7D9A7BA0 | d0 id, a0 msg, d1 timeout | `[d2,d3,a2,a3],0x20` |
| `acre_tsk` 0x7D9A06D3 | a0 T_CTSK | `[d2,a2,a3],0x14` |
| `dly_tsk` 0x7D9A173B | d0 ms | `[d2,a2,a3],0x10` |


## Interrupt registration

The camera's drivers do not install handlers themselves; they ask the kernel,
through `irq_register` (0x7D9C5AB8, which em10emu already logs), about a
hundred times over a boot. `board_irq_register(irq, core, level, fn, arg)` is
that facility here, and the kernel's own tick and cross-core yield go through
it like anything else — there is no special case for them in the dispatch any
more.

- One handler per IRQ (122 of them, the range the firmware's own call takes),
  shared by the cores, with a count each so a test can see arrivals;
  the route register in the target core's block decides which core takes it.
- Seven vectors, one per interrupt level, so a handler can be registered at
  any level and not just the kernel's. `main.c` proves it with timer channel 2
  at **level 2**, above the kernel's level 4: those interrupts arrive while a
  level-4 handler is running, which is the nesting the vector is written for.
  199 of them landed in 200 ms, the dispatcher counted the same 199, and
  unregistering stopped them dead.
- An IRQ nobody claims has its route cleared rather than being left to
  re-assert, which is what the single-vector version did for everything that
  was not the tick or the mailbox.

## The camera's own configuration

`config/camera_config.h` is generated by `tools/genconfig.py` from the static
task tables in block 00 (via `tools/kernel.py`) and from `od tsk|sem|flg|mbf
all` captured off the firmware's own shell, which is the only place the
parameters of the dynamically created objects exist. `config/camera.c`
instantiates the whole of it on this kernel at boot, and
`config/od-all.txt` is the capture it was generated from, so the header
rebuilds from the repo alone.

What it takes on this kernel: **206 tasks** (144 on CPU0, 46 on CPU1, 16 on
CPU2), 123 semaphores, 231 event flags and 260 message buffers, all created
with the camera's own ids, priorities, counts, patterns and sizes, and none
refused. It costs **760 KiB of heap**, of which the task stacks are 608 KiB as
the camera sizes them and the message buffers 118 KiB, so `configTOTAL_HEAP_SIZE`
is 2 MiB now. Six of the camera's stacks are smaller than FreeRTOS's own
minimum and are grown to it (in the spliced build the floor is 2 KiB for
every task, because the camera's interrupt handlers run on the stack of
whatever task they interrupt and 768 bytes overflowed the idle task's as soon
as its drivers started registering handlers). The tasks are created with a
stub body, and the
ones the camera creates dormant stay dormant here — which is all but one of
them, since the stock kernel's own boot is what activates the rest.

Each row carries the task's **entry point, exinf and static stack** as well
(`tools/kernel.py` reads all three out of the 0x1C-byte static rows), so the
spliced build creates the camera's tasks with the camera's own bodies rather
than a stub; the standalone build uses a stub, since the firmware's code is
not in that image. Every task also carries the camera's own name for it into
its FreeRTOS TCB (`itron_next_name`, set just before each create), which is
what makes a stalled boot legible — µITRON has no task names, so nothing else
would.

One thing the splice does not use yet is the three class-L tasks' **static
stack addresses**: this kernel places every stack from its own heap. Nothing
has needed otherwise, but if one of those tasks turns out to care where its
stack is, that is where to look.

The spot checks in `cam_config_check` are against the camera's numbers rather
than the table's own: `chg_pri` on CPU0's task 57 (`S_SHELL`, priority 12) and
on CPU2's task 1 (`BOOT_CPU2`, priority 1) are accepted, CPU1's task 60 — an
id the camera does not configure — is refused with `E_NOEXS`, event flag 1
exists on each of the three cores, and CPU0's message buffer 1 (`ADJ_EXEC`,
160 bytes of 16-byte messages) takes a 16-byte message and refuses a 17-byte
one.

## The stock kernel's ABI

The camera's compiled code never calls its kernel by name: the call site holds
the address. So the open kernel puts a thunk at each of those addresses, in
the register convention the camera's compiler used. `abi/abi.S` has the
thunks, `board/kernel.ld` and `board/splice.ld` place them (and assert each
one landed), `abi/abi.c` is the C half, and `abi/selftest.c` reaches every one
of them through its literal address, which is how the camera's own code will
reach it — 51 checks at boot, all passing.

**A thunk is a five-byte `jmp` at the entry point and a body in this kernel's
own text.** It has to be: the entry points are as little as **eight bytes
apart** (0x7D9A19CA and 0x7D9A19D2), so a 29-byte body at one of them buries
the next, which is exactly what the earlier build did to `ext_tsk`'s
neighbour without anyone noticing.

**The frame is part of the entry point.** `call addr,[regs],imm` does the
callee's prologue at the call site: it writes the return address at the
*caller's* own sp, saves `regs` at the top of the imm-byte frame it allocates,
and the matching `ret [regs],imm` adds imm to sp, restores those registers
from below the new sp and jumps to the word the new sp points at (the ISA
manual's RET; `retf` is the same with the return address taken from MDR, which
is why a leaf can use it). Three things follow: a thunk must return with
exactly the `[regs],imm` its call sites name, because the saving already
happened; stack arguments start at the caller's sp+4, since sp+0 is the return
address; and the callee finds its caller's first stack word at imm+4 from its
own sp, which is where the stock `twai_flg` reads its timeout (`mov (44,sp),d0`
with imm 0x28).

Two ways to get that wrong, each of which cost a run off into nowhere first: a
stub that calls out **without making room** overwrites its own return address,
because CALL writes the new one at the caller's sp, where the old one already
is; and **GAS reads a numeric `call` operand as the displacement**, not as the
target, so `call 0x7D9A682B` from code at 0x7D9C5B74 aims at 0xFB36C39F. The
call targets are `stock_*` symbols the linker script sets, which also gives
the asserts something to compare the thunks against.

**A frame has to be read off the call sites, never guessed.** `sns_ctx` was
given `[d2,a2,a3],0x10` from memory before `tools/ksurface.py` was asked, and
its real frame is `[],0`; the thunk then returned with `ret [d2,a2,a3],0x10`,
which restored three registers from a caller's stack it had no business in and
left `a2` holding an object id. The camera's `OlyQueueRead` then dereferenced
it and died three calls later. **The self-test could not catch it**, because
`abi/abi.S`'s own stock-convention caller used the same wrong frame on the way
in: both sides agreed. The frame in `notes/ksurface.txt` is the one the
camera's own call sites specify, and it is the only authority.

**Two conventions on one ISA.** Modern GCC's mn10300 ABI is not the camera
compiler's: it passes only two arguments in registers (d0 and d1, pointers
included), puts the rest on the stack from sp+12, and has the callee save its
own registers with `movm` and be called as `call f,[],0`. So a thunk packs the
stock convention — d0, d1, a0, a1 and the caller's first stack word — into a
`struct abi_args` below its own frame and hands the C shim a pointer, which is
the one argument both conventions put in d0.

**`trcv_mbf` takes no size at all.** The receiving buffer is the message
buffer's own `maxmsz`, so the shim looks that up (`itron_mbf_maxmsz`) rather
than trusting the caller's stack.

### What is answered

37 of the 92 entry points, which is 78% of the 1314 call sites outside the
kernel. `notes/ksurface.txt` lists all of them with the name where it is
known; these are the ones that answer, with where the name comes from:

| call | address | how it was identified |
|---|---|---|
| `acre_tsk` | 0x7D9A06D3 | the wrapper's own trace string, `acre_Task1` |
| `act_tsk` | 0x7D9A07DD | `acre_Task2` / `OlyTaSt`; dormant→start, else count the activation, E_QOVR at 255 |
| `chg_pri` | 0x7D9A0A18 | takes TPRI_INI from the TCB's +0x50, which is the initial priority |
| `del_tsk` | 0x7D9A16CE | `OlyTaDl` |
| `sus_tsk` | 0x7D9A77BB | `OlyTaSp` |
| `wup_tsk` / `iwup_tsk` | 0x7D9A8540 / 0x7D9A24D4 | `OlyTaWu`, both of them; the second takes the handler-context check |
| `exd_tsk` / `ext_tsk` | 0x7D9A19CA / 0x7D9A19D2 | the first frees what the kernel allocated for the task, the second only re-activates it if its count is up |
| `get_tid` | 0x7D9A1C14 | reads the running TCB's id at +0x10 into (a0); the second most called entry point of the lot |
| `dly_tsk` | 0x7D9A173B | `OlyTaSS` |
| `dis_dsp` / `ena_dsp` / `sns_dsp` | 0x7D9A16D7 / 0x7D9A17C7 / 0x7D9A6CAE | `OlyTaDD` / `OlyTaED`; they set, clear and read the third flag byte at kernel block +0x1C |
| `get_tim` | 0x7D9A1C58 | copies the two words at kernel block +0x24 |
| `acre_flg` | 0x7D9A01E1 | `acre_Event1` |
| `set_flg` / `iset_flg` | 0x7D9A682B / 0x47001A05 | `OlyEvSt` / `iOlyEvSt` |
| `clr_flg` | 0x7D9A0C1D | `OlyEvCl` |
| `wai_flg` / `twai_flg` | 0x7D9A8314 / 0x47001E45 | the first reads no stack argument, so it is the one without a timeout |
| `acre_sem` | 0x7D9A0635 | `acre_Semapore1` [sic] |
| `del_sem` | 0x7D9A1447 | `OlySmDl` |
| `sig_sem` / `isig_sem` | 0x7D9A6935 / 0x7D9A228E, 0x7D9A2226 | `OlySmSi` and its i-form; the third is what the camera's own tick handler signals every fifth millisecond |
| `wai_sem` / `twai_sem` | 0x7D9A8454 / 0x7D9A8156 | as with the flags: no stack argument, no timeout |
| `acre_mbf` | 0x7D9A0259 | `acre_Queue1`; packet {atr, maxmsz, mbfsz, buffer} |
| `del_mbf` | 0x7D9A12F3 | `OlyQeDl` |
| `tsnd_mbf` / `trcv_mbf` | 0x7D9A7F81 / 0x7D9A7BA0 | `OlyQeWr` / `OlyQeRd` |
| `acre_dtq` / `trcv_dtq` | 0x7D9A0127 / 0x7D9A79D4 | the cross-core call machinery's own queue, around `cpu_call` |
| `sns_ctx` | 0x47001B0A | reads the in-kernel flag byte; 180 call sites, the most called of all — it is how `OlyEventSet` and its like choose between the call and its i-form |
| `isig_tim` | 0x7D9A236F | counts the tick at kernel block +0x04 and insists on a handler context; nothing to do here, since this kernel's tick is its own |
| `irq_register` | 0x7D9C5AB8 | the thunk exists but the splice leaves the camera's own in place (below) |

**Two of those names came out of the camera's own code rather than out of
reading the functions.** Every one of the seven `Oly*` wrappers hands a short
name to its trace call — `OlyEvSt`, `OlyQeRd`, `OlyTaDD`, `acre_Queue1` — and
that name is loaded into a0 *immediately after* the kernel call it wraps. So
the string table identifies entry points mechanically: find each `Oly*` or
`acre_*` string, find the instruction that references it, and look back for
the nearest `call` into the kernel's address range. It is a hint rather than
proof (the nearest call is sometimes the wrapper's own `dis_dsp`), and every
one above was checked against what the function does — the error codes it
returns, which control-block table it indexes, whether it parks the caller.

### Three entry points in on-chip SRAM

`twai_flg`, `iset_flg` and `sns_ctx` are hot paths the stock kernel keeps at
0x47001000 onwards, where the camera's boot copies that page from 0x7E9DA800
in block 00 before the kernel starts. Nothing can be linked there, so
`abi_init()` writes a five-byte `jmp` to the thunk's body at each one, byte by
byte because two of the three are at odd addresses and the MN103S cannot do a
misaligned word access.

Which three they are is measured: of the SRAM routines the firmware calls,
**only these have a caller outside the kernel's own code**. The lock/unlock
pair at 0x47001B7F / 0x47001BFE, with 90 and 135 call sites, is called only by
the kernel itself and goes away with it — so it needs no answer at all, which
removes it from the list of things left to do.
## How the stock kernel dispatches, for comparison

Reading the firmware's own dispatcher (0x7D9C58D5 and the six copies 0x3E
apart) settled three things about this port:

- The pending registers are `+0x200 + 4·L` for L = 0..6, one per level, with
  no modulo — this port had level 6 reading level 0's register, and that is
  fixed.
- The groups it acknowledges are 0x8900 + 4·(16 + L), and it drops IR[0] with
  `(L << 12) | 0x101` exactly as this port does, which is the first outside
  confirmation of that trick.
- The three flag bytes at kernel block +0x1C are in-kernel, dispatch-disabled
  and the per-task dispatch flag `dis_dsp` sets; the preamble of every service
  call reads the first two and answers E_CTX, which is why a nameless entry
  point can be recognised by that preamble alone.
- It sets PSW bit 11 on the way in, so the stock kernel's handlers *do* nest.
  This port's do not, and that is a decision rather than an omission: the two
  kernel spinlocks are recursive per core (`vTaskSuspendAll` needs them to
  be), so a nested handler calling a service call would be let straight into a
  critical section the outer handler is holding. Nesting here would need the
  lock to know the context and not just the core, which is work for the day
  the camera's own drivers are on this kernel and need the latency.

## The whole call surface, measured

`tools/ksurface.py` reads the call graph in `disasm/fw.db` and lists every
address in the kernel's own code (0x7D9A0000..0x7D9A9400) that the rest of the
firmware calls, plus the three entry points in SRAM and `irq_register`. That
is the real size of the ABI: **92 entry points, of which 37 are answered and
2 are not service calls at all** — one is c_start's hand-off (a bare `jmp`
into the kernel's own start) and the other is a `call` decoded out of the
static object tables around 0x7D9AC700, whose only "caller" is inside that
data. 53 are left, and they are the quiet tail: the answered ones cover
**1033 of the 1314 call sites**.

`notes/ksurface.txt` is the list, most called first. For each entry point it
prints what a thunk needs and what can be read mechanically:

- **the frame** its call sites specify, and every one of the 92 is called with
  a single consistent `[regs],imm` — which is also a check on the reading: two
  different frames for one address would mean the address is wrong.
- **the class** of object it works on, from which control-block table it
  indexes off the kernel block. The 14 tables at +0xCC..+0x100 are the
  µITRON 4.0 classes **in the spec's own order** — tsk, sem, flg, dtq, pdq,
  mbx, mtx, mbf, por, mpf, mpl, cyc, alm, isr — which the known calls confirm:
  `acre_tsk` indexes +0xCC, `sig_sem` +0xD0, `set_flg` +0xD4 and `tsnd_mbf`
  +0xE8, all exactly where that order puts them.
- **the argument registers** its call sites load, which is a hint and no more:
  the heuristic reads back eight instructions and picks up whatever the
  caller happened to be holding.
- **the name**, for the 37 that have one.

`ksurface.py --traps` writes `openkernel/abi/traps.S` and `traps.ld`: a stub
for every entry point with no thunk, which is what makes the splice below a
feedback loop instead of 53 more functions to read.

What settled an identification, in order of how much it was worth:

1. **The wrapper layer's own trace strings** (the ABI section above): the
   camera names each service it wraps, right beside the call.
2. **What the function returns.** The µITRON error codes are distinctive:
   E_RSATR (-11) means it validates an attribute, so it creates something;
   E_DLT (-51) means waiters have to be woken, so it deletes something;
   E_QOVR (-43) means it counts something up to a limit (an activation, a
   wake-up, a semaphore); E_ILUSE (-28) on a flag means the TA_WMUL check,
   which only the wait has.
3. **Which context check it makes.** 0x7D9A185B is the check the
   task-context calls make and 0x7D9A183E the one the handler calls make, so
   a pair like `wup_tsk` / `iwup_tsk` tells itself apart.
4. **Whether it parks the caller.** The wait path writes the wait mode and
   pattern into the TCB at +0x60, sets the state halfword to 4 or 8 and
   queues the task (0x7D9A4D43); a polling call has no such path, and a call
   with no stack argument has no timeout.
## Running the camera's own software on it: the splice

`./splice.sh` builds the kernel into a real firmware image and boots it:

```sh
cd openkernel && ./splice.sh 5      # 5 virtual seconds
```

`make splice` links the same sources against `board/splice.ld` instead, and
`tools/splice.py` writes the result into a copy of the dissected v1.4
firmware (`patched/splice.dissected`). Nothing is guessed: the packer checks
that every stub landed on the address in its own name, that the hand-off
points hold the instruction they are expected to hold, and that nothing of the
kernel's own image goes anywhere but over 0xFF padding.

**The hand-off is three instructions.** `c_start`'s last call is `call
0x7D9A008C,[],0`, and 0x7D9A008C is a bare `jmp` into the stock kernel's
per-core start; CPU1 and CPU2 reach that start the same way, through a `jmp`
at the end of their own boot paths (0x7D999448 and 0x7D999844). The splice
replaces those three jumps, and gets the machine with everything c_start did —
clocks, the MMU windows, the caches, the SRAM page, the first 28 interrupt
registrations — already done.

**The other two cores arrive first.** c_start releases them long before the
hand-off: CPU1 reaches its jump at t=0.4 ms and CPU0 hands over at 2.8 ms. So
this kernel inherits them mid-boot, and their wait cannot be in its `.text` —
which is not in RAM yet at 0.4 ms. The first spliced build ran four
instructions of unloaded padding on CPU1 and died on a misaligned write. The
wait lives in the stock kernel's own code instead, in the gap between the
hand-off and the lowest entry point (0x7D9A0094..0x7D9A0127), and spins on a
magic word until CPU0's scheduler is up.

**Getting the kernel's own code into RAM took a patch nobody expected.**
`patch.py load-padding` stretches the first entry of the section table so
c_start's copy covers the padding — but **that copy does not run in c_start at
all**: the table is walked from inside the kernel, by the boot task the
kernel's own start activates (the 0x21D800 read happens at t=3.2 ms, after the
hand-off at 2.8 ms). What does run early is the one read c_start makes itself,
of 0x7D9A0000..0x7DA70800, before it even releases the other cores; its size
is computed as `end + (-0x7D9A0000)`, and raising that one constant stretches
the read through the padding this kernel is linked into. It costs 3.5 MB of
flash reading at boot instead of 0.8 MB, and leaves the end-of-code global the
same instruction stores untouched.

**Where everything lives.** Code, rodata and data go at 0x7DC9E000, inside the
403 KB of 0xFF padding at 0x7DC9D803; the vector page is 64 KiB-aligned at
0x7DCB0000 because a core takes the top half of its address out of 0x801C.
`.bss` — the heap, the task stacks, the ready lists, the locks, 1.6 MB of it —
goes at the **uncached alias of the largest padding run**, 0x7E9DB800 onwards,
which is 1.75 MB that nothing loads and nothing refers to; uncached because
three cores share all of it and no data cache here is coherent. The heap is
1.5 MiB in this build rather than 2, to fit.

**The camera's own tasks, with the camera's own entry points.**
`config/camera.c` creates the whole configuration — 206 tasks, 123 semaphores,
231 event flags, 260 message buffers, 6 data queues, 1 mailbox, 833 KiB of
heap — with the entry point, the exinf and the priority the static tables give
each task (`tools/kernel.py` reads exinf now too, and `genconfig.py` emits
it). The three TA_ACT tasks are BOOT_CPU0, BOOT_CPU1 and BOOT_CPU2, one per
core, and starting the scheduler is what sets the camera's boot going.

### What the traps are for

Every entry point with no thunk gets a five-byte `jmp` to a stub that logs the
call — the address, the call site, the arguments in the stock convention — and
answers E_OK, three lines per address and then quiet:

```
[trap] 7d9a8454 from 7dacf9f3 cpu0  d0 00000012 d1 00000000 a0 00000000 ...
```

So the boot names the call it wants next, with the register values it passes,
instead of 53 functions being read on spec. That is how every identification
in this session was prioritised: `act_tsk` and `chg_pri` first because
BOOT_CPU1 wanted them, then `wai_flg`, then the data-queue pair the cross-core
machinery uses, then `dis_dsp` — 2000 calls a second, which is what the camera
uses for mutual exclusion. **The boot now asks for nothing that is not
answered** (`[trap] 0 entry points wanted`), which is why the remaining 53 are
the quiet tail rather than the next 53 things to do.

Beside it, `splice.c` prints a picture of the camera's tasks once a second,
with the camera's own name for each (`itron_next_name` puts it in the TCB):

```
[tasks] t=3012ms  2 running, 7 ready, 35 waiting, 164 dormant, 0 gone;
        cpu0=PER_EYE_SENSOR cpu1=trapwatch cpu2=BOOT_CPU2:
        PER_EYE_SENSOR* BCHK_MAIN+ S_SHELL+ BOOT_CPU2+ BOOT_CPU1+ ...
```

A boot that stops with nothing trapped stops *somewhere*, and that is what
says where.

### How far it gets

The camera's own boot runs on this kernel, on three cores, and prints its own
markers in nearly the stock order:

```
K.R. · prm · 10/23 16:31 · FlD. · Usr0 · proc · BlD. · ElD. · MlD. · CMI · :-)
stbd 2300073E … · TP INT TIME OUT · [TP] Touch IC F/W Version A not available!!
```

Against a stock boot of the same seconds, what is missing after `CMI` is
`Pr0 · Usr1 · Usr2 · Pr2 · Usr3 · Usr4 · Pr4 · Pr1` — the user- and
process-start phases. The display bring-up reports `[DISPLAY] COLOR MODE PRM
ERROR!!` where the stock boot says `Ns` and goes on, and the touch-panel
messages after it are the same ones the stock boot prints in em10emu. No
service call is refused and no service call is missing; the start-up sequence
simply stops advancing, with a dozen of the camera's tasks ready and the ones
that should run never getting what they are waiting for. That is where the
next session starts.

### Three things the splice taught, each of which had stopped it

- **The camera registers a handler on this kernel's own tick IRQ.** Its kernel
  ticks off the same timer channel, so `irq_register(58, cpu0, …)` lands on
  the line this kernel's tick already owns — and the camera's handler does
  more than tick a kernel: it counts to five and signals a semaphore
  (0x7D9A2226, id 11) that the start-up's own timing hangs off. This kernel
  claimed the IRQ first, so that handler never ran, and the boot went quiet
  after CMI with nothing trapped and nothing to say why. `board_tick_isr`
  chains it now. CPU1 and CPU2 need none of this: their tick IRQs are the
  camera's own and reach it through the fallback below.
- **The camera's `irq_register` clears the other two cores' route** for any
  IRQ it registers, and IRQ 120 is each core's own mailbox — which is how this
  kernel yields a core. The first time the camera registered its own
  cross-core IRQ 120 for CPU1, CPU0's and CPU2's yield stopped arriving and
  the boot wedged with BOOT_CPU1 and BOOT_CPU2 ready and never running. The
  open kernel's own thunk for that call has always left the other cores alone
  for this reason; in the splice the two stores are nops
  (`tools/splice.py IRQ_ROUTE_CLEAR`).
- **The camera waits with dispatch disabled.** `dis_dsp` honoured for every
  switch looked right and wedged everything: the camera's code waits on an
  event flag inside a disabled region, the switch away was suppressed, and the
  task went on running while this kernel's ready lists said it was waiting.
  µITRON would answer E_CTX there; the camera's kernel evidently does not, and
  the flag it sets is per task (0x7D9A16D7 ORs bit 2 into the running TCB's
  byte at +0x10 beside it), so "no dispatch" means *do not preempt me*, not
  *do not let me wait*. The flag is dropped around a voluntary wait and put
  back when the task runs again (`DSP_WAIT` in `itron/itron.c`).

### What the splice leaves to the camera

- **`irq_register` (0x7D9C5AB8) stays the camera's own.** 28 handlers are
  registered through it before the hand-off, and its three per-core tables
  live in the firmware's DRAM rather than this kernel's `.bss`, so they
  survive it while anything recorded here would not. `board_irq_handler`
  looks an IRQ up there when nothing of this kernel's own claims it, and calls
  it the way the stock dispatcher does — with no arguments, `calls (a0)`.
- Flashing it on the camera is still untried. The image
  is a block 00 like any other in `patched/`, so the card route installs it,
  and the recovery route is the one `notes/README.md` describes.
## What it would take to run the camera on it

The kernel runs, and the camera's own software runs on it as far as the
section above describes. These are the parts, in the order they had to be
solved:

1. ~~**Three cores and the object ids that span them.**~~ **Done, by a
   different route than the camera takes.** The camera runs three separate
   kernels with cross-core IPC; this runs the three cores as one FreeRTOS SMP
   kernel over one object space, and gets the camera's model back by pinning
   each task to a core with `vTaskCoreAffinitySet` — which is what the core
   number in an object id means. A cross-core call then needs no
   `CPUCONN`/`CPUCALL` forwarding at all, because the object is simply there,
   and `cpu_call` (0x7D9C9CD8) is firmware code outside the kernel, so it
   stays and works: what it needed was the data-queue pair it builds its
   channels out of (`acre_dtq`, `trcv_dtq`), which is answered.
2. ~~**Interrupt registration.**~~ **Done**, and in the splice it is the
   camera's own: `board_irq_register` is this kernel's facility for its own
   tick and yield, and anything the camera registers through 0x7D9C5AB8 is
   found in the firmware's own tables by `board_irq_handler`. The two things
   that had to give were the camera's handler on this kernel's tick IRQ and
   its clearing of the other cores' routes — both in the splice section.
3. ~~**Kernel start-up.**~~ **Done.** The camera's whole configuration is
   created on this kernel with the camera's own ids, entry points and exinf,
   and everything `c_start` does before its kernel — clocks, caches, the
   section copy, the SRAM page — still runs, because the splice takes the
   machine at the instruction where c_start hands its own kernel the machine.
4. ~~**The other entry points.**~~ **Mostly done**: 37 of 92 answered, 78% of
   the call sites, and the boot asks for nothing that is not. The remaining 53
   are a tail the camera's start-up has not reached; `notes/ksurface.txt` has
   them with each one's frame and object class, and a trap stub at each one
   means the boot will name the next one it wants rather than it being
   guessed.
5. **Code that reads kernel internals directly.** Still open, and now the
   likeliest thing in the way: the shell's `od` command, `ref_tsk`'s callers
   and whatever else walks the TCBs or the 0x18C-byte kernel block read fields
   this kernel does not have. Nothing of that *traps*, because reading memory
   is not a call — a caller simply gets whatever the padding holds. The
   `ref_*` calls (0x7D9A4FFF `ref_dtq`, 0x7D9A50E6 `ref_flg`, 0x7D9A51B8
   `ref_mbf`, 0x7D9A52C1 `ref_mbx`, 0x7D9A5399 `ref_sem`, 0x7D9A546B
   `ref_tsk`, from `notes/rtos.md`) are the half of this that *can* be
   answered, and the packets they fill are documented there.
6. **Timing.** The camera driver misses frames when interrupt latency slips —
   em10emu had to be tuned to 3 ns per instruction before live view ran at all.
   A kernel with different critical-section behaviour would have to be measured
   against that, not assumed.
7. ~~**The ABI thunks.**~~ **Done** for the 37, with the convention, the
   five-byte-stub form and what the 51 self-test checks prove in the ABI
   section.

So the honest staging now is: the kernel owns all three cores and answers the
camera's service calls at the camera's own addresses; the camera's software
boots on it through its early phases; what is left is the start-up sequence
that stops after CMI, and then the same thing **on the camera itself** rather
than in the emulator. Item 5 is where this stops being a port and becomes a
rewrite of the camera's system software.

### What to do next, in order

1. **Find what the start-up waits for after CMI.** The task snapshot says
   which of the camera's tasks are ready and which are waiting; the stock boot
   prints `Ns` where this one prints `[DISPLAY] COLOR MODE PRM ERROR!!`, and
   `Ns`/`Nr` look like a pair, of which only `Nr` appears here. Comparing a
   stock boot and a spliced one under `EMU_CALLS` around that point would say
   which call returns something different.
2. **Answer the `ref_*` calls**, whose packet layouts are already read
   (`notes/rtos.md`), and see what else reads kernel internals.
3. **Keep the loop going.** Every identification this session came from the
   boot asking, not from reading the call graph; the remaining 53 are in
   `notes/ksurface.txt` with frames and classes, and the four things that
   settle one are listed under the call surface.

### Running it on the camera

The image is block 00 of a firmware BIN, so the card route installs it the way
every build in `patched/` goes on: write it as `DCOLYMP/E1131400.BIN` and power
on holding OK. **It is recoverable** — the card updater lives in the second
boot stage at flash 0x40020000, below block 00, and the hold-OK update has
already been done from a build that did not boot (notes/README.md). What the
camera would do is print on the console UART pads, which means opening the
body to see anything; the rear monitor, the lens and the shutter are all driven
by firmware this kernel does not have.
