/* Console, timer and interrupt controller.  See board.h for where every
 * register address comes from. */
#include "board.h"

void kputc(char c)
{
	if (c == '\n') REG(SIO5_BASE + SIO_TXD) = '\r';
	REG(SIO5_BASE + SIO_TXD) = (uint8_t)c;
}

void kputs(const char *s)
{
	while (*s) kputc(*s++);
}

void kputu(uint32_t v)
{
	char b[11];
	int n = 0;
	do { b[n++] = '0' + v % 10; v /= 10; } while (v);
	while (n) kputc(b[--n]);
}

void kputx(uint32_t v)
{
	for (int i = 28; i >= 0; i -= 4) kputc("0123456789abcdef"[(v >> i) & 0xf]);
}

const uint32_t board_cpublk[NCORES] = { 0x99200000u, 0x99300000u, 0x99B00000u };

/* One vector per interrupt level, in port/portasm.S at VECT_BASE.  All three
 * cores share them: each reads its own core number and works from that. */
extern void *const vKernelIrqVector[NLEVEL];
void vPortYieldIsr(unsigned irq, void *arg);
static void board_tick_isr(unsigned irq, void *arg);

/* One handler per IRQ, shared by the cores (the route decides which core
 * takes it), with a count each for anything that wants to see them arrive. */
static struct { irq_fn fn; void *arg; volatile uint32_t n; } irq_tab[NIRQ];

#ifdef SPLICE
/* In the splice the camera's own irq_register (0x7D9C5AB8) stays in place:
 * 28 handlers are registered through it before this kernel is handed the
 * machine, and its three per-core tables are in the firmware's DRAM rather
 * than this kernel's .bss, so they survive the hand-off while anything
 * recorded here would not.  So an IRQ this kernel has not claimed itself is
 * looked up there instead.  Those handlers take no arguments — the stock
 * dispatcher calls them with `calls (a0)` — and 0x7D9C5CB5 is the firmware's
 * own dummy, which it stores when unregistering. */
static const uint32_t fw_irq_tab[NCORES] = { 0xA0A1C494u, 0xA0A1C67Cu, 0xA0A1C864u };
#define FW_IRQ_DUMMY 0x7D9C5CB5u        /* what it stores when unregistering */

static void board_fw_handler(unsigned irq, void *arg)
{
	(void)irq;
	((void (*)(void))arg)();
}

int board_fw_chain(unsigned irq)
{
	uint32_t fn = REG(fw_irq_tab[board_core_id()] + 4 * irq);

	if (!fn || fn == FW_IRQ_DUMMY) return 0;
	((void (*)(void))fn)();
	return 1;
}
#else
int board_fw_chain(unsigned irq)
{
	(void)irq;
	return 0;
}
#endif

irq_fn board_irq_handler(unsigned irq, void **arg)
{
	if (irq >= NIRQ) return NULL;
	if (irq_tab[irq].fn) {
		irq_tab[irq].n++;
		*arg = irq_tab[irq].arg;
		return irq_tab[irq].fn;
	}
#ifdef SPLICE
	{
		uint32_t fn = REG(fw_irq_tab[board_core_id()] + 4 * irq);
		if (fn) {
			irq_tab[irq].n++;
			*arg = (void *)fn;
			return board_fw_handler;
		}
	}
#endif
	return NULL;
}

uint32_t board_irq_count(unsigned irq)
{
	return irq < NIRQ ? irq_tab[irq].n : 0;
}

void board_irq_register(unsigned irq, unsigned core, unsigned level,
                        irq_fn fn, void *arg)
{
	if (irq >= NIRQ || core >= NCORES || level >= NLEVEL) return;
	irq_tab[irq].arg = arg;
	irq_tab[irq].fn = fn;
	irq_tab[irq].n = 0;
	/* Only this core's route: the firmware's own irq_register also clears
	 * the other two, which cannot be copied here because IRQ 120 is each
	 * core's private mailbox and every core registers it for itself —
	 * doing it the firmware's way deadlocked the inter-core yield. */
	REG(CPUBLK_ROUTE(core, irq)) = 1u << level;
}

