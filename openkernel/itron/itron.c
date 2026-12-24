/* The µITRON service calls on FreeRTOS.  See itron.h for why they are here. */
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "message_buffer.h"
#include "board.h"
#include "itron.h"

/* Enough for the camera's own configuration, which is the most any core
 * asks for: 144 tasks, 111 semaphores, 200 event flags and 226 message
 * buffers on CPU0, plus what it creates at run time. */
#define NTSK 168
#define NFLG 240
#define NSEM 128
#define NMBF 264
/* The camera configures only a handful of data queues and mailboxes at boot
 * (`od dtq|mbx all`), but its drivers create pools and mutexes at run time. */
#define NDTQ 32
#define NMBX 32
#define NMTX 32
#define NMPF 48
#define NMPL 16

/* A waiter is a frame on the waiting task's own stack: the task blocks right
 * after linking it in, so it stays alive until the task is released. */
struct waiter {
	struct waiter *next;
	TaskHandle_t task;
	FLGPTN waiptn;
	uint32_t mode;
	FLGPTN got;
	int done;
};

typedef struct {
	int used;
	ATR atr;
	FLGPTN ptn;
	struct waiter *wait;
} flg_t;

/* A mailbox is a list through the messages themselves plus a count to wait
 * on; a fixed pool is a free list through its own blocks; a variable pool is
 * a byte budget against the kernel heap. */
typedef struct {
	uint8_t used;
	ATR atr;
	T_MSG *head;
	SemaphoreHandle_t sem;
} mbx_t;

typedef struct {
	uint8_t used;
	char *mem;
	void *free;
	uint32_t blksz, blkcnt;
	SemaphoreHandle_t sem;
} mpf_t;

typedef struct {
	uint8_t used;
	uint32_t left, size;
} mpl_t;

/* One table per core per class, indexed by the local part of the id. */
static TaskHandle_t tsk[NCORES][NTSK + 1];
/* What each task was created with.  Two calls need it: `chg_pri` restores the
 * initial priority when it is passed TPRI_INI (the stock kernel reads that out
 * of the TCB at +0x50), and `ext_tsk` has to leave the task **dormant** rather
 * than gone — a µITRON task that exits can be activated again, and the
 * camera's own code does that, so the next `act_tsk` builds it afresh from
 * this.  FreeRTOS has no dormant state of its own: a deleted task is gone. */
static struct tsk_cfg {
	TASK_FN fn;
	void *exinf;
	uint32_t stksz;
	uint8_t pri, used;
} cfg[NCORES][NTSK + 1];
static flg_t flg[NCORES][NFLG + 1];
static SemaphoreHandle_t sem[NCORES][NSEM + 1];
static MessageBufferHandle_t mbf[NCORES][NMBF + 1];
static uint32_t mbf_max[NCORES][NMBF + 1];   /* µITRON's maxmsz, which a
                                              * FreeRTOS message buffer does
                                              * not cap by itself */
static QueueHandle_t dtq[NCORES][NDTQ + 1];
static mbx_t mbx[NCORES][NMBX + 1];
static SemaphoreHandle_t mtx[NCORES][NMTX + 1];
static mpf_t mpf[NCORES][NMPF + 1];
static mpl_t mpl[NCORES][NMPL + 1];

static TickType_t to_ticks(TMO t)
{
	if (t == TMO_FEVR) return portMAX_DELAY;
	if (t <= 0) return 0;
	return pdMS_TO_TICKS((uint32_t)t);
}

/* An id names a core and a local object; an id with no core field means the
 * core the caller is on, which is what the camera's own code passes when it
 * means "mine". */
static int local(ID id) { return ITRON_LOCAL(id); }

static int core_of(ID id)
{
	int c = ITRON_CORE(id);
	return c < NCORES ? c : 0;
}

void itron_init(void)
{
	for (int c = 0; c < NCORES; c++) {
		for (int i = 0; i <= NTSK; i++) tsk[c][i] = NULL;
		for (int i = 0; i <= NFLG; i++) flg[c][i].used = 0;
		for (int i = 0; i <= NSEM; i++) sem[c][i] = NULL;
		for (int i = 0; i <= NMBF; i++) mbf[c][i] = NULL;
		for (int i = 0; i <= NDTQ; i++) dtq[c][i] = NULL;
		for (int i = 0; i <= NMBX; i++) mbx[c][i].used = 0;
		for (int i = 0; i <= NMTX; i++) mtx[c][i] = NULL;
		for (int i = 0; i <= NMPF; i++) mpf[c][i].used = 0;
		for (int i = 0; i <= NMPL; i++) mpl[c][i].used = 0;
	}
}

/* A voluntary wait goes through even when the camera has dispatch disabled on
 * this core.
 *
 * Measured, not assumed: with the dispatch flag honoured for every switch,
 * the camera's own code waits on an event flag inside a disabled region
 * ([dsp] twai_flg waits with dispatch off on cpu0), the switch away was
 * suppressed, and the task went on running while this kernel's ready lists
 * said it was waiting — after which nothing dispatched at all.  µITRON would
 * answer E_CTX there; the camera's kernel evidently does not, and the flag it
 * sets is per task (0x7D9A16D7 ORs bit 2 into the running TCB's byte at +0x10
 * beside it), so "no dispatch" means "do not preempt me", not "do not let me
 * wait".  So the flag is dropped around the wait and put back when the task
 * runs again — on the same core, since every task here is pinned to one. */
