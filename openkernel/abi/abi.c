/* The C half of the stock kernel's ABI: one shim per entry point, unpacking
 * the stock convention (abi/abi.h) and calling the µITRON layer. */
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "itron.h"
#include "abi.h"

/* The camera passes an object id sign-extended from a halfword (`exth d0` at
 * the head of every one of these calls), and bit 15 marks the class-L tasks,
 * whose local ids continue the same numbering as the ordinary ones. */
static ID id_of(uint32_t d0) { return (ID)(uint32_t)(d0 & 0xFFFFu); }

uint32_t abi_set_flg(struct abi_args *a)
{
	return (uint32_t)set_flg(id_of(a->d0), a->d1);
}

/* iset_flg (0x47001A05, in SRAM) is what the `iOlyEvSt` wrapper calls when
 * it is on an interrupt's side of 0x47001B0A below: same arguments as
 * set_flg, the release done the FromISR way. */
uint32_t abi_iset_flg(struct abi_args *a)
{
	return (uint32_t)iset_flg(id_of(a->d0), a->d1);
}

/* 0x47001B0A, the most-called entry point of the lot (180 call sites): the
 * stock one reads the first of the two flag bytes at kernel block +0x1C and
 * answers whether the caller is inside the kernel — which is how `OlyEventSet`
 * and its like choose between set_flg and iset_flg.  Here that is whether
 * this core is in an interrupt. */
uint32_t abi_sns_ctx(struct abi_args *a)
{
	(void)a;
#if configNUMBER_OF_CORES > 1
	return xPortInIsr() ? 1 : 0;
#else
	return 0;
#endif
}

uint32_t abi_clr_flg(struct abi_args *a)
{
	return (uint32_t)clr_flg(id_of(a->d0), a->d1);
}

/* d0 id, d1 waiptn, a1 the wait mode as a byte, a0 where the pattern goes,
 * and the timeout on the stack. */
uint32_t abi_twai_flg(struct abi_args *a)
{
	return (uint32_t)twai_flg(id_of(a->d0), a->d1, a->a1 & 0xFF,
	                          (FLGPTN *)a->a0, (TMO)a->s0);
}

/* wai_flg (0x7D9A8314) and wai_sem (0x7D9A8454, 71 call sites) are the
 * timeout-less pair of the two `twai_*` calls above: the stock ones park the
 * caller with the same checks and no timeout at all (neither reads a stack
 * argument), so they are those calls with TMO_FEVR. */
uint32_t abi_wai_flg(struct abi_args *a)
{
	return (uint32_t)twai_flg(id_of(a->d0), a->d1, a->a1 & 0xFF,
	                          (FLGPTN *)a->a0, TMO_FEVR);
}

uint32_t abi_wai_sem(struct abi_args *a)
{
	return (uint32_t)twai_sem(id_of(a->d0), TMO_FEVR);
}

/* get_tid (0x7D9A1C14, 80 call sites — the second most called of the lot):
 * a0 is where the running task's id goes, as a halfword, with the core in it
 * the way every other id this kernel hands out carries it. */
uint32_t abi_get_tid(struct abi_args *a)
{
	ID id = 0;
	ER e = get_tid(&id);

	if (a->a0) *(uint16_t *)a->a0 = (uint16_t)id;
	return (uint32_t)e;
}

uint32_t abi_sig_sem(struct abi_args *a)
{
	return (uint32_t)sig_sem(id_of(a->d0));
}

uint32_t abi_twai_sem(struct abi_args *a)
{
	return (uint32_t)twai_sem(id_of(a->d0), (TMO)a->d1);
}

/* d0 id, a0 the message, d1 its size, a1 the timeout. */
uint32_t abi_tsnd_mbf(struct abi_args *a)
{
	return (uint32_t)tsnd_mbf(id_of(a->d0), (const void *)a->a0, a->d1,
	                          (TMO)a->a1);
}

/* d0 id, a0 where the message goes, d1 the timeout — and no size, because the
 * caller's buffer is the buffer's own maxmsz. */
uint32_t abi_trcv_mbf(struct abi_args *a)
{
	ID id = id_of(a->d0);
	return (uint32_t)trcv_mbf(id, (void *)a->a0, itron_mbf_maxmsz(id),
	                          (TMO)a->d1);
}