void board_irq_unregister(unsigned irq, unsigned core)
{
	if (irq >= NIRQ || core >= NCORES) return;
	REG(CPUBLK_ROUTE(core, irq)) = 0;
	irq_tab[irq].fn = NULL;
}

/* Run by each core on itself. */
void board_core_init(void)
{
	uint32_t c = board_core_id();

	/* The core takes the top half of 0x801C as the base its IVARn low
	 * halves hang off, so every core can use the one vector page. */
	REG(IVAR_BASE) = VECT_BASE;
	for (unsigned L = 0; L < NLEVEL; L++) {
		REG16(IVAR(L)) = (uint16_t)(uint32_t)vKernelIrqVector[L];
		/* Group 16 + L carries every IRQ routed to this core at level
		 * L: set its level and unmask it, leaving the IR nibble alone
		 * (ID = 0).  All seven, so a registration from another core
		 * never has to touch this core's own registers. */
		REG16(GICR(16 + L)) = (L << 12) | 0x0100;
	}

	/* This core's mailbox is how it is yielded, by itself or by another. */
	REG(CPUBLK_MBOX_CLR(c)) = 0xFFFFFFFFu;
	board_irq_register(IRQ_MBOX, c, KERNEL_LEVEL, vPortYieldIsr, NULL);
}

/* Any timer channel but 0, which is the 1 MHz prescaler the rest count. */
void board_timer_start(unsigned ch, unsigned period_us)
{
	REG(TIMER_CMP(0)) = 191;                 /* prescaler: 192 MHz -> 1 MHz */
	REG(TIMER_CTRL(0)) = 0xC0;               /* reset + run */

	REG(TIMER_CMP(ch)) = period_us - 1;
	REG(TIMER_IST) = 1u << (ch - 1);         /* ack anything stale */
	REG(TIMER_IEN) = REG(TIMER_IEN) | (1u << (ch - 1));
	REG(TIMER_CTRL(ch)) = 0xC0;              /* reset + run */
}

void board_timer_stop(unsigned ch)
{
	REG(TIMER_CTRL(ch)) = 0;
	REG(TIMER_IEN) = REG(TIMER_IEN) & ~(1u << (ch - 1));
	REG(TIMER_IST) = 1u << (ch - 1);
}

/* One tick for the system, on core 0; the scheduler yields the others. */
void board_tick_start(unsigned hz)
{
	board_irq_register(TIMER_IRQ(TICK_CH), 0, KERNEL_LEVEL, board_tick_isr, NULL);
	board_timer_start(TICK_CH, 1000000u / hz);
}

/* The tick is just a registered handler like any other — with one thing on
 * top of it in the splice.
 *
 * The camera's kernel ticks off the same timer channel, so the camera
 * registers a handler of its own on this very IRQ, and that handler does more
 * than tick a kernel: it counts to five and signals a semaphore (0x7D9A2226
 * with id 11) that the start-up's own timing hangs off.  This kernel claimed
 * the IRQ first, so the firmware's handler never ran, and the boot went quiet
 * after CMI with nothing trapped and nothing to say why.  The two are chained
 * instead.  CPU1 and CPU2 need none of this: their tick IRQs (59 and 60) are
 * the camera's own and reach it through the fallback above. */
static void board_tick_isr(unsigned irq, void *arg)
{
	(void)irq; (void)arg;
	REG(TIMER_IST) = 1u << (TICK_CH - 1);
	vPortTick();
	board_fw_chain(TIMER_IRQ(TICK_CH));
}

/* Let CPU1 and CPU2 out of reset at `entry`.  The reset vector has to be in
 * place before the release bits go in, which is also the order the stock
 * loader uses. */
void board_start_cores(void *entry)
{
	REG(CPU1_START_PC) = (uint32_t)entry;
	REG(CPU2_START_PC) = (uint32_t)entry;
	REG(SYSCTL_CPUREL) = REG(SYSCTL_CPUREL) | (1u << 24) | (1u << 25);
}
