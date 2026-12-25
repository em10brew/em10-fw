/* GPIO block at 0x9B800000 (8 KiB). Pin n < 0xC2 has its own register; the
 * firmware finds it through the table at 0x7D998364 (per_gio read 0x7D9E1690:
 * input level is bit 4; write: output level is bit 0). An input reads its
 * entry in `level` when set, otherwise the pin's own output (loopback).
 *
 * Timers (PER_GIO_TIMER, 0x7D9E2034/0x7D9E2092/0x7D9E21F4): channel k has
 * start at +0x10 + 12k (1 runs, 0 stops) and a count at +0x14 + 12k in
 * 1/16384 s (4 ms is written as 0x42); when it runs out the channel stops
 * and sets bit k of +0xC4 (write 1 clears), raising IRQ 24 while the same
 * bit is set in +0xDC. Channels 10-14 (starts +0x88-+0xB8, table 0x7DA64808)
 * have a status and an enable register each, +0xC8-+0xD8 and +0xE0-+0xF0, and
 * IRQ 25-29.
 *
 * +0xF4 / +0xF8 / +0xFC / +0x100 hold IRQ 30 / 31 / 32 / 33 asserted while
 * 1: the RTOS deferred-call queues (0x7D9DD7A1, 0x7D9DD801, 0x7D9DD861) post
 * an item, unmask the IRQ's route and write 1; the handler masks the route
 * again and leaves the line high.
 *
 * Bit search: a word written to +0x110 reads back at +0x104 as its count of
 * leading zeros and at +0x108 as its count of trailing zeros (32 for 0;
 * 0x7D9DBDC5 / 0x7D9DBDE7, used by the camera event dispatcher 0x7DB25AAE).
 *
 * Pin interrupts: the firmware's slot table at 0x7DA62FA0 (0xBC slots of
 * 0x20: {u8 pin, cfg reg, irq, handler, status reg, enable reg, rise bit,
 * fall bit}) puts 16 pins on each status/enable register pair (+0x1400 +4g /
 * +0x1464 +4g, IRQ 34 + g). An edge on a pin's input sets its rise or fall bit
 * in status (write 1 clears); the IRQ is high while status & enable. */
#include "emu.h"

#define NPIN 0xC2
#define PIN_TABLE 0x7D998364

static uint32_t reg[0x800];
static int16_t pin_at[0x800];          /* register index -> pin, -1 if none */
static int8_t level[NPIN];             /* forced input level, -1 = loopback */
static int16_t reg_of[NPIN];           /* pin -> register index, -1 if none */

#define NTIM 15
#define IRQ_GIO_TIMER 24
static uint64_t tim_due[NTIM]; /* 0 = stopped */

static void tim_irq(void)
{
	for (int k = 0; k < 6; k++)
		irq_set(IRQ_GIO_TIMER + k, (reg[0xc4 / 4 + k] & reg[0xdc / 4 + k]) != 0);
}

#define SLOTS 0x7DA62FA0
#define NSLOT 0xBC
static struct { int pin, st, en, irq; uint32_t rise, fall; } slot[NSLOT];

static int pin_in(int p)
{
	if (level[p] >= 0) return level[p];
	return reg_of[p] >= 0 ? (int)(reg[reg_of[p]] & 1) : 0;
}

static void edge_irq(void)
{
	uint8_t on[128] = {0};
	for (int i = 0; i < NSLOT; i++)
		if (reg[slot[i].st] & reg[slot[i].en] & (slot[i].rise | slot[i].fall)) on[slot[i].irq & 127] = 1;
	for (int i = 0; i < NSLOT; i++) irq_set(slot[i].irq, on[slot[i].irq & 127]);
}

static void edge(int p, int from, int to)
{
	if (from == to) return;
	if (getenv("EMU_GPIO_LOG")) logmsg("gpio pin %02x %d -> %d (t=%.6f)\n", p, from, to, emu_ns / 1e9);
	for (int i = 0; i < NSLOT; i++)
		if (slot[i].pin == p) reg[slot[i].st] |= to ? slot[i].rise : slot[i].fall;
	edge_irq();
	if (p == 0xB6) alex_request(to);
}

static const struct { int pin, level; const char *what; } inputs[] = {
	{ 0x9D, 0, "Alex sub-CPU ready, driven by alex_request() in sio.c" },
	{ 0x70, 0, "HDMI hot-plug detect: 1 makes the camera-on check (0x7D9B0F2F) refuse" },
	{ 0x13, 1, "AV-out cable detect, active low (camera-on check 0x7DA85788, \"ErrLeVideo\")" },
	/* the keys of scan group 1 (pins 0x7DBC13AC, key codes 0x7DBC1360),
	 * active low with pull-ups, all high on the camera at rest */
	{ 0x3D, 1, "shutter button, second stage (key 0x101, TRIG2)" },
	{ 0x0E, 1, "key 0x1215" }, { 0x17, 1, "key 0x120A" },
	{ 0x14, 0, "key 0x121C, the lens mount switch: 1 is a lens on the mount, set by EMU_LENS (lens.c)" },
	{ 0x18, 1, "key 0x1209" }, { 0x19, 1, "key 0x0B" }, { 0x1A, 1, "key 0x87, playback" },
	{ 0x1D, 1, "key 0x2302" },
};