/* acre_dtq (0x7D9A0127) and trcv_dtq (0x7D9A79D4), which is what the camera's
 * cross-core call machinery (0x7D9C1EA1 and 0x7D9C9Exx, around `cpu_call`)
 * uses: a queue per call, received with no timeout.  The stock packet reads
 * its attribute as a byte, and little-endian puts that at the same offset as
 * this one's word, so the two layouts agree. */
uint32_t abi_acre_dtq(struct abi_args *a)
{
	return (uint32_t)acre_dtq((const T_CDTQ *)a->a0);
}

uint32_t abi_trcv_dtq(struct abi_args *a)
{
	return (uint32_t)trcv_dtq(id_of(a->d0), (uint32_t *)a->a0, (TMO)a->d1);
}

/* The send side of that machinery, 0x7D9A2122, which is the call the camera's
 * cross-core handler makes: it runs in the mailbox interrupt, it makes the
 * handler-context check (0x7D9A183E) rather than the task one, it hands the
 * word straight to a waiting receiver, and it answers E_TMOUT when the queue
 * is full instead of parking — a polling send from a handler, `ipsnd_dtq`.
 * This is what a cross-core call arrives as: the camera's `cpu_call` posts to
 * the target core's mailbox, its own IRQ 120 handler takes the request off the
 * ring and sends it here, and the CPUSW task on that core receives it. */
uint32_t abi_ipsnd_dtq(struct abi_args *a)
{
	return (uint32_t)ipsnd_dtq(id_of(a->d0), a->d1);
}

/* The create calls the camera's own wrappers use, named by the strings
 * they hand the trace right after making them: `acre_Event1` (0x7D9A01E1),
 * `acre_Queue1` (0x7D9A0259) and `acre_Semapore1` [sic] (0x7D9A0635).  Each
 * takes a packet whose attribute the stock call reads as a single byte, which
 * little-endian puts where this kernel's word is, and the message buffer's
 * is {atr, maxmsz, mbfsz, buffer} — the fourth word, a buffer of the caller's
 * own, is ignored here because this kernel always provides one. */
uint32_t abi_acre_flg(struct abi_args *a)
{
	return (uint32_t)acre_flg((const T_CFLG *)a->a0);
}

uint32_t abi_acre_sem(struct abi_args *a)
{
	return (uint32_t)acre_sem((const T_CSEM *)a->a0);
}

uint32_t abi_acre_mbf(struct abi_args *a)
{
	return (uint32_t)acre_mbf((const T_CMBF *)a->a0);
}

/* And the delete calls behind `OlyQeDl`, `OlySmDl` and `OlyTaDl`. */
uint32_t abi_del_mbf(struct abi_args *a)
{
	return (uint32_t)del_mbf(id_of(a->d0));
}

uint32_t abi_del_sem(struct abi_args *a)
{
	return (uint32_t)del_sem(id_of(a->d0));
}

uint32_t abi_del_tsk(struct abi_args *a)
{
	return (uint32_t)del_tsk(id_of(a->d0));
}

/* get_tim (0x7D9A1C58): a0 is where the two words of the system time go.
 * The stock one copies them out of the kernel block; here they are the tick
 * count, which is milliseconds. */
uint32_t abi_get_tim(struct abi_args *a)
{
	return (uint32_t)get_tim((SYSTIM *)a->a0);
}

/* The handler-side pair of wup_tsk and sig_sem.  Which of each pair is the
 * i-version is not a guess: 0x7D9A185B is the context check the task-context
 * calls make and 0x7D9A183E the one the handler calls make, and these two
 * call the latter. */
uint32_t abi_iwup_tsk(struct abi_args *a)
{
	return (uint32_t)iwup_tsk(id_of(a->d0));
}

uint32_t abi_isig_sem(struct abi_args *a)
{
	return (uint32_t)isig_sem(id_of(a->d0));
}

/* There are two handler-side semaphore signals, 0x7D9A228E (which the
 * camera's `iOlySmSi` wrapper calls) and 0x7D9A2226 (which its own tick
 * handler calls every fifth millisecond, on id 11).  Both check the
 * handler context the same way and both answer E_QOVR, so both are that
 * call here; which of the two the stock kernel means by `isig_sem` is not
 * settled, and nothing so far depends on the difference. */
