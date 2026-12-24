/* Mechanics controller at 0x9BA00000 (driver 0x7DA907xx-0x7DA91Dxx, IRQ 2,
 * handler 0x7DA9087A): stepper and actuator drive for the shutter and the
 * like. +0x08 is the status (the handler writes back what it read, which
 * clears it), +0x0C the interrupt enables; IRQ 2 is high while status &
 * enable.
 *
 * Modelled: the two analog comparators the shutter charge waits on
 * (0x7DA910D1). +0x13C + 0x10k is comparator k's set-up {ADC scan channel,
 * samples << 4, direction << 8, threshold x samples << 16}, +0x138 + 0x10k
 * bit 0 starts it and reads 1 while it runs; when the level crosses the
 * threshold it stops and sets status 0x200 << 2k or 0x400 << 2k, whichever
 * the driver enabled. Nothing moves here, so the crossing comes MEC_CHARGE
 * ns after the start: the firmware takes a charge of under 10 ms
 * (parameter 0x606BA2DC) for a fault (0x8809) and gives up at its own
 * timer (0x8807). Every other register is a plain register. */
#include "emu.h"

#define IRQ_MEC 2
#define MEC_CHARGE 20000000ull
static uint32_t r[0x400];
static uint64_t due[2];

static void mec_irq(void)
{
	irq_set(IRQ_MEC, (r[0x08 / 4] & r[0x0c / 4]) != 0);
}

static uint32_t mec_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	return r[off / 4];
}

static void mec_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (off == 0x08) { r[off / 4] &= ~v; mec_irq(); return; }
	r[off / 4] = v;
	if (off == 0x0c) mec_irq();
	for (int k = 0; k < 2; k++)
		if (off == 0x138 + 0x10u * k) due[k] = (v & 1) ? emu_ns + MEC_CHARGE : 0;
}

void mec_tick(void)
{
	for (int k = 0; k < 2; k++)
		if (due[k] && emu_ns >= due[k]) {
			due[k] = 0;
			r[(0x138 + 0x10 * k) / 4] &= ~1u;
			r[0x08 / 4] |= r[0x0c / 4] & (0x600u << (2 * k));
			if (getenv("EMU_MEC_LOG")) logmsg("mec: comparator %d crossed, status %x\n", k, r[0x08 / 4]);
			mec_irq();
		}
}

uint64_t mec_next_event(void)
{
	uint64_t t = UINT64_MAX;
	for (int k = 0; k < 2; k++)
		if (due[k] && due[k] < t) t = due[k];
	return t;
}

void mec_init(void)
{
	mem_map_io(&(mmio_t){ "mec", 0x9BA00000, 0x1000, mec_rd, mec_wr, NULL });
}
