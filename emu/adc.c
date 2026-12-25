/* A/D converter at 0x98C00000, IRQ 114. Three units share the result
 * registers and the interrupt (driver: PER_ADCONV, 0x7D9D7E4D / 0x7D9D8717):
 *   A  single channel: +0x24 channel, +0x20 bit 0 start/busy, result +0x5C,
 *      +0x18 interrupt enable, +0x1C status (write 1 clears)
 *   B  scan of the channels selected in +0x00: +0x04 bit 0 start/busy,
 *      results +0x3C + 4*k for channel bit k, +0x10 enable, +0x14 status
 *   C  periodic scan: +0x28 = 1 runs it, +0x2C period, +0x30 enable,
 *      +0x34 status
 * Conversions finish at once; readings come from `level` (10-bit). */
#include "emu.h"
#include "models.h"

#define IRQ_ADC 114

/* channel bit k of the scan unit <-> driver channel ids 04 0d 22 26 15 16 29
 * (table at 0x7DA61858; 04 is the battery check, 0x300 in adc_init). The Mark
 * II has 22 29 16 .. 15 0d 26 04 (0x60113720). */
static uint16_t level[8] = { 0x200, 0x200, 0x200, 0x200, 0x200, 0x200, 0x200, 0x200 };

/* Channel 0x15 (bit 4) is the mode dial, a resistor ladder: the level picks
 * a position through the thresholds at 0x7DBC1520 and the position a mode
 * through 0x7DBC1558 (0 iAUTO 0x31, 1 P, 2 A, 3 S, 4 M, 5 movie 0x0A,
 * 6 photo story 0x39, 7 SCN 0x2A, 8 ART 0x33). EMU_DIAL=n sets position n
 * (default 1, P); the level used is the middle of its band. */
static const uint16_t dial_band[9] = { 0, 0x13, 0x3e, 0x6d, 0xa0, 0xd7, 0x110, 0x14b, 0x188 };
static uint32_t r[0x40];
static uint64_t c_next;

static void adc_irq(void)
{
	int on = (r[0x1c / 4] && r[0x18 / 4]) || (r[0x14 / 4] && r[0x10 / 4]) || (r[0x34 / 4] && r[0x30 / 4]);
	irq_set(IRQ_ADC, on);
}

static uint32_t adc_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	if (off >= 0x3c && off < 0x5c) return level[(off - 0x3c) / 4];
	if (off == 0x5c) return level[r[0x24 / 4] & 7];
	if (off == 0x04 || off == 0x20) return r[off / 4] & ~1u; /* never busy */
	return off < sizeof r ? r[off / 4] : 0;
}

static void adc_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (off >= sizeof r) return;
	switch (off) {
	case 0x1c: case 0x14: case 0x34: r[off / 4] &= ~v; break;      /* status: write 1 clears */
	case 0x04: r[off / 4] = v; if (v & 1) r[0x14 / 4] = 1; break;    /* scan done */
	case 0x20: r[off / 4] = v; if (v & 1) r[0x1c / 4] = 1; break;    /* single done */
	case 0x28: r[off / 4] = v; c_next = emu_ns + 1000000; break;
	default: r[off / 4] = v;
	}
	adc_irq();
}

void adc_tick(void)
{
	if (!(r[0x28 / 4] & 1) || emu_ns < c_next) return;
	c_next = emu_ns + 1000000;  /* the period register's unit is unknown; 1 ms */
	r[0x34 / 4] = 1;
	adc_irq();
}

uint64_t adc_next_event(void)
{
	return (r[0x28 / 4] & 1) ? c_next : UINT64_MAX;
}

void adc_init(void)
{
	level[fw->adc_battery] = 0x300;
	int d = getenv("EMU_DIAL") ? atoi(getenv("EMU_DIAL")) : 1;
	if (d >= 0 && d < 9) {
		d = fw->dial[d];
		level[4] = (dial_band[d] + (d < 8 ? dial_band[d + 1] : fw->dial_top)) / 2;
	}
	mem_map_io(&(mmio_t){ "adc", 0x98C00000, 0x1000, adc_rd, adc_wr, NULL });
}