static uint32_t gpio_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	uint32_t v = reg[off / 4];
	uint32_t w = reg[0x110 / 4];
	if (off == 0x104) return w ? (uint32_t)__builtin_clz(w) : 32;
	if (off == 0x108) return w ? (uint32_t)__builtin_ctz(w) : 32;
	int p = pin_at[off / 4];
	if (p >= 0) {
		int in = level[p] >= 0 ? level[p] : (int)(v & 1);
		v = (v & ~0x10u) | (uint32_t)in << 4;
	}
	return v;
}

static void gpio_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (getenv("EMU_GPIO_LOG") && (off < 0x13c || off >= 0x1400)) logmsg("gpio wr %03x = %x (pc %08x t=%.4f)\n", off, v, PC, emu_ns / 1e9);
	if (off >= 0xc4 && off <= 0xd8) { reg[off / 4] &= ~v; tim_irq(); return; }
	if (off >= 0x1400 && off < 0x1464) { reg[off / 4] &= ~v; edge_irq(); return; }
	int p = pin_at[off / 4], was = p >= 0 ? pin_in(p) : 0;
	reg[off / 4] = v;
	if (p >= 0) edge(p, was, pin_in(p));
	if (off >= 0x1464 && off < 0x14c8) edge_irq();
	if (off >= 0xf4 && off <= 0x100) irq_set(30 + (off - 0xf4) / 4, v & 1);
	if (off >= 0xdc && off <= 0xf0) tim_irq();
	if (off >= 0x10 && off < 0x10 + 12 * NTIM && (off - 0x10) % 12 == 0) {
		int k = (off - 0x10) / 12;
		uint64_t count = reg[(off + 4) / 4];
		tim_due[k] = (v & 1) ? emu_ns + count * 1000000000ull / 16384 + 1 : 0;
	}
}

void gpio_tick(void)
{
	for (int k = 0; k < NTIM; k++)
		if (tim_due[k] && emu_ns >= tim_due[k]) {
			tim_due[k] = 0;
			reg[(0x10 + 12 * k) / 4] = 0;
			if (k < 10) reg[0xc4 / 4] |= 1u << k;
			else reg[0xc8 / 4 + k - 10] |= 1;
			tim_irq();
		}
}

uint64_t gpio_next_event(void)
{
	uint64_t t = UINT64_MAX;
	for (int k = 0; k < NTIM; k++)
		if (tim_due[k] && tim_due[k] < t) t = tim_due[k];
	return t;
}

void gpio_set(int pin, int lv)
{
	if (pin < 0 || pin >= NPIN) return;
	int was = pin_in(pin);
	level[pin] = lv;
	edge(pin, was, pin_in(pin));
}

void gpio_init(void)
{
	memset(pin_at, 0xff, sizeof pin_at);
	memset(level, 0xff, sizeof level);
	memset(reg_of, 0xff, sizeof reg_of);
	for (int p = 0; p < NPIN; p++) {
		/* under EMU_BOOT nothing is in RAM yet: the loader reads block 00
		 * only once the run starts, so take the table from the image */
		uint32_t a = hle_boot() ? hle_image_rd(PIN_TABLE + 4 * p, 4)
		                        : mem_rd(PIN_TABLE + 4 * p, 4);
		if (a >= 0x9B800000 && a < 0x9B802000) pin_at[(a - 0x9B800000) / 4] = p, reg_of[p] = (a - 0x9B800000) / 4;
	}
	/* EMU_DUMP_PINS=1 with EMU_DUMP: the camera's own pins (SD_REGS.BIN,
	 * read in P with the rear monitor on, a lens mounted and a card in). A
	 * pad that reads 1 over an output latch of 0 is an input something
	 * outside holds high. Off by default: that camera had a lens on, and
	 * without EMU_LENS=1 nothing here answers for it. */
	static uint8_t snap[0x2000];
	if (getenv("EMU_DUMP_PINS") && hle_dump_record("SD_REGS.BIN", 0x9B800000, snap, sizeof snap)) {
		int n = 0;
		for (int p = 0; p < NPIN; p++) {
			if (reg_of[p] < 0) continue;
			uint32_t v;
			memcpy(&v, snap + 4 * reg_of[p], 4);
			if ((v & 0x11) == 0x10) level[p] = 1, n++;
		}
		logmsg("dump: %d input pins held high as on the camera\n", n);
	}
	for (size_t i = 0; i < sizeof inputs / sizeof *inputs; i++) level[inputs[i].pin] = inputs[i].level;
	if (lens_present()) level[0x14] = 1;
	/* EMU_PIN=pin=level[,…] (hex pin): force more input levels */
	for (const char *e = getenv("EMU_PIN"); e && *e;) {
		char *q;
		int p = (int)strtol(e, &q, 16);
		if (*q != '=') break;
		int lv = (int)strtol(q + 1, &q, 0);
		if (p >= 0 && p < NPIN) level[p] = lv;
		e = *q ? q + 1 : q;
	}
	/* the table is in a section c_start copies later, so read it from flash */
	for (int i = 0; i < NSLOT; i++) {
		uint32_t a = SLOTS + 0x20 * i;
		slot[i].pin = hle_image_rd(a, 1);
		slot[i].irq = hle_image_rd(a + 8, 4);
		slot[i].st = (hle_image_rd(a + 0x10, 4) - 0x9B800000) / 4;
		slot[i].en = (hle_image_rd(a + 0x14, 4) - 0x9B800000) / 4;
		slot[i].rise = hle_image_rd(a + 0x18, 4);
		slot[i].fall = hle_image_rd(a + 0x1c, 4);
	}
	mem_map_io(&(mmio_t){ "gpio", 0x9B800000, 0x2000, gpio_rd, gpio_wr, NULL });
}
