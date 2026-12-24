/* Reach every service call the way the camera's own code does: through the
 * entry point's literal address, in the stock register convention, with the
 * frame that address's call sites specify (abi/abi.S's STOCK callers).
 *
 * The objects it works on are the camera's own, created by config/camera.c —
 * CPU0's event flag 1, semaphore 1 and message buffer 1 — so the ids in the
 * calls are the ids the firmware would pass. */
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "itron.h"
#include "abi.h"

static int passed, failed;

static void check(const char *what, int ok)
{
	kputs(ok ? "  pass  " : "  FAIL  ");
	kputs(what);
	kputc('\n');
	if (ok) passed++;
	else failed++;
}

/* Every entry point, and where the camera's code calls it.  The thunks are
 * `_abi_entry_*` in abi/abi.S: the target puts the underscore on C names
 * itself, so here they have none. */
extern char abi_entry_acre_tsk[], abi_entry_clr_flg[], abi_entry_dly_tsk[],
            abi_entry_ext_tsk[], abi_entry_set_flg[], abi_entry_sig_sem[],
            abi_entry_trcv_mbf[], abi_entry_tsnd_mbf[],
            abi_entry_twai_sem[], abi_entry_irq_register[],
            abi_entry_act_tsk[], abi_entry_chg_pri[], abi_entry_isig_tim[],
            abi_entry_exd_tsk[], abi_entry_get_tid[], abi_entry_wai_flg[],
            abi_entry_wai_sem[], abi_entry_acre_dtq[], abi_entry_trcv_dtq[],
            abi_entry_ipsnd_dtq[],
            abi_entry_dis_dsp[], abi_entry_ena_dsp[], abi_entry_sns_dsp[],
            abi_entry_acre_flg[], abi_entry_acre_sem[], abi_entry_acre_mbf[],
            abi_entry_del_mbf[], abi_entry_del_sem[], abi_entry_del_tsk[],
            abi_entry_get_tim[], abi_entry_iwup_tsk[], abi_entry_isig_sem[],
            abi_entry_sus_tsk[], abi_entry_wup_tsk[];

static const struct { const char *name; const char *at; uint32_t want; } entry[] = {
	{ "acre_tsk",     abi_entry_acre_tsk,     0x7D9A06D3 },
	{ "act_tsk",      abi_entry_act_tsk,      0x7D9A07DD },
	{ "chg_pri",      abi_entry_chg_pri,      0x7D9A0A18 },
	{ "isig_tim",     abi_entry_isig_tim,     0x7D9A236F },
	{ "clr_flg",      abi_entry_clr_flg,      0x7D9A0C1D },
	{ "dly_tsk",      abi_entry_dly_tsk,      0x7D9A173B },
	{ "exd_tsk",      abi_entry_exd_tsk,      0x7D9A19CA },
	{ "ext_tsk",      abi_entry_ext_tsk,      0x7D9A19D2 },
	{ "get_tid",      abi_entry_get_tid,      0x7D9A1C14 },
	{ "wai_flg",      abi_entry_wai_flg,      0x7D9A8314 },
	{ "wai_sem",      abi_entry_wai_sem,      0x7D9A8454 },
	{ "acre_dtq",     abi_entry_acre_dtq,     0x7D9A0127 },
	{ "trcv_dtq",     abi_entry_trcv_dtq,     0x7D9A79D4 },
	{ "ipsnd_dtq",    abi_entry_ipsnd_dtq,    0x7D9A2122 },
	{ "dis_dsp",      abi_entry_dis_dsp,      0x7D9A16D7 },
	{ "ena_dsp",      abi_entry_ena_dsp,      0x7D9A17C7 },
	{ "sns_dsp",      abi_entry_sns_dsp,      0x7D9A6CAE },
	{ "acre_flg",     abi_entry_acre_flg,     0x7D9A01E1 },
	{ "acre_sem",     abi_entry_acre_sem,     0x7D9A0635 },
	{ "acre_mbf",     abi_entry_acre_mbf,     0x7D9A0259 },
	{ "del_mbf",      abi_entry_del_mbf,      0x7D9A12F3 },
	{ "del_sem",      abi_entry_del_sem,      0x7D9A1447 },
	{ "del_tsk",      abi_entry_del_tsk,      0x7D9A16CE },
	{ "get_tim",      abi_entry_get_tim,      0x7D9A1C58 },
	{ "iwup_tsk",     abi_entry_iwup_tsk,     0x7D9A24D4 },
	{ "isig_sem",     abi_entry_isig_sem,     0x7D9A228E },
	{ "sus_tsk",      abi_entry_sus_tsk,      0x7D9A77BB },
	{ "wup_tsk",      abi_entry_wup_tsk,      0x7D9A8540 },
	{ "set_flg",      abi_entry_set_flg,      0x7D9A682B },
	{ "sig_sem",      abi_entry_sig_sem,      0x7D9A6935 },
	{ "trcv_mbf",     abi_entry_trcv_mbf,     0x7D9A7BA0 },
	{ "tsnd_mbf",     abi_entry_tsnd_mbf,     0x7D9A7F81 },
	{ "twai_sem",     abi_entry_twai_sem,     0x7D9A8156 },
	{ "irq_register", abi_entry_irq_register, 0x7D9C5AB8 },
};
#define NENTRY (sizeof entry / sizeof *entry)