uint32_t abi_isig_sem2(struct abi_args *a)
{
	return (uint32_t)isig_sem(id_of(a->d0));
}

/* sus_tsk (`OlyTaSp`) and wup_tsk (`OlyTaWu`).  A µITRON wake-up is counted,
 * so it maps onto a counting task notification rather than a suspend. */
uint32_t abi_sus_tsk(struct abi_args *a)
{
	return (uint32_t)sus_tsk(id_of(a->d0));
}

uint32_t abi_wup_tsk(struct abi_args *a)
{
	return (uint32_t)wup_tsk(id_of(a->d0));
}

uint32_t abi_acre_tsk(struct abi_args *a)
{
	return (uint32_t)acre_tsk((const T_CTSK *)a->a0);
}

/* act_tsk (0x7D9A07DD, 37 call sites): d0 is the task id, and 0 means the
 * running task.  The stock one starts a dormant task and otherwise counts the
 * activation up to 255; this one resumes the task the configuration created
 * dormant, which is what the camera's boot tasks use it for. */
uint32_t abi_act_tsk(struct abi_args *a)
{
	return (uint32_t)act_tsk(id_of(a->d0));
}

/* chg_pri (0x7D9A0A18, 49 call sites): d0 the task id or 0 for the running
 * task, d1 the priority or 0 for the one it was created with (the stock one
 * reads that out of the TCB at +0x50). */
uint32_t abi_chg_pri(struct abi_args *a)
{
	return (uint32_t)chg_pri(id_of(a->d0), (int)(int16_t)(uint16_t)a->d1);
}

/* isig_tim (0x7D9A236F): the timer tick, called from the per-core tick
 * handler the camera registers — the stock one takes the kernel lock and
 * counts the tick at kernel block +0x04, and answers E_CTX if it is not
 * called from a handler.  This kernel's tick is its own (board.c), so there
 * is nothing to do but agree.  Anything that reads the stock counter directly
 * is in the same bucket as the rest of the kernel's internals. */
uint32_t abi_isig_tim(struct abi_args *a)
{
	(void)a;
	return (uint32_t)E_OK;
}

/* dis_dsp (0x7D9A16D7, 48 call sites), ena_dsp (0x7D9A17C7, 51) and sns_dsp
 * (0x7D9A6CAE) — the camera's wrappers call the first two `OlyTaDD` and
 * `OlyTaED`, task dispatch disable and enable, and that is what they do: they
 * set and clear the third of the flag bytes at kernel block +0x1C and leave
 * interrupts on.  It is this camera's ordinary mutual exclusion, 430 of each
 * in the first three seconds of a boot.  All three take no arguments, and the
 * stock pair refuses with E_CTX from inside a handler, which is what the
 * `xPortInIsr` check is. */
uint32_t abi_dis_dsp(struct abi_args *a)
{
	(void)a;
#if configNUMBER_OF_CORES > 1
	if (xPortInIsr()) return (uint32_t)E_CTX;
#endif
	return (uint32_t)dis_dsp();
}

uint32_t abi_ena_dsp(struct abi_args *a)
{
	(void)a;
#if configNUMBER_OF_CORES > 1
	if (xPortInIsr()) return (uint32_t)E_CTX;
#endif
	return (uint32_t)ena_dsp();
}

uint32_t abi_sns_dsp(struct abi_args *a)
{
	(void)a;
	return (uint32_t)sns_dsp();
}

uint32_t abi_dly_tsk(struct abi_args *a)
{
	return (uint32_t)dly_tsk(a->d0);
}

/* Two ways for a task to end, eight bytes apart, and which is which was read
 * off what they do: 0x7D9A19CA frees what the kernel allocated for the task
 * (the stack, through the flag at TCB+0x44 bit 7) and is what the camera's
 * dynamically created tasks end with, while 0x7D9A19D2 only takes the task
 * off the queues and re-activates it if its activation count is still up —
 * so the first is exd_tsk and the second ext_tsk.  Here the difference is
 * whether the task's slot keeps its configuration, and so whether `act_tsk`
 * can start it again. */
