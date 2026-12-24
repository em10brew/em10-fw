/* Interrupt routing and the timer block.
 *
 * Each core has a 4 KiB block (0x99200000 CPU0, 0x99300000 CPU1,
 * 0x99B00000 CPU2):
 *   +4*irq        route: 1 << level delivers IRQ `irq` (< 122) to this core
 *   +0x200+4*(L%6) reads (irq + 1) * 4 of the lowest pending IRQ routed at
 *                level L, 0 when none
 *   +0x308/+0x30C/+0x310  mailbox: pending bits (writing ORs bits in: the
 *                RTOS's cross-core requests, 0x7D9C993B) / clear / set (the
 *                boot handshake); any pending bit drives this core's private
 *                IRQ 120, and a +0x310 set also latches IR[0] of group 22
 * A pending IRQ at level L asserts IR[0] of the core's group 16 + L, which
 * the RTOS pre-programs with LV = L (0x8940..0x8958).
 *
 * Timer block at 0x98900000, channels 0..9: control at 4*ch (0x40 reset,
 * 0x80 run), compare at 0x28 + 4*ch, count at 0x50 + 4*ch, interrupt enable
 * at 0x78 and status/ack (write 1 to clear) at 0x7C, bit ch - 1. Channel 0
 * is the prescaler (compare 191: 192 MHz / 192); the others count its
 * 1 MHz output and wrap at compare. Channel ch raises IRQ 57 + ch. */
#include "emu.h"

#define NIRQ 128
#define IRQ_MBOX 120

static uint32_t route[NCPU][0x400];   /* the whole 4 KiB block as registers */
static uint8_t line[NCPU][NIRQ];     /* per-core view of each IRQ line */
static uint32_t mbox_pend[NCPU];
uint64_t emu_ns;                     /* virtual time */

static int pending_at(int cpu, int level)
{
	for (int irq = 0; irq < 122; irq++)
		if (line[cpu][irq] && route[cpu][irq] == (1u << level)) return irq;
	return -1;
}

void irq_eval(cpu_t *c)
{
	for (int L = 0; L < 7; L++)
		if (pending_at(c->id, L) >= 0)
			c->sysreg[(0x900 + 4 * (16 + L)) / 2] |= 0x10;
	irq_update(c);
	if (c->irq_level < 7) c->halted = 0;
}

/* shared peripheral line: visible to every core, routing decides delivery */
void irq_set(int irq, int on)
{
	for (int i = 0; i < NCPU; i++) {
		if (line[i][irq] == on) continue;
		line[i][irq] = on;
		if (on) irq_eval(&cpus[i]);
	}
}

static void mbox_eval(int cpu)
{
	int on = mbox_pend[cpu] != 0;
	line[cpu][IRQ_MBOX] = on;
	/* a message also latches IR[0] of the target's group 22: the RTOS
	 * handshake (0x7D9A37EB) polls that bit with interrupts off, after
	 * IRQ 120 has been routed elsewhere */
	if (on) irq_request(cpu, 22, 0);
	if (on) irq_eval(&cpus[cpu]);
}

static uint32_t cpublk_rd(void *ctx, uint32_t off, int size)
{
	(void)size;
	int cpu = (int)(uintptr_t)ctx;
	if (off >= 0x200 && off < 0x218) {
		int L = (off - 0x200) / 4;
		int irq = pending_at(cpu, L);
		if (irq < 0 && L == 0) irq = pending_at(cpu, 6);
		return irq < 0 ? 0 : (irq + 1) * 4;
	}
	if (off == 0x308) return mbox_pend[cpu];
	return route[cpu][off / 4];
}

static void cpublk_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)size;
	int cpu = (int)(uintptr_t)ctx;
	switch (off) {
	case 0x308: mbox_pend[cpu] |= v; line[cpu][IRQ_MBOX] = mbox_pend[cpu] != 0; irq_eval(&cpus[cpu]); return;
	case 0x310: if (getenv("EMU_IRQ_LOG")) logmsg("cpu%d -> mbox%d %x (route %x)\n", emu_cpu->id, cpu, v, route[cpu][IRQ_MBOX]);
		mbox_pend[cpu] |= v; mbox_eval(cpu); return;
	case 0x30c: mbox_pend[cpu] &= ~v; mbox_eval(cpu); return;
	}
	if (off < 0x1e8 && route[cpu][off / 4] != v && getenv("EMU_ROUTE_LOG"))
		logmsg("cpu%d route irq %d = %x (pc %08x t=%.4f)\n", cpu, off / 4, v, PC, emu_ns / 1e9);
	route[cpu][off / 4] = v;
	if (off < 0x1e8) irq_eval(&cpus[cpu]);
}