/* The three in on-chip SRAM have no stub in the image: abi_init() writes a
 * `jmp` to the body at each one, so what is checked is that jump. */
extern void abi_body_twai_flg(void), abi_body_iset_flg(void),
            abi_body_sns_ctx(void);

static const struct { const char *name; uint32_t at; void (*body)(void); } sram[] = {
	{ "twai_flg", 0x47001E45, abi_body_twai_flg },
	{ "iset_flg", 0x47001A05, abi_body_iset_flg },
	{ "sns_ctx",  0x47001B0A, abi_body_sns_ctx },
};
#define NSRAM (sizeof sram / sizeof *sram)

static void check_sram(void)
{
	for (unsigned i = 0; i < NSRAM; i++) {
		const uint8_t *p = (const uint8_t *)sram[i].at;
		uint32_t d = 0;
		for (int b = 3; b >= 0; b--) d = d << 8 | p[1 + b];
		check(sram[i].name,
		      p[0] == 0xDC && sram[i].at + d == (uint32_t)sram[i].body);
	}
}

static void check_addresses(void)
{
	unsigned n = 0;

	for (unsigned i = 0; i < NENTRY; i++) {
		if ((uint32_t)entry[i].at == entry[i].want) {
			n++;
			continue;
		}
		kputs("  FAIL  ");
		kputs(entry[i].name);
		kputs(" thunk at ");
		kputx((uint32_t)entry[i].at);
		kputs(", wanted ");
		kputx(entry[i].want);
		kputc('\n');
		failed++;
	}
	if (n == NENTRY) {
		kputs("  pass  every thunk at the address the camera calls it at\n");
		passed++;
	}
}

/* ---- the task acre_tsk's thunk creates, which ends itself the way the
 * camera's dynamically created tasks do: exd_tsk, which gives the id back ---- */

static volatile uint32_t ulBorn;

static void vStockTask(void *exinf)
{
	struct abi_args a = { 0, 0, 0, 0, 0 };

	ulBorn = (uint32_t)(unsigned long)exinf;
	abi_stock_exd_tsk(&a);
	for (;;) { }                      /* exd_tsk does not come back */
}

/* And one that ends with ext_tsk, which leaves it dormant: act_tsk has to be
 * able to start it again, as it can on the camera's kernel. */
static volatile uint32_t ulRuns;

static void vStockDormant(void *exinf)
{
	struct abi_args a = { 0, 0, 0, 0, 0 };

	(void)exinf;
	ulRuns++;
	abi_stock_ext_tsk(&a);
	for (;;) { }
}