static uint8_t dsp_wait_begin(void)
{
	unsigned c = board_core_id();
	uint8_t was = ucDspOff[c];

	ucDspOff[c] = 0;
	return was;
}

static void dsp_wait_end(uint8_t was)
{
	ucDspOff[board_core_id()] = was;
}

#define DSP_WAIT(expr) __extension__({                   \
	uint8_t _dsp = dsp_wait_begin();                 \
	__typeof__(expr) _r = (expr);                    \
	dsp_wait_end(_dsp);                              \
	_r; })

/* ---- tasks ---- */

/* The name the next cre_tsk should give its task.  µITRON has no task names —
 * the camera keeps them in registries of its own — but FreeRTOS puts one in
 * every TCB, and having the camera's own name there is what makes a stalled
 * boot legible (config/camera.c sets it, splice.c prints it). */
const char *itron_next_name;

/* Which table slot a handle is in, for the calls that take TSK_SELF. */
static int tsk_slot(TaskHandle_t h, int *core)
{
	for (int c = 0; c < NCORES; c++)
		for (int i = 1; i <= NTSK; i++)
			if (tsk[c][i] == h) { *core = c; return i; }
	return 0;
}

ER cre_tsk(ID tskid, const T_CTSK *pk)
{
	int c = core_of(tskid), i = local(tskid);

	if (!pk || !pk->task) return E_PAR;
	if (pk->itskpri < 1 || pk->itskpri > ITRON_MAX_PRI) return E_PAR;
	if (i < 1 || i > NTSK) return E_ID;
	if (tsk[c][i]) return E_OBJ;

	/* µITRON counts stacks in bytes and 1 as the highest priority;
	 * FreeRTOS counts words and the other way round. */
	TaskHandle_t h = NULL;
	UBaseType_t pri = (UBaseType_t)(ITRON_MAX_PRI - pk->itskpri);
	uint32_t words = (pk->stksz ? pk->stksz : 0x400) / sizeof(StackType_t);
	if (words < configMINIMAL_STACK_SIZE) words = configMINIMAL_STACK_SIZE;
	/* A task is ready the moment it is created, and a TA_ACT one at a
	 * higher priority than its creator runs there and then — so its id has
	 * to be in the table, and its affinity set, before that can happen.
	 * It bit: a task that called ext_tsk straight away left its own
	 * dangling handle behind, because the store came after it had run. */
	vTaskSuspendAll();
	const char *name = itron_next_name ? itron_next_name : "itron";

	itron_next_name = NULL;
	if (xTaskCreate(pk->task, name, words, pk->exinf, pri, &h) != pdPASS) {
		xTaskResumeAll();
		return E_NOMEM;
	}
#if configNUMBER_OF_CORES > 1
	/* The core in the id is where the task belongs. */
	vTaskCoreAffinitySet(h, 1u << c);
#endif
	tsk[c][i] = h;
	cfg[c][i] = (struct tsk_cfg){ pk->task, pk->exinf, pk->stksz,
	                              (uint8_t)pk->itskpri, 1 };
	if (!(pk->tskatr & TA_ACT)) vTaskSuspend(h);   /* created dormant */
	xTaskResumeAll();
	return E_OK;
}

