/* Strobe controller at 0x9B900000 (driver 0x7DB79xxx). Plain registers, but
 * for the X-contact latch: +0x24 = 1 arms it (0x7DB79866, before an exposure)
 * and +0x28 bit 0 is set once the first curtain has opened. The exposure ends
 * by reading it, and 0 is damage 0x8903 (0x7DA998B4). */
#include "emu.h"

static uint32_t r[0x400];

void stb_xcontact(void)
{
	r[0x28 / 4] |= 1;
}

static uint32_t stb_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	return r[off / 4];
}

static void stb_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	r[off / 4] = v;
	if (off == 0x24 && (v & 1)) r[0x28 / 4] &= ~1u;
}

void stb_init(void)
{
	mem_map_io(&(mmio_t){ "stb", 0x9B900000, 0x1000, stb_rd, stb_wr, NULL });
}