uint32_t abi_exd_tsk(struct abi_args *a)
{
	(void)a;
	return (uint32_t)exd_tsk();            /* does not return */
}

uint32_t abi_ext_tsk(struct abi_args *a)
{
	(void)a;
	return (uint32_t)ext_tsk();            /* does not return */
}

/* ---- interrupt registration ----
 *
 * The firmware's own irq_register (0x7D9C5AB8) takes the IRQ in d0, the core
 * as a byte in d1 and a {level, handler} descriptor in a0, keeps the handler
 * in a per-core table, routes the line at `1 << min(level, 6)` and answers 0,
 * or 1 for an IRQ past 122 (printing "!!Wrong IRQ Number").  A null
 * descriptor is how it unregisters, and a null handler inside one means its
 * own dummy handler, which prints and returns.  Handlers are called with
 * `calls (a0)` and so take no arguments, which is what the trampoline is
 * for. */
static void (*fw_handler[NIRQ])(void);

static void abi_fw_dummy(void)
{
	kputs("!!Dummy IRQ from CPU");
	kputu(board_core_id());
	kputc('\n');
}

static void abi_irq_trampoline(unsigned irq, void *arg)
{
	void (*fn)(void) = irq < NIRQ ? fw_handler[irq] : NULL;
	(void)arg;
	if (fn) fn();
}

uint32_t abi_irq_register(struct abi_args *a)
{
	const struct abi_irq_desc *d = (const struct abi_irq_desc *)a->a0;
	unsigned irq = a->d0, core = a->d1 & 0xFF, level;

	if (irq >= NIRQ) {
		kputs("!!Wrong IRQ Number\n");
		return 1;
	}
	if (core >= NCORES)
		return 1;
	if (!d) {
		fw_handler[irq] = abi_fw_dummy;
		board_irq_unregister(irq, core);
		return 0;
	}
	level = d->level > 6 ? 6 : d->level;
	fw_handler[irq] = d->fn ? d->fn : abi_fw_dummy;
	board_irq_register(irq, core, level, abi_irq_trampoline, NULL);
	return 0;
}

/* ---- the entry points that live in on-chip SRAM ----
 *
 * Three of the kernel's hot paths are called from outside it and sit in
 * on-chip SRAM at 0x47001000 onwards, where the firmware's own boot copies
 * that page (from 0x7E9DA800 in block 00) before the kernel starts.  Nothing
 * can be linked there in the image, then, so abi_init() writes a five-byte
 * `jmp` to the thunk's body at each one.  Byte-wise, because two of the three
 * entry points are at odd addresses and the MN103S cannot do a misaligned
 * word access.
 *
 * Which three they are is measured, not assumed: of the SRAM routines the
 * firmware calls, only these have a caller outside the kernel's own code
 * (tools/ksurface.py).  The lock/unlock pair at 0x47001B7F / 0x47001BFE —
 * 90 and 135 call sites — is called only by the kernel itself, so it goes
 * away with it and needs no answer. */
/* The addresses come from the linker script, which is where every other use
 * of them is too; the asm names are spelled out because the target puts an
 * underscore in front of a C symbol and a linker-script one has none. */
extern char stock_twai_flg[] __asm__("stock_twai_flg");
extern char stock_iset_flg[] __asm__("stock_iset_flg");
extern char stock_sns_ctx[] __asm__("stock_sns_ctx");
extern void abi_body_twai_flg(void), abi_body_iset_flg(void),
            abi_body_sns_ctx(void);

/* `jmp d32` is 0xDC and a displacement from the instruction's own address. */
static void abi_sram_jmp(char *at, void (*to)(void))
{
	uint8_t *p = (uint8_t *)at;
	uint32_t d = (uint32_t)to - (uint32_t)at;

	p[0] = 0xDC;
	for (int i = 0; i < 4; i++)
		p[1 + i] = (uint8_t)(d >> (8 * i));
}

void abi_init(void)
{
	abi_sram_jmp(stock_twai_flg, abi_body_twai_flg);
	abi_sram_jmp(stock_iset_flg, abi_body_iset_flg);
	abi_sram_jmp(stock_sns_ctx, abi_body_sns_ctx);
}