ID acre_tsk(const T_CTSK *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NTSK; i++) {
		if (tsk[c][i]) continue;
		ER e = cre_tsk(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

/* The id of the running task, core field and all — which is what the stock
 * one answers, out of the TCB at +0x10. */
ER get_tid(ID *p_tskid)
{
	int c = 0, i;

	if (!p_tskid) return E_PAR;
	i = tsk_slot(xTaskGetCurrentTaskHandle(), &c);
	*p_tskid = i ? ITRON_ID(c, i) : 0;
	return E_OK;
}

ER act_tsk(ID tskid)
{
	int c = core_of(tskid), i = local(tskid);

	if (tskid == TSK_SELF)
		i = tsk_slot(xTaskGetCurrentTaskHandle(), &c);
	if (i < 1 || i > NTSK) return E_NOEXS;
	if (!tsk[c][i]) {
		/* dormant because it ran and ended: build it again */
		if (!cfg[c][i].used) return E_NOEXS;
		T_CTSK pk = { TA_ACT, cfg[c][i].exinf, cfg[c][i].fn,
		              cfg[c][i].pri, 0, cfg[c][i].stksz, NULL };
		return cre_tsk(ITRON_ID(c, i), &pk);
	}
	vTaskResume(tsk[c][i]);
	return E_OK;
}

/* ext_tsk leaves the task dormant — its slot keeps the configuration above,
 * so act_tsk can start it again — and exd_tsk takes it away for good, which
 * is what the camera's dynamically created tasks end with. */
static ER tsk_end(int del)
{
	int c = 0, i = tsk_slot(xTaskGetCurrentTaskHandle(), &c);

	if (i) {
		tsk[c][i] = NULL;
		if (del) cfg[c][i].used = 0;
	}
	vTaskDelete(NULL);
	return E_OK;                                   /* not reached */
}

ER ext_tsk(void)
{
	return tsk_end(0);
}

ER exd_tsk(void)
{
	return tsk_end(1);
}

/* del_tsk takes the task away whatever state it is in, and gives its slot
 * back; the camera's own code deletes what it created dynamically. */
ER del_tsk(ID tskid)
{
	int c = core_of(tskid), i = local(tskid);

	if (i < 1 || i > NTSK || !cfg[c][i].used) return E_NOEXS;
	if (tsk[c][i]) vTaskDelete(tsk[c][i]);
	tsk[c][i] = NULL;
	cfg[c][i].used = 0;
	return E_OK;
}

ER sus_tsk(ID tskid)
{
	int c = core_of(tskid), i = local(tskid);

	if (i < 1 || i > NTSK || !tsk[c][i]) return E_NOEXS;
	vTaskSuspend(tsk[c][i]);
	return E_OK;
}

ER rsm_tsk(ID tskid)
{
	int c = core_of(tskid), i = local(tskid);

	if (i < 1 || i > NTSK || !tsk[c][i]) return E_NOEXS;
	vTaskResume(tsk[c][i]);
	return E_OK;
}

/* µITRON's wake-up counter is a counting task notification: `wup_tsk` gives
 * one and `slp_tsk` takes one, so a wake-up that arrives before the sleep is
 * not lost — which is what the count is for. */
ER wup_tsk(ID tskid)
{
	int c = core_of(tskid), i = local(tskid);

	if (tskid == TSK_SELF)
		i = tsk_slot(xTaskGetCurrentTaskHandle(), &c);
	if (i < 1 || i > NTSK || !tsk[c][i]) return E_NOEXS;
	xTaskNotifyGive(tsk[c][i]);
	return E_OK;
}

ER iwup_tsk(ID tskid)
{
	int c = core_of(tskid), i = local(tskid);
	BaseType_t woken = pdFALSE;

	if (i < 1 || i > NTSK || !tsk[c][i]) return E_NOEXS;
	vTaskNotifyGiveFromISR(tsk[c][i], &woken);
	portYIELD_FROM_ISR(woken);
	return E_OK;
}

ER tslp_tsk(TMO tmout)
{
	TickType_t t = tmout < 0 ? portMAX_DELAY : pdMS_TO_TICKS((uint32_t)tmout);

	return DSP_WAIT(ulTaskNotifyTake(pdFALSE, t)) ? E_OK : E_TMOUT;
}

ER slp_tsk(void)
{
	return tslp_tsk(TMO_FEVR);
}

/* ---- the system time ----
 *
 * The stock get_tim copies the two words the kernel block points at (+0x24)
 * into the caller's packet.  Here it is the tick count, which is milliseconds
 * because the tick is 1 kHz. */
ER get_tim(SYSTIM *p_systim)
{
	if (!p_systim) return E_PAR;
	p_systim->ltime = (uint32_t)xTaskGetTickCount();
	p_systim->utime = 0;
	return E_OK;
}

/* ---- disabling dispatch ----
 *
 * The camera's wrappers call these `OlyTaDD` and `OlyTaED` — task dispatch
 * disable and enable — and the stock pair sets and clears the third of the
 * flag bytes at kernel block +0x1C while leaving interrupts alone (it saves
 * PSW, clears IE for the few instructions it needs, and restores it).  So
 * they are dis_dsp / ena_dsp rather than loc_cpu / unl_cpu, and what they
 * mean here is the scheduler suspended: interrupts keep arriving and the tick
 * keeps counting, nothing is dispatched on this core.  430 of each in the
 * first three seconds of a boot, which is this camera's ordinary mutual
 * exclusion.
 *
 * µITRON's is not a nested lock — a second dis_dsp changes nothing and one
 * ena_dsp enables — so the flag is simply set and cleared.  The flag is the
 * port's own (port/port.c): the one place this kernel takes a switch honours
 * it, which makes the disable per core and cross-core free.  FreeRTOS's
 * vTaskSuspendAll would have been the obvious mapping and is the wrong one —
 * it holds the task lock until it is resumed, so a core inside dis_dsp stops
 * the other two from entering the kernel at all, and on the camera, where
 * this is the ordinary mutual exclusion, that wedged the boot: BOOT_CPU1 and
 * BOOT_CPU2 sat ready and never ran. */
ER dis_dsp(void)
{
	ucDspOff[board_core_id()] = 1;
	return E_OK;
}

ER ena_dsp(void)
{
	unsigned c = board_core_id();

	ucDspOff[c] = 0;
	/* A switch asked for while it was off is taken now. */
	portYIELD();
	return E_OK;
}

BOOL sns_dsp(void)
{
	return ucDspOff[board_core_id()] != 0;
}

ER dly_tsk(uint32_t ms)
{
	uint8_t dsp = dsp_wait_begin();

	vTaskDelay(pdMS_TO_TICKS(ms));
	dsp_wait_end(dsp);
	return E_OK;
}

/* TSK_SELF (0) is the running task, and TPRI_INI (0) the priority it was
 * created with — both of which the camera's own code passes. */
ER chg_pri(ID tskid, int tskpri)
{
	int c = core_of(tskid), i = local(tskid);

	if (tskid == TSK_SELF)
		i = tsk_slot(xTaskGetCurrentTaskHandle(), &c);
	if (i < 1 || i > NTSK || !tsk[c][i]) return E_NOEXS;
	if (tskpri == TPRI_INI) tskpri = cfg[c][i].pri;
	if (tskpri < 1 || tskpri > ITRON_MAX_PRI) return E_PAR;
	vTaskPrioritySet(tsk[c][i], (UBaseType_t)(ITRON_MAX_PRI - tskpri));
	return E_OK;
}

/* ---- event flags ---- */

ER cre_flg(ID flgid, const T_CFLG *pk)
{
	int c = core_of(flgid), i = local(flgid);
	if (!pk) return E_PAR;
	if (i < 1 || i > NFLG) return E_ID;
	if (flg[c][i].used) return E_OBJ;
	flg[c][i].used = 1;
	flg[c][i].atr = pk->flgatr;
	flg[c][i].ptn = pk->iflgptn;
	flg[c][i].wait = NULL;
	return E_OK;
}

ID acre_flg(const T_CFLG *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NFLG; i++) {
		if (flg[c][i].used) continue;
		ER e = cre_flg(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

static int met(FLGPTN ptn, FLGPTN waiptn, uint32_t mode)
{
	return (mode & TWF_ORW) ? (ptn & waiptn) != 0 : (ptn & waiptn) == waiptn;
}

/* Release every waiter the new pattern satisfies.  With TA_CLR the pattern is
 * cleared and only the first waiter is released, which is what TA_WSGL|TA_CLR
 * (the attribute every one of the camera's own flags carries) means. */
static void flg_release(flg_t *f, int from_isr, BaseType_t *woken)
{
	struct waiter **pp = &f->wait;
	while (*pp) {
		struct waiter *w = *pp;
		if (!met(f->ptn, w->waiptn, w->mode)) { pp = &w->next; continue; }
		w->got = f->ptn;
		w->done = 1;
		*pp = w->next;
		if (from_isr) vTaskNotifyGiveFromISR(w->task, woken);
		else xTaskNotifyGive(w->task);
		if (f->atr & TA_CLR) { f->ptn = 0; break; }
	}
}

ER set_flg(ID flgid, FLGPTN setptn)
{
	int c = core_of(flgid), i = local(flgid);
	if (i < 1 || i > NFLG || !flg[c][i].used) return E_NOEXS;
	taskENTER_CRITICAL();
	flg[c][i].ptn |= setptn;
	flg_release(&flg[c][i], 0, NULL);
	taskEXIT_CRITICAL();
	return E_OK;
}

ER iset_flg(ID flgid, FLGPTN setptn)
{
	int c = core_of(flgid), i = local(flgid);
	BaseType_t woken = pdFALSE;
	if (i < 1 || i > NFLG || !flg[c][i].used) return E_NOEXS;
	UBaseType_t s = taskENTER_CRITICAL_FROM_ISR();
	flg[c][i].ptn |= setptn;
	flg_release(&flg[c][i], 1, &woken);
	taskEXIT_CRITICAL_FROM_ISR(s);
	portYIELD_FROM_ISR(woken);
	return E_OK;
}

ER clr_flg(ID flgid, FLGPTN clrptn)
{
	int c = core_of(flgid), i = local(flgid);
	if (i < 1 || i > NFLG || !flg[c][i].used) return E_NOEXS;
	taskENTER_CRITICAL();
	flg[c][i].ptn &= clrptn;                       /* µITRON clears the complement */
	taskEXIT_CRITICAL();
	return E_OK;
}

ER twai_flg(ID flgid, FLGPTN waiptn, uint32_t wfmode, FLGPTN *p_flgptn, TMO tmout)
{
	int c = core_of(flgid), i = local(flgid);
	if (i < 1 || i > NFLG || !flg[c][i].used) return E_NOEXS;
	if (!waiptn) return E_PAR;
	flg_t *f = &flg[c][i];
	struct waiter w = { NULL, xTaskGetCurrentTaskHandle(), waiptn, wfmode, 0, 0 };

	taskENTER_CRITICAL();
	if (met(f->ptn, waiptn, wfmode)) {
		w.got = f->ptn;
		if (f->atr & TA_CLR) f->ptn = 0;
		taskEXIT_CRITICAL();
		if (p_flgptn) *p_flgptn = w.got;
		return E_OK;
	}
	if (tmout == TMO_POL) { taskEXIT_CRITICAL(); return E_TMOUT; }
	if (!(f->atr & TA_WMUL) && f->wait) { taskEXIT_CRITICAL(); return E_OBJ; }
	w.next = f->wait;
	f->wait = &w;
	taskEXIT_CRITICAL();

	DSP_WAIT(ulTaskNotifyTake(pdTRUE, to_ticks(tmout)));

	taskENTER_CRITICAL();
	if (!w.done) {                                 /* timed out: unlink */
		for (struct waiter **pp = &f->wait; *pp; pp = &(*pp)->next)
			if (*pp == &w) { *pp = w.next; break; }
		taskEXIT_CRITICAL();
		return E_TMOUT;
	}
	taskEXIT_CRITICAL();
	if (p_flgptn) *p_flgptn = w.got;
	return E_OK;
}

/* ---- semaphores ---- */

ER cre_sem(ID semid, const T_CSEM *pk)
{
	int c = core_of(semid), i = local(semid);
	if (!pk || pk->maxsem < 1) return E_PAR;
	if (i < 1 || i > NSEM) return E_ID;
	if (sem[c][i]) return E_OBJ;
	sem[c][i] = xSemaphoreCreateCounting((UBaseType_t)pk->maxsem,
	                                     (UBaseType_t)pk->isemcnt);
	return sem[c][i] ? E_OK : E_NOMEM;
}

/* Deleting an object with a task waiting on it owes that task E_DLT, which
 * FreeRTOS has no way to deliver — a deleted queue's waiters are simply gone.
 * The camera deletes what it created dynamically, where there is nothing
 * waiting; a waiter here would stay blocked. */
ER del_sem(ID semid)
{
	int c = core_of(semid), i = local(semid);

	if (i < 1 || i > NSEM || !sem[c][i]) return E_NOEXS;
	vSemaphoreDelete(sem[c][i]);
	sem[c][i] = NULL;
	return E_OK;
}

ID acre_sem(const T_CSEM *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NSEM; i++) {
		if (sem[c][i]) continue;
		ER e = cre_sem(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

ER sig_sem(ID semid)
{
	int c = core_of(semid), i = local(semid);
	if (i < 1 || i > NSEM || !sem[c][i]) return E_NOEXS;
	return xSemaphoreGive(sem[c][i]) == pdTRUE ? E_OK : E_OBJ;
}

/* The handler-side signal, which the camera's `iOlySmSi` path uses. */
ER isig_sem(ID semid)
{
	int c = core_of(semid), i = local(semid);
	BaseType_t woken = pdFALSE;

	if (i < 1 || i > NSEM || !sem[c][i]) return E_NOEXS;
	if (xSemaphoreGiveFromISR(sem[c][i], &woken) != pdTRUE) return E_QOVR;
	portYIELD_FROM_ISR(woken);
	return E_OK;
}

ER twai_sem(ID semid, TMO tmout)
{
	int c = core_of(semid), i = local(semid);
	if (i < 1 || i > NSEM || !sem[c][i]) return E_NOEXS;
	return DSP_WAIT(xSemaphoreTake(sem[c][i], to_ticks(tmout))) == pdTRUE
	       ? E_OK : E_TMOUT;
}

/* ---- message buffers: the camera's main IPC ---- */

ER cre_mbf(ID mbfid, const T_CMBF *pk)
{
	int c = core_of(mbfid), i = local(mbfid);
	if (!pk || !pk->mbfsz) return E_PAR;
	if (i < 1 || i > NMBF) return E_ID;
	if (mbf[c][i]) return E_OBJ;
	mbf[c][i] = xMessageBufferCreate(pk->mbfsz);
	mbf_max[c][i] = pk->maxmsz;
	return mbf[c][i] ? E_OK : E_NOMEM;
}

ER del_mbf(ID mbfid)
{
	int c = core_of(mbfid), i = local(mbfid);

	if (i < 1 || i > NMBF || !mbf[c][i]) return E_NOEXS;
	vMessageBufferDelete(mbf[c][i]);
	mbf[c][i] = NULL;
	return E_OK;
}

ID acre_mbf(const T_CMBF *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NMBF; i++) {
		if (mbf[c][i]) continue;
		ER e = cre_mbf(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

uint32_t itron_mbf_maxmsz(ID mbfid)
{
	int c = core_of(mbfid), i = local(mbfid);
	if (i < 1 || i > NMBF || !mbf[c][i]) return 0;
	return mbf_max[c][i];
}

ER tsnd_mbf(ID mbfid, const void *msg, uint32_t msgsz, TMO tmout)
{
	int c = core_of(mbfid), i = local(mbfid);
	if (i < 1 || i > NMBF || !mbf[c][i]) return E_NOEXS;
	if (!msg || !msgsz) return E_PAR;
	if (mbf_max[c][i] && msgsz > mbf_max[c][i]) return E_PAR;
	return DSP_WAIT(xMessageBufferSend(mbf[c][i], msg, msgsz, to_ticks(tmout))) == msgsz
	       ? E_OK : E_TMOUT;
}

/* Returns the message's size, or an E_* code. */
int trcv_mbf(ID mbfid, void *msg, uint32_t maxsz, TMO tmout)
{
	int c = core_of(mbfid), i = local(mbfid);
	if (i < 1 || i > NMBF || !mbf[c][i]) return E_NOEXS;
	size_t n = DSP_WAIT(xMessageBufferReceive(mbf[c][i], msg, maxsz,
	                                          to_ticks(tmout)));
	return n ? (int)n : E_TMOUT;
}

/* ---- data queues ---- *
 *
 * A µITRON data queue carries one word per item, which is what the camera's
 * `od dtq all` shows (CPU0's CPU0_MOV_PLA holds 16, CPU1's and CPU2's 3 or 4
 * each).  A FreeRTOS queue of uint32_t is the same thing; a dtqcnt of 0 means
 * a queue with no buffer at all, where a sender waits for a receiver, and
 * that is approximated with room for one item — the only difference a caller
 * can see is that its first send does not block.
 */

ER cre_dtq(ID dtqid, const T_CDTQ *pk)
{
	int c = core_of(dtqid), i = local(dtqid);
	if (!pk) return E_PAR;
	if (i < 1 || i > NDTQ) return E_ID;
	if (dtq[c][i]) return E_OBJ;
	dtq[c][i] = xQueueCreate(pk->dtqcnt ? pk->dtqcnt : 1, sizeof(uint32_t));
	return dtq[c][i] ? E_OK : E_NOMEM;
}

ID acre_dtq(const T_CDTQ *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NDTQ; i++) {
		if (dtq[c][i]) continue;
		ER e = cre_dtq(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

ER tsnd_dtq(ID dtqid, uint32_t data, TMO tmout)
{
	int c = core_of(dtqid), i = local(dtqid);
	if (i < 1 || i > NDTQ || !dtq[c][i]) return E_NOEXS;
	return DSP_WAIT(xQueueSend(dtq[c][i], &data, to_ticks(tmout))) == pdTRUE
	       ? E_OK : E_TMOUT;
}

ER snd_dtq(ID dtqid, uint32_t data)  { return tsnd_dtq(dtqid, data, TMO_FEVR); }
ER psnd_dtq(ID dtqid, uint32_t data) { return tsnd_dtq(dtqid, data, TMO_POL); }

ER ipsnd_dtq(ID dtqid, uint32_t data)
{
	int c = core_of(dtqid), i = local(dtqid);
	BaseType_t woken = pdFALSE;
	if (i < 1 || i > NDTQ || !dtq[c][i]) return E_NOEXS;
	if (xQueueSendFromISR(dtq[c][i], &data, &woken) != pdTRUE) return E_TMOUT;
	portYIELD_FROM_ISR(woken);
	return E_OK;
}

/* Forced send: the queue never refuses it, so the oldest item goes. */
ER fsnd_dtq(ID dtqid, uint32_t data)
{
	int c = core_of(dtqid), i = local(dtqid);
	uint32_t drop;
	if (i < 1 || i > NDTQ || !dtq[c][i]) return E_NOEXS;
	taskENTER_CRITICAL();
	if (xQueueSend(dtq[c][i], &data, 0) != pdTRUE) {
		xQueueReceive(dtq[c][i], &drop, 0);
		xQueueSend(dtq[c][i], &data, 0);
	}
	taskEXIT_CRITICAL();
	return E_OK;
}

ER trcv_dtq(ID dtqid, uint32_t *p_data, TMO tmout)
{
	int c = core_of(dtqid), i = local(dtqid);
	if (i < 1 || i > NDTQ || !dtq[c][i]) return E_NOEXS;
	if (!p_data) return E_PAR;
	return DSP_WAIT(xQueueReceive(dtq[c][i], p_data, to_ticks(tmout))) == pdTRUE
	       ? E_OK : E_TMOUT;
}

ER rcv_dtq(ID dtqid, uint32_t *p)  { return trcv_dtq(dtqid, p, TMO_FEVR); }
ER prcv_dtq(ID dtqid, uint32_t *p) { return trcv_dtq(dtqid, p, TMO_POL); }

/* ---- mailboxes ---- *
 *
 * A mailbox does not copy anything: the sender hands over a message it owns
 * and the queue is threaded through a header at the front of each one, so the
 * list is written out here rather than mapped onto a FreeRTOS queue.  A
 * counting semaphore carries the waiting, which gives FIFO waiters; TA_MPRI
 * keeps the *messages* in priority order, which is what the camera's
 * TAKE_UTIL_IN (TF|MF) asks for.
 */

ER cre_mbx(ID mbxid, const T_CMBX *pk)
{
	int c = core_of(mbxid), i = local(mbxid);
	if (!pk) return E_PAR;
	if (i < 1 || i > NMBX) return E_ID;
	if (mbx[c][i].used) return E_OBJ;
	mbx[c][i].sem = xSemaphoreCreateCounting(0x7FFF, 0);
	if (!mbx[c][i].sem) return E_NOMEM;
	mbx[c][i].used = 1;
	mbx[c][i].atr = pk->mbxatr;
	mbx[c][i].head = NULL;
	return E_OK;
}

ID acre_mbx(const T_CMBX *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NMBX; i++) {
		if (mbx[c][i].used) continue;
		ER e = cre_mbx(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

ER snd_mbx(ID mbxid, T_MSG *msg)
{
	int c = core_of(mbxid), i = local(mbxid);
	mbx_t *m;
	if (i < 1 || i > NMBX || !mbx[c][i].used) return E_NOEXS;
	if (!msg) return E_PAR;
	m = &mbx[c][i];
	msg->msgnext = NULL;
	taskENTER_CRITICAL();
	if (!m->head) {
		m->head = msg;
	} else if (m->atr & TA_MPRI) {
		uint32_t pri = ((T_MSG_PRI *)msg)->msgpri;
		T_MSG **pp = &m->head;
		while (*pp && ((T_MSG_PRI *)*pp)->msgpri <= pri)
			pp = &(*pp)->msgnext;
		msg->msgnext = *pp;
		*pp = msg;
	} else {
		T_MSG *t = m->head;
		while (t->msgnext) t = t->msgnext;
		t->msgnext = msg;
	}
	taskEXIT_CRITICAL();
	xSemaphoreGive(m->sem);
	return E_OK;
}

ER trcv_mbx(ID mbxid, T_MSG **ppk_msg, TMO tmout)
{
	int c = core_of(mbxid), i = local(mbxid);
	mbx_t *m;
	if (i < 1 || i > NMBX || !mbx[c][i].used) return E_NOEXS;
	if (!ppk_msg) return E_PAR;
	m = &mbx[c][i];
	if (DSP_WAIT(xSemaphoreTake(m->sem, to_ticks(tmout))) != pdTRUE) return E_TMOUT;
	taskENTER_CRITICAL();
	*ppk_msg = m->head;
	if (m->head) m->head = m->head->msgnext;
	taskEXIT_CRITICAL();
	return *ppk_msg ? E_OK : E_TMOUT;
}

ER rcv_mbx(ID mbxid, T_MSG **p)  { return trcv_mbx(mbxid, p, TMO_FEVR); }
ER prcv_mbx(ID mbxid, T_MSG **p) { return trcv_mbx(mbxid, p, TMO_POL); }

/* ---- mutexes ---- *
 *
 * µITRON's TA_INHERIT is a FreeRTOS mutex exactly; TA_CEILING is not offered
 * and a pool created with it is refused rather than quietly locking like an
 * ordinary mutex.
 */

ER cre_mtx(ID mtxid, const T_CMTX *pk)
{
	int c = core_of(mtxid), i = local(mtxid);
	if (!pk) return E_PAR;
	/* The protocol is a two-bit field, not a flag: TA_INHERIT is 2 and
	 * TA_CEILING is 3, so a mask test refuses both. */
	if ((pk->mtxatr & 0x03) == TA_CEILING) return E_NOSPT;
	if (i < 1 || i > NMTX) return E_ID;
	if (mtx[c][i]) return E_OBJ;
	mtx[c][i] = xSemaphoreCreateMutex();
	return mtx[c][i] ? E_OK : E_NOMEM;
}

ID acre_mtx(const T_CMTX *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NMTX; i++) {
		if (mtx[c][i]) continue;
		ER e = cre_mtx(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

ER tloc_mtx(ID mtxid, TMO tmout)
{
	int c = core_of(mtxid), i = local(mtxid);
	if (i < 1 || i > NMTX || !mtx[c][i]) return E_NOEXS;
	return DSP_WAIT(xSemaphoreTake(mtx[c][i], to_ticks(tmout))) == pdTRUE
	       ? E_OK : E_TMOUT;
}

ER loc_mtx(ID mtxid)  { return tloc_mtx(mtxid, TMO_FEVR); }
ER ploc_mtx(ID mtxid) { return tloc_mtx(mtxid, TMO_POL); }

ER unl_mtx(ID mtxid)
{
	int c = core_of(mtxid), i = local(mtxid);
	if (i < 1 || i > NMTX || !mtx[c][i]) return E_NOEXS;
	return xSemaphoreGive(mtx[c][i]) == pdTRUE ? E_OK : E_ILUSE;
}

/* ---- fixed-size memory pools ---- *
 *
 * blkcnt blocks of blksz, carved out of the kernel heap once at creation and
 * handed out through a free list threaded through the blocks themselves; the
 * counting semaphore is what a waiting task waits on.
 */

ER cre_mpf(ID mpfid, const T_CMPF *pk)
{
	int c = core_of(mpfid), i = local(mpfid);
	uint32_t blksz;
	char *mem;
	if (!pk || !pk->blkcnt || !pk->blksz) return E_PAR;
	if (i < 1 || i > NMPF) return E_ID;
	if (mpf[c][i].used) return E_OBJ;
	blksz = (pk->blksz + 3) & ~3u;                 /* a block holds a pointer */
	if (blksz < sizeof(void *)) blksz = sizeof(void *);
	mem = pvPortMalloc(blksz * pk->blkcnt);
	if (!mem) return E_NOMEM;
	mpf[c][i].sem = xSemaphoreCreateCounting(pk->blkcnt, pk->blkcnt);
	if (!mpf[c][i].sem) { vPortFree(mem); return E_NOMEM; }
	mpf[c][i].free = NULL;
	for (uint32_t k = 0; k < pk->blkcnt; k++) {
		void **b = (void **)(mem + blksz * k);
		*b = mpf[c][i].free;
		mpf[c][i].free = b;
	}
	mpf[c][i].mem = mem;
	mpf[c][i].blksz = blksz;
	mpf[c][i].blkcnt = pk->blkcnt;
	mpf[c][i].used = 1;
	return E_OK;
}

ID acre_mpf(const T_CMPF *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NMPF; i++) {
		if (mpf[c][i].used) continue;
		ER e = cre_mpf(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

ER tget_mpf(ID mpfid, void **p_blk, TMO tmout)
{
	int c = core_of(mpfid), i = local(mpfid);
	mpf_t *p;
	if (i < 1 || i > NMPF || !mpf[c][i].used) return E_NOEXS;
	if (!p_blk) return E_PAR;
	p = &mpf[c][i];
	if (DSP_WAIT(xSemaphoreTake(p->sem, to_ticks(tmout))) != pdTRUE) return E_TMOUT;
	taskENTER_CRITICAL();
	*p_blk = p->free;
	if (p->free) p->free = *(void **)p->free;
	taskEXIT_CRITICAL();
	return *p_blk ? E_OK : E_TMOUT;
}

ER get_mpf(ID mpfid, void **p)  { return tget_mpf(mpfid, p, TMO_FEVR); }
ER pget_mpf(ID mpfid, void **p) { return tget_mpf(mpfid, p, TMO_POL); }

ER rel_mpf(ID mpfid, void *blk)
{
	int c = core_of(mpfid), i = local(mpfid);
	mpf_t *p;
	if (i < 1 || i > NMPF || !mpf[c][i].used) return E_NOEXS;
	p = &mpf[c][i];
	if (!blk || (char *)blk < p->mem ||
	    (char *)blk >= p->mem + p->blksz * p->blkcnt) return E_PAR;
	taskENTER_CRITICAL();
	*(void **)blk = p->free;
	p->free = blk;
	taskEXIT_CRITICAL();
	xSemaphoreGive(p->sem);
	return E_OK;
}

/* ---- variable-size memory pools ---- *
 *
 * These come out of the kernel heap against a byte budget per pool, with the
 * size kept in a word in front of each block so a release can give it back.
 * It is not the camera's own allocator and it does not fragment the same way,
 * so a pool that fits here might not fit there; what a caller sees is the
 * same, including E_TMOUT when the budget is gone.
 */

ER cre_mpl(ID mplid, const T_CMPL *pk)
{
	int c = core_of(mplid), i = local(mplid);
	if (!pk || !pk->mplsz) return E_PAR;
	if (i < 1 || i > NMPL) return E_ID;
	if (mpl[c][i].used) return E_OBJ;
	mpl[c][i].used = 1;
	mpl[c][i].left = pk->mplsz;
	mpl[c][i].size = pk->mplsz;
	return E_OK;
}

ID acre_mpl(const T_CMPL *pk)
{
	int c = (int)board_core_id();
	for (int i = 1; i <= NMPL; i++) {
		if (mpl[c][i].used) continue;
		ER e = cre_mpl(ITRON_ID(c, i), pk);
		return e == E_OK ? ITRON_ID(c, i) : e;
	}
	return E_NOMEM;
}

ER tget_mpl(ID mplid, uint32_t blksz, void **p_blk, TMO tmout)
{
	int c = core_of(mplid), i = local(mplid);
	uint32_t need = ((blksz + 3) & ~3u) + 4;
	uint32_t *b = NULL;
	if (i < 1 || i > NMPL || !mpl[c][i].used) return E_NOEXS;
	if (!p_blk || !blksz) return E_PAR;
	(void)tmout;                     /* no waiting: the budget is not freed
	                                  * by anything but a rel_mpl, which a
	                                  * blocked caller cannot be holding */
	/* The budget moves under a critical section, the allocation itself
	 * outside one: heap_4's pvPortMalloc suspends the scheduler, which
	 * with interrupts off and the task lock held is a deadlock, and that
	 * is exactly how this hung the first time. */
	taskENTER_CRITICAL();
	if (mpl[c][i].left >= need) mpl[c][i].left -= need;
	else need = 0;
	taskEXIT_CRITICAL();
	if (!need) return E_TMOUT;
	b = pvPortMalloc(need);
	if (!b) {
		taskENTER_CRITICAL();
		mpl[c][i].left += need;
		taskEXIT_CRITICAL();
		return E_TMOUT;
	}
	*b = need;
	*p_blk = b + 1;
	return E_OK;
}

ER get_mpl(ID mplid, uint32_t sz, void **p)  { return tget_mpl(mplid, sz, p, TMO_FEVR); }
ER pget_mpl(ID mplid, uint32_t sz, void **p) { return tget_mpl(mplid, sz, p, TMO_POL); }

ER rel_mpl(ID mplid, void *blk)
{
	int c = core_of(mplid), i = local(mplid);
	uint32_t *b = (uint32_t *)blk - 1;
	if (i < 1 || i > NMPL || !mpl[c][i].used) return E_NOEXS;
	if (!blk) return E_PAR;
	taskENTER_CRITICAL();
	mpl[c][i].left += *b;
	if (mpl[c][i].left > mpl[c][i].size) mpl[c][i].left = mpl[c][i].size;
	taskEXIT_CRITICAL();
	vPortFree(b);
	return E_OK;
}