/* ---- a task that sleeps on its wake-up count, for wup_tsk ---- */

static volatile uint32_t ulWoke;

static void vSleeper(void *exinf)
{
	(void)exinf;
	for (;;) {
		if (slp_tsk() == E_OK) ulWoke++;
	}
}

/* ---- the handler the stock irq_register installs: no arguments ---- */

static volatile uint32_t ulStockIrq;

static void vStockIsr(void)
{
	REG(TIMER_IST) = 1u << (AUX_CH - 1);
	ulStockIrq++;
}

void abi_selftest(void)
{
	struct abi_args a;
	FLGPTN ptn = 0;
	char buf[32];
	const ID flg = ITRON_ID(0, 1), sem = ITRON_ID(0, 1), mbf = ITRON_ID(0, 1);

	kputs("\nabi: the stock kernel's entry points\n");
	check_addresses();
	check_sram();

	/* set_flg, then twai_flg out of on-chip SRAM: bit 31, which is why the
	 * event flags are not FreeRTOS event groups. */
	a = (struct abi_args){ (uint32_t)flg, 0x80000000u, 0, 0, 0 };
	check("set_flg", (ER)abi_stock_set_flg(&a) == E_OK);
	a = (struct abi_args){ (uint32_t)flg, 0x80000000u, (uint32_t)&ptn,
	                       TWF_ORW, TMO_POL };
	check("twai_flg took bit 31", (ER)abi_stock_twai_flg(&a) == E_OK &&
	                              ptn == 0x80000000u);

	/* The camera's flags carry TA_CLR, so the pattern is gone again. */
	a = (struct abi_args){ (uint32_t)flg, 0x80000000u, (uint32_t)&ptn,
	                       TWF_ORW, TMO_POL };
	check("twai_flg times out once cleared", (ER)abi_stock_twai_flg(&a) == E_TMOUT);

	/* clr_flg clears the complement of its argument. */
	a = (struct abi_args){ (uint32_t)flg, 0xF0u, 0, 0, 0 };
	abi_stock_set_flg(&a);
	a = (struct abi_args){ (uint32_t)flg, 0x30u, 0, 0, 0 };
	check("clr_flg", (ER)abi_stock_clr_flg(&a) == E_OK);
	a = (struct abi_args){ (uint32_t)flg, 0xF0u, (uint32_t)&ptn, TWF_ORW,
	                       TMO_POL };
	check("clr_flg left 0x30", (ER)abi_stock_twai_flg(&a) == E_OK && ptn == 0x30u);

	/* iset_flg, the handler-side set the camera's `iOlyEvSt` wrapper uses,
	 * also out of SRAM; and sns_ctx, which is what that wrapper asks to
	 * decide between the two. */
	a = (struct abi_args){ (uint32_t)flg, 0x40u, 0, 0, 0 };
	check("iset_flg", (ER)abi_stock_iset_flg(&a) == E_OK);
	a = (struct abi_args){ (uint32_t)flg, 0x40u, (uint32_t)&ptn, TWF_ORW,
	                       TMO_POL };
	check("iset_flg's bit arrived", (ER)abi_stock_twai_flg(&a) == E_OK);
	a = (struct abi_args){ 0, 0, 0, 0, 0 };
	check("sns_ctx says a task is not a handler", abi_stock_sns_ctx(&a) == 0);

	/* sig_sem and twai_sem.  CPU0's semaphore 1 is AUD_MIX, which the
	 * camera creates with 2 of its 2 counts available, so drain it
	 * first. */
	a = (struct abi_args){ (uint32_t)sem, TMO_POL, 0, 0, 0 };
	while ((ER)abi_stock_twai_sem(&a) == E_OK)
		a = (struct abi_args){ (uint32_t)sem, TMO_POL, 0, 0, 0 };
	a = (struct abi_args){ (uint32_t)sem, 0, 0, 0, 0 };
	check("sig_sem", (ER)abi_stock_sig_sem(&a) == E_OK);
	a = (struct abi_args){ (uint32_t)sem, TMO_POL, 0, 0, 0 };
	check("twai_sem", (ER)abi_stock_twai_sem(&a) == E_OK);
	a = (struct abi_args){ (uint32_t)sem, TMO_POL, 0, 0, 0 };
	check("twai_sem times out when empty", (ER)abi_stock_twai_sem(&a) == E_TMOUT);

	/* tsnd_mbf takes the size in d1 and the timeout in a1; trcv_mbf takes
	 * no size at all, so the shim uses the buffer's own maxmsz. */
	a = (struct abi_args){ (uint32_t)mbf, 16, (uint32_t)"0123456789abcdef",
	                       TMO_POL, 0 };
	check("tsnd_mbf", (ER)abi_stock_tsnd_mbf(&a) == E_OK);
	buf[0] = 0;
	a = (struct abi_args){ (uint32_t)mbf, TMO_POL, (uint32_t)buf, 0, 0 };
	check("trcv_mbf returned the length", (ER)abi_stock_trcv_mbf(&a) == 16);
	check("trcv_mbf returned the message", buf[0] == '0' && buf[15] == 'f');

	/* acre_tsk, and the task it creates ending itself through ext_tsk. */
	{
		static T_CTSK ctsk;
		uint32_t id;

		ctsk.tskatr = TA_ACT;
		ctsk.exinf = (void *)0x5A5A;
		ctsk.task = vStockTask;
		ctsk.itskpri = 6;
		ctsk.stksz = 0x400;
		ctsk.stk = NULL;
		a = (struct abi_args){ 0, 0, (uint32_t)&ctsk, 0, 0 };
		id = abi_stock_acre_tsk(&a);
		check("acre_tsk returned an id", (int32_t)id > 0);
		vTaskDelay(pdMS_TO_TICKS(20));
		check("the task ran with its exinf", ulBorn == 0x5A5A);
		check("exd_tsk ended it and gave the id back",
		      chg_pri((ID)id, 6) == E_NOEXS);
	}

	/* ext_tsk leaves the task dormant rather than gone, so the same id
	 * starts it again — which is what a µITRON task that exits does. */
	{
		static T_CTSK ctsk;
		uint32_t id;

		ctsk.tskatr = TA_ACT;
		ctsk.exinf = NULL;
		ctsk.task = vStockDormant;
		ctsk.itskpri = 6;
		ctsk.stksz = 0x400;
		ctsk.stk = NULL;
		a = (struct abi_args){ 0, 0, (uint32_t)&ctsk, 0, 0 };
		id = abi_stock_acre_tsk(&a);
		vTaskDelay(pdMS_TO_TICKS(20));
		check("a task that ext_tsk'd ran once", ulRuns == 1);
		a = (struct abi_args){ id, 0, 0, 0, 0 };
		check("act_tsk starts it again",
		      (ER)abi_stock_act_tsk(&a) == E_OK);
		vTaskDelay(pdMS_TO_TICKS(20));
		check("and it ran a second time", ulRuns == 2);
	}

	/* dly_tsk, timed by the kernel's own tick. */
	{
		TickType_t t0 = xTaskGetTickCount();
		a = (struct abi_args){ 50, 0, 0, 0, 0 };
		check("dly_tsk", (ER)abi_stock_dly_tsk(&a) == E_OK);
		check("dly_tsk waited 50 ms",
		      xTaskGetTickCount() - t0 >= pdMS_TO_TICKS(50));
	}

	/* chg_pri on CPU0's task 57 (S_SHELL, created at priority 12), then
	 * back with TPRI_INI; and act_tsk on a task the camera creates
	 * dormant, both through the stock addresses. */
	{
		a = (struct abi_args){ (uint32_t)ITRON_ID(0, 57), 4, 0, 0, 0 };
		check("chg_pri", (ER)abi_stock_chg_pri(&a) == E_OK);
		a = (struct abi_args){ (uint32_t)ITRON_ID(0, 57), 0, 0, 0, 0 };
		check("chg_pri TPRI_INI", (ER)abi_stock_chg_pri(&a) == E_OK);
		a = (struct abi_args){ (uint32_t)ITRON_ID(1, 60), 4, 0, 0, 0 };
		check("chg_pri refuses an id the camera does not configure",
		      (ER)abi_stock_chg_pri(&a) == E_NOEXS);
		a = (struct abi_args){ (uint32_t)ITRON_ID(0, 2), 0, 0, 0, 0 };
		check("act_tsk on a dormant task of the camera's",
		      (ER)abi_stock_act_tsk(&a) == E_OK);
		a = (struct abi_args){ 0, 0, 0, 0, 0 };
		check("isig_tim", (ER)abi_stock_isig_tim(&a) == E_OK);
	}

	/* The create and delete pairs the camera's wrappers use, each through
	 * its stock address, on objects of this test's own. */
	{
		static T_CSEM csem;
		static T_CMBF cmbf;
		static T_CFLG cflg;
		uint32_t id;

		csem.sematr = 0; csem.isemcnt = 1; csem.maxsem = 2;
		a = (struct abi_args){ 0, 0, (uint32_t)&csem, 0, 0 };
		id = abi_stock_acre_sem(&a);
		check("acre_sem", (int32_t)id > 0);
		a = (struct abi_args){ id, 0, 0, 0, 0 };
		check("del_sem", (ER)abi_stock_del_sem(&a) == E_OK);

		cmbf.mbfatr = 0; cmbf.maxmsz = 16; cmbf.mbfsz = 160;
		a = (struct abi_args){ 0, 0, (uint32_t)&cmbf, 0, 0 };
		id = abi_stock_acre_mbf(&a);
		check("acre_mbf", (int32_t)id > 0);
		a = (struct abi_args){ id, 0, 0, 0, 0 };
		check("del_mbf", (ER)abi_stock_del_mbf(&a) == E_OK);

		cflg.flgatr = TA_CLR; cflg.iflgptn = 0;
		a = (struct abi_args){ 0, 0, (uint32_t)&cflg, 0, 0 };
		check("acre_flg", (int32_t)abi_stock_acre_flg(&a) > 0);
	}

	/* The data queue the cross-core call machinery is built out of: a
	 * queue of its own, a word sent into it from the handler side the way
	 * the camera's mailbox interrupt sends one, and the same word received
	 * back.  A second send with nobody waiting fills the one-item queue,
	 * and a third is refused the way the stock call refuses it. */
	{
		static T_CDTQ cdtq;
		uint32_t id, got = 0;

		cdtq.dtqatr = 0; cdtq.dtqcnt = 1; cdtq.dtq = NULL;
		a = (struct abi_args){ 0, 0, (uint32_t)&cdtq, 0, 0 };
		id = abi_stock_acre_dtq(&a);
		check("acre_dtq", (int32_t)id > 0);

		a = (struct abi_args){ id, 0x2003, 0, 0, 0 };
		check("ipsnd_dtq", (ER)abi_stock_ipsnd_dtq(&a) == E_OK);
		a = (struct abi_args){ id, 0, (uint32_t)&got, 0, 0 };
		check("trcv_dtq got the word ipsnd_dtq sent",
		      (ER)abi_stock_trcv_dtq(&a) == E_OK && got == 0x2003);

		a = (struct abi_args){ id, 1, 0, 0, 0 };
		abi_stock_ipsnd_dtq(&a);
		a = (struct abi_args){ id, 2, 0, 0, 0 };
		check("ipsnd_dtq answers E_TMOUT when the queue is full",
		      (ER)abi_stock_ipsnd_dtq(&a) == E_TMOUT);
		a = (struct abi_args){ id, 0, (uint32_t)&got, 0, 0 };
		abi_stock_trcv_dtq(&a);
	}

	/* The task calls: suspend, wake and delete, on a task of this test's
	 * own that sleeps on its wake-up count. */
	{
		static T_CTSK ctsk;
		uint32_t id;

		ctsk.tskatr = TA_ACT;
		ctsk.exinf = NULL;
		ctsk.task = vSleeper;
		ctsk.itskpri = 6;
		ctsk.stksz = 0x400;
		ctsk.stk = NULL;
		a = (struct abi_args){ 0, 0, (uint32_t)&ctsk, 0, 0 };
		id = abi_stock_acre_tsk(&a);
		vTaskDelay(pdMS_TO_TICKS(20));
		check("a task slept on its wake-up count", ulWoke == 0);
		a = (struct abi_args){ id, 0, 0, 0, 0 };
		check("wup_tsk", (ER)abi_stock_wup_tsk(&a) == E_OK);
		vTaskDelay(pdMS_TO_TICKS(20));
		check("and it woke", ulWoke == 1);
		a = (struct abi_args){ id, 0, 0, 0, 0 };
		check("sus_tsk", (ER)abi_stock_sus_tsk(&a) == E_OK);
		a = (struct abi_args){ id, 0, 0, 0, 0 };
		check("del_tsk", (ER)abi_stock_del_tsk(&a) == E_OK);
	}

	/* dispatch disable and enable, and the flag between them. */
	{
		a = (struct abi_args){ 0, 0, 0, 0, 0 };
		check("sns_dsp is clear to begin with", abi_stock_sns_dsp(&a) == 0);
		check("dis_dsp", (ER)abi_stock_dis_dsp(&a) == E_OK);
		check("sns_dsp says dispatch is off", abi_stock_sns_dsp(&a) == 1);
		check("ena_dsp", (ER)abi_stock_ena_dsp(&a) == E_OK);
		check("sns_dsp is clear again", abi_stock_sns_dsp(&a) == 0);
	}

	/* get_tim, against the kernel's own tick. */
	{
		static SYSTIM t;

		a = (struct abi_args){ 0, 0, (uint32_t)&t, 0, 0 };
		check("get_tim", (ER)abi_stock_get_tim(&a) == E_OK &&
		                 t.utime == 0 &&
		                 t.ltime == (uint32_t)xTaskGetTickCount());
	}

	/* irq_register, with the firmware's own {level, handler} descriptor
	 * and a handler that takes no arguments. */
	{
		static struct abi_irq_desc desc;

		desc.level = 2;
		desc.fn = vStockIsr;
		board_timer_start(AUX_CH, 1000);
		a = (struct abi_args){ TIMER_IRQ(AUX_CH), 0, (uint32_t)&desc, 0, 0 };
		check("irq_register", abi_stock_irq_register(&a) == 0);
		vTaskDelay(pdMS_TO_TICKS(100));
		a = (struct abi_args){ TIMER_IRQ(AUX_CH), 0, 0, 0, 0 };
		check("irq_register unregistered on a null descriptor",
		      abi_stock_irq_register(&a) == 0);
		board_timer_stop(AUX_CH);
		kputs("  ....  the handler ran ");
		kputu(ulStockIrq);
		kputs(" times in 100 ms\n");
		check("the handler ran at about 1 kHz",
		      ulStockIrq > 90 && ulStockIrq < 110);

		/* And the IRQ number the firmware refuses. */
		a = (struct abi_args){ NIRQ, 0, (uint32_t)&desc, 0, 0 };
		check("irq_register refuses IRQ 122", abi_stock_irq_register(&a) == 1);
	}

	kputs("abi: ");
	kputu((uint32_t)passed);
	kputs(" passed, ");
	kputu((uint32_t)failed);
	kputs(" failed\n");
}
