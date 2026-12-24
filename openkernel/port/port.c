/* The architecture half of the port: initial task frames, bringing the three
 * cores up, the spinlocks, the inter-core yield, and the one interrupt vector
 * the kernel needs. */
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"

/* PSW with interrupts enabled and every level unmasked.  `rti` restores only
 * the low half of PSW, which is where these bits live. */
#define portINITIAL_PSW  0x0F00u

void vPortStartFirstTask(void);
void vPortSecondaryEntry(void);                 /* board/start.S */
irq_fn board_irq_handler(unsigned irq, void **arg);

/* The seven vectors in portasm.S, one per interrupt level. */
#define VEC(n) void vKernelIrqVector##n(void);
VEC(0) VEC(1) VEC(2) VEC(3) VEC(4) VEC(5) VEC(6)
#undef VEC
void *const vKernelIrqVector[NLEVEL] = {
	vKernelIrqVector0, vKernelIrqVector1, vKernelIrqVector2,
	vKernelIrqVector3, vKernelIrqVector4, vKernelIrqVector5,
	vKernelIrqVector6,
};

/* Interrupt nesting depth per core, kept by the vector itself. */
volatile uint32_t ulIsrNest[NCORES];
static volatile BaseType_t xSwitchPending[NCORES];

/* Dispatch disabled on this core, which is what the camera's dis_dsp /
 * ena_dsp pair means (itron.c).  It is honoured here, in the one place a
 * switch is taken, rather than by suspending the scheduler: FreeRTOS's own
 * suspend holds the task lock until it is resumed, which would stop the other
 * two cores from entering the kernel at all — and on the camera, where this
 * is the ordinary mutual exclusion, that wedged the boot.  A switch asked for
 * while dispatch is off stays pending and is taken when it comes back. */
volatile uint8_t ucDspOff[NCORES];

#if configNUMBER_OF_CORES == 1
volatile uint32_t ulPortCriticalNesting = 0;
#endif

StackType_t *pxPortInitialiseStack(StackType_t *pxTopOfStack, TaskFunction_t pxCode,
                                   void *pvParameters)
{
	pxTopOfStack -= 14;                         /* the frame portasm.S documents */
	pxTopOfStack[13] = (StackType_t)pxCode;     /* PC  */
	pxTopOfStack[12] = portINITIAL_PSW;         /* PSW */
	pxTopOfStack[11] = 0;                       /* d2  */
	pxTopOfStack[10] = 0;                       /* d3  */
	pxTopOfStack[9]  = 0;                       /* a2  */
	pxTopOfStack[8]  = 0;                       /* a3  */
	pxTopOfStack[7]  = (StackType_t)pvParameters; /* d0: the first argument */
	pxTopOfStack[6]  = 0;                       /* d1  */
	pxTopOfStack[5]  = 0;                       /* a0  */
	pxTopOfStack[4]  = 0;                       /* a1  */
	pxTopOfStack[3]  = 0;                       /* mdr */
	pxTopOfStack[2]  = 0;                       /* lir */
	pxTopOfStack[1]  = 0;                       /* lar */
	pxTopOfStack[0]  = 0;                       /* the word movm steps over */
	return pxTopOfStack;
}

/* ---- the spinlocks ----
 *
 * `bset Dm,(An)` ORs the mask into memory and sets Z when none of those bits
 * were already set, so it is an atomic test-and-set; `bclr` is the release.
 * This is the stock kernel's own mechanism (0x47001B6D), on the same hardware
 * word, using bits the stock kernel does not.  Callers always have interrupts
 * off on this core, so a handler cannot deadlock against the holder. */

static inline int xPortTryLock(uint32_t bit)
{
	int got;
	__asm__ volatile(
		"bset %1,(%2)\n\t"
		"beq 1f\n\t"
		"mov 0,%0\n\t"
		"bra 2f\n"
		"1:\tmov 1,%0\n"
		"2:"
		: "=&d"(got)
		: "d"(bit), "a"(HWLOCK)
		: "cc", "memory");
	return got;
}

#if configNUMBER_OF_CORES > 1

/* Both locks have to be **recursive per core**.  FreeRTOS's suspend path
 * takes the task lock and keeps it (vTaskSuspendAll holds it until
 * xTaskResumeAll), and a critical section entered while the scheduler is
 * suspended asks for it again; `bset` on a bit cannot tell that apart from
 * another core holding it, so the owner and depth are kept beside it.  Only
 * the owning core ever reads its own entry, and it has interrupts off while
 * it holds the lock, so the pair needs no protection of its own. */
#define LOCK_SLOT(bit) ((bit) == LOCK_TASK ? 0 : 1)
#define NO_OWNER 0xFF

static volatile uint8_t ucLockOwner[2] = { NO_OWNER, NO_OWNER };
static volatile uint8_t ucLockDepth[2];

void vPortLock(uint32_t bit)
{
	unsigned i = LOCK_SLOT(bit);
	uint8_t core = (uint8_t)board_core_id();

	if (ucLockOwner[i] == core) {
		ucLockDepth[i]++;
		return;
	}
	while (!xPortTryLock(bit)) { }
	ucLockOwner[i] = core;
	ucLockDepth[i] = 1;
}

void vPortUnlock(uint32_t bit)
{
	unsigned i = LOCK_SLOT(bit);

	configASSERT(ucLockOwner[i] == (uint8_t)board_core_id());
	if (--ucLockDepth[i] != 0) return;
	ucLockOwner[i] = NO_OWNER;
	__asm__ volatile("bclr %0,(%1)" :: "d"(bit), "a"(HWLOCK) : "cc", "memory");
}

