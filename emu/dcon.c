/* Display controller at 0x9C000000 (driver 0x7DBB7xxx-0x7DBBAxxx, IRQ 21,
 * handler 0x7DBB8026). +0x0C enables interrupt sources, +0x14 is status
 * (write 1 clears); IRQ 21 is high while status & enable. Bit 0 is the frame
 * (vsync) event the display process waits on before it completes a queued
 * command (UPD_IMG, L_CSTM, …); the model raises it every DCON_FRAME ns. */
#include "emu.h"

#define DCON_FRAME 16666667ull /* 60 Hz */
static uint32_t r[0x400];
static uint64_t next_frame = DCON_FRAME;

static void dcon_irq(void)
{
	irq_set(21, (r[0x14 / 4] & r[0x0c / 4]) != 0);
}

static uint32_t dcon_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	return r[off / 4];
}

static void dcon_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (getenv("EMU_DCON_LOG")) logmsg("dcon wr %03x = %x (pc %08x t=%.4f)\n", off, v, PC, emu_ns / 1e9);
	if (off == 0x14) r[off / 4] &= ~v;
	else r[off / 4] = v;
	dcon_irq();
}

void dcon_tick(void)
{
	if (emu_ns < next_frame) return;
	next_frame += DCON_FRAME;
	r[0x14 / 4] |= 1;
	dcon_irq();
}

uint64_t dcon_next_event(void)
{
	return next_frame;
}

void dcon_init(void)
{
	mem_map_io(&(mmio_t){ "dcon", 0x9C000000, 0x1000, dcon_rd, dcon_wr, NULL });
}

uint32_t dcon_reg(uint32_t off)
{
	return r[off / 4];
}