/* ---- timers ---- */
#define NCH 10
static struct {
	uint32_t ctrl[NCH], cmp[NCH], base_ns[NCH];
	uint64_t start[NCH];      /* emu_ns when the channel last started */
	uint32_t ien, ist;
	uint64_t next_fire[NCH];  /* emu_ns of the next compare match */
} t;

static uint64_t tick_ns(void) { return 1000; } /* 1 MHz after the prescaler */

/* Channels count down from their compare value and reload: the firmware's
 * clock (0x7D996BAF) is 0x3FFFFFFF - channel 9, and the camera's channel 9
 * read 0x3EBA8237 some 21 s after power-on (SYSDUMP, test 26). */
static uint32_t ch_count(int ch)
{
	if (!(t.ctrl[ch] & 0x80)) return 0;
	uint64_t ticks = (emu_ns - t.start[ch]) / tick_ns();
	return t.cmp[ch] - (uint32_t)(ticks % ((uint64_t)t.cmp[ch] + 1));
}

static void ch_arm(int ch)
{
	uint64_t period = ((uint64_t)t.cmp[ch] + 1) * tick_ns();
	uint64_t since = emu_ns - t.start[ch];
	t.next_fire[ch] = t.start[ch] + (since / period + 1) * period;
}

static uint32_t timer_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	if (off < 0x28) return t.ctrl[off / 4];
	if (off < 0x50) return t.cmp[(off - 0x28) / 4];
	if (off < 0x78) return ch_count((off - 0x50) / 4);
	if (off == 0x78) return t.ien;
	if (off == 0x7c) return t.ist;
	return 0;
}

static void timer_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	static int log = -1;
	if (log < 0) log = getenv("EMU_TIMER_LOG") != NULL;
	if (log) logmsg("timer wr %02x = %x (pc %08x, t=%.6f)\n", off, v, PC, emu_ns / 1e9);
	if (off < 0x28) {
		int ch = off / 4;
		uint32_t old = t.ctrl[ch];
		t.ctrl[ch] = v;
		if ((v & 0x80) && !(old & 0x80)) { t.start[ch] = emu_ns; ch_arm(ch); }
		if (v & 0x40) t.start[ch] = emu_ns;
	} else if (off < 0x50) {
		int ch = (off - 0x28) / 4;
		t.cmp[ch] = v;
		if (t.ctrl[ch] & 0x80) ch_arm(ch);
	} else if (off == 0x78) {
		t.ien = v;
	} else if (off == 0x7c) {
		t.ist &= ~v;
		for (int ch = 1; ch < NCH; ch++)
			if (v & (1u << (ch - 1))) irq_set(57 + ch, 0);
	}
}

uint64_t timer_next_event(void)
{
	uint64_t best = UINT64_MAX;
	for (int ch = 1; ch < NCH; ch++)
		if ((t.ctrl[ch] & 0x80) && (t.ien & (1u << (ch - 1))) && t.next_fire[ch] < best) best = t.next_fire[ch];
	return best;
}

void timer_tick(void)
{
	for (int ch = 1; ch < NCH; ch++) {
		if (!(t.ctrl[ch] & 0x80) || emu_ns < t.next_fire[ch]) continue;
		ch_arm(ch);
		uint32_t bit = 1u << (ch - 1);
		if (t.ien & bit) {
			t.ist |= bit;
			irq_set(57 + ch, 1);
		}
	}
}

void intc_dump(void)
{
	for (int c = 0; c < NCPU; c++) {
		logmsg("cpu%d routed:", c);
		for (int irq = 0; irq < 122; irq++)
			if (route[c][irq]) logmsg(" %d%s/L%d", irq, line[c][irq] ? "*" : "", __builtin_ctz(route[c][irq]));
		logmsg("\n");
	}
}

void intc_init(void)
{
	static const uint32_t base[NCPU] = { 0x99200000, 0x99300000, 0x99B00000 };
	for (int i = 0; i < NCPU; i++)
		mem_map_io(&(mmio_t){ "cpublk", base[i], 0x1000, cpublk_rd, cpublk_wr, (void *)(uintptr_t)i });
	mem_map_io(&(mmio_t){ "timer", 0x98900000, 0x1000, timer_rd, timer_wr, NULL });
}