void vPortYieldCore(BaseType_t xCoreID)
{
	REG(CPUBLK_MBOX_SET(xCoreID)) = MBOX_YIELD; /* raises that core's IRQ 120 */
	portMEMORY_BARRIER();
}

BaseType_t xPortInIsr(void)
{
	return ulIsrNest[board_core_id()] != 0;
}
#else
void vPortYield(void)
{
	REG(CPUBLK_MBOX_SET(0)) = MBOX_YIELD;
	portMEMORY_BARRIER();
}
#endif

/* ---- bringing the cores up ---- */

/* Each secondary core lands here from board/start.S with its own stack. */
void vPortSecondaryStart(void)
{
	extern void *volatile pxCurrentTCBs[];
	board_core_init();
	/* The idle tasks are created before xPortStartScheduler runs, so this
	 * is normally already set; the wait makes the order harmless. */
	while (pxCurrentTCBs[board_core_id()] == NULL) { }
	vPortStartFirstTask();
}

#ifdef SPLICE
/* In the splice the other two cores are already running when this kernel is
 * handed the machine — c_start released them long before the hand-off — so
 * they are not started here: they are waiting on this word in
 * board/splice.S, which is where the wait has to be because .text is not
 * loaded yet when they get there. */
#include "splice.h"
volatile uint32_t ulSpliceGo;
#endif

BaseType_t xPortStartScheduler(void)
{
#if configNUMBER_OF_CORES == 1
	ulPortCriticalNesting = 0;
#endif
	board_tick_start(configTICK_RATE_HZ);
#if configNUMBER_OF_CORES > 1
#ifdef SPLICE
	ulSpliceGo = SPLICE_GO;                     /* board/splice.S */
#else
	board_start_cores(vPortSecondaryEntry);
#endif
#endif
	vPortStartFirstTask();
	return pdFALSE;                             /* not reached */
}

void vPortEndScheduler(void)
{
	portDISABLE_INTERRUPTS();
	for (;;) { }
}

/* ---- the interrupt path ----
 *
 * Entered from portasm.S on the interrupted task's stack with PSW.IE clear
 * and this level masked, once per level; all three cores share the vectors.
 * Everything is a registered handler, the tick and the yield included. */

/* The tick, called by the timer's handler in board.c. */
void vPortTick(void)
{
	BaseType_t core = board_core_id();
#if configNUMBER_OF_CORES > 1
	/* xTaskIncrementTick wants a critical section, and interrupts the
	 * other cores itself when they have to yield. */
	UBaseType_t s = portENTER_CRITICAL_FROM_ISR();
	if (xTaskIncrementTick() != pdFALSE) xSwitchPending[core] = pdTRUE;
	portEXIT_CRITICAL_FROM_ISR(s);
#else
	if (xTaskIncrementTick() != pdFALSE) xSwitchPending[core] = pdTRUE;
#endif
}

/* The mailbox interrupt: somebody asked this core to reschedule — or the
 * camera asked it for something, because the mailbox is also how its own
 * cores talk to each other.  So only this kernel's own bit is taken and
 * cleared, and anything else pending in the word belongs to the camera's
 * handler for the same IRQ, which is chained for it (`cpu_call` posts a
 * cross-core call that way, and the boot's ROM load waits on one). */
void vPortYieldIsr(unsigned irq, void *arg)
{
	BaseType_t core = board_core_id();
	uint32_t pend = REG(CPUBLK_MBOX_PEND(core));
	(void)arg;

	if (pend & MBOX_YIELD) {
		REG(CPUBLK_MBOX_CLR(core)) = MBOX_YIELD;
		xSwitchPending[core] = pdTRUE;
	}
	/* Whatever is left over has to go one way or the other: a bit nobody
	 * clears holds IRQ 120 asserted for ever. */
	if ((pend & ~MBOX_YIELD) && !board_fw_chain(irq))
		REG(CPUBLK_MBOX_CLR(core)) = pend & ~MBOX_YIELD;
}

void vKernelIrqHandler(unsigned level)
{
	BaseType_t core = board_core_id();
	uint32_t v;

	while ((v = REG(CPUBLK_PEND(core, level))) != 0) {
		unsigned irq = v / 4 - 1;
		void *arg = NULL;
		irq_fn fn = board_irq_handler(irq, &arg);
		if (fn) fn(irq, arg);
		else REG(CPUBLK_ROUTE(core, irq)) = 0;  /* nothing claims it */
	}
	/* Drop IR[0] of this level's group; the controller puts it back if a
	 * routed line is still asserted. */
	REG16(GICR(16 + level)) = (level << 12) | 0x0100 | 0x01;

	/* vTaskSwitchContext takes the locks itself and must not be called
	 * from inside a critical section, so it comes last — and only on the
	 * way out of the outermost handler, because the frame a nested one
	 * returns to is not a task's.  Nothing nests today (a handler runs
	 * with PSW.IE clear), so this is always the outermost. */
	if (ulIsrNest[core] == 1 && xSwitchPending[core] != pdFALSE &&
	    !ucDspOff[core]) {
		xSwitchPending[core] = pdFALSE;
#if configNUMBER_OF_CORES > 1
		vTaskSwitchContext(core);
#else
		vTaskSwitchContext();
#endif
	}
}
