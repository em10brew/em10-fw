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
 * timer (0x8807).
 *
 * Also modelled: the two lens sync generators (0x7DA9147E, 0x7DA9185C), which
 * time the pulses a lens follows in live view; they only run with a lens on
 * the mount. +0x17C / +0x1E0 = 1 starts channel 0 / 1 and 0 resets it,
 * +0x180 / +0x1E4 = 1 aborts it, and +0x198 / +0x1FC reads its state: 0
 * reset, 4 running, 5 aborted (0x7DA9528B refuses a command in the wrong
 * one, "mec 15008002"). A running channel sets status 0x8000 / 0x20000 once
 * a frame. The pulses themselves and the counts in +0x184.. are not modelled.
 * Every other register is a plain register. */
#include "emu.h"

#define IRQ_MEC 2
#define MEC_CHARGE 20000000ull
static uint32_t r[0x400];
static uint64_t due[2];

#define SYNC_FRAME 16666667ull   /* FE_VD of fe.c */
static const struct { uint32_t run, abort, state, bit; } sync[2] = {
	{ 0x17c, 0x180, 0x198, 0x8000 }, { 0x1e0, 0x1e4, 0x1fc, 0x20000 },
};
static uint64_t sync_due[2];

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
	for (int k = 0; k < 2; k++) {
		if (off == sync[k].run) {
			r[sync[k].state / 4] = (v & 1) ? 4 : 0;
			sync_due[k] = (v & 1) ? emu_ns + SYNC_FRAME : 0;
		} else if (off == sync[k].abort && (v & 1)) {
			r[sync[k].state / 4] = 5;
			sync_due[k] = 0;
		}
	}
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
	for (int k = 0; k < 2; k++)
		if (sync_due[k] && emu_ns >= sync_due[k]) {
			sync_due[k] += SYNC_FRAME;
			r[0x08 / 4] |= sync[k].bit;
			mec_irq();
		}
}

uint64_t mec_next_event(void)
{
	uint64_t t = UINT64_MAX;
	for (int k = 0; k < 2; k++)
		if (due[k] && due[k] < t) t = due[k];
	for (int k = 0; k < 2; k++)
		if (sync_due[k] && sync_due[k] < t) t = sync_due[k];
	return t;
}

void mec_init(void)
{
	mem_map_io(&(mmio_t){ "mec", 0x9BA00000, 0x1000, mec_rd, mec_wr, NULL });
}
