/* Image pipeline engines, modelled only as far as completion: each unit has
 * a status word (write 1 clears) and an interrupt enable word, read by its
 * handler as listed below. A write to any other register of the unit is
 * taken as a start, and ENG_LAT ns later every enabled status bit is set,
 * so the firmware sees the operation it waits for finish (with no image data
 * produced). EMU_ENG_LOG logs the starts and completions.
 *   IRQ  8/9/10   0x9B200000 + 0x800k  status +0x48 (+0x4C), enable +0x440
 *   IRQ 11-14     0x9B400000 + 0x800k  status +0x18, enable +0x414
 *   IRQ 15        0x9C500000           status +0x20, enable +0x424
 *   IRQ 16        0x9B100000           status +0x2C, enable +0x430
 *   IRQ 17        0x9B300000           status +0x0C, enable +0x408
 * (handlers 0x7DB151DF, 0x7DB152FF, 0x7DB153AE, 0x7DB477E0 …, 0x7DB4583F,
 * 0x7DB4BFD7, 0x7DB160E0)
 *   IRQ 87        0x9B500000           status +0x10, enable +0x0C
 * The last (driver 0x7D9DDA90-0x7D9DF3xx, handler 0x7D9DEA2E) takes each
 * live-view frame the take module has captured (0x7DAFEE3E hands it the
 * frame buffer). A write to +0x1C starts it, and its handler collects the done
 * bits of the job's outputs (0x10, 0x20, 0x40, 0x80, 0x1000) until exactly
 * those have come, then calls the job's completion; 0x2000-0x20000 are the
 * same outputs' errors and 0x40000 with 0x80000 make it reset the unit. The
 * model ends a job ENG_LAT after its start. The start bits say which outputs
 * run (0x60083288, 0x60082950 on the Mark II): 0-3 are the up to four slices
 * of output 0, 4-6 are outputs 1-3 and 7-10 the slices of output 4. The
 * enables don't: the Mark II sets those of outputs 2 and 3 for every job. */
#include "emu.h"

#define ENG_LAT 100000ull
typedef struct {
	uint32_t base, size, st, st2, en; int irq;
	uint32_t req, latch;	/* update request register, status bit it raises */
	uint32_t done;		/* status bit raised with it */
	uint32_t start;		/* start register of the unit of IRQ 87 (0: any write starts) */
	uint32_t r[0x200]; uint64_t due; int armed;
} eng_t;
static eng_t eng[] = {
	{ 0x9B200000, 0x800, 0x48, 0x4c, 0x440, 8, 0x1c, 1u << 10 },
	{ 0x9B200800, 0x800, 0x48, 0, 0x440, 9, 0x1c, 1u << 1 },
	{ 0x9B201000, 0x800, 0x48, 0, 0x440, 10, 0x1c, 1u << 1 },
	{ 0x9B400000, 0x800, 0x18, 0, 0x414, 11, 0x10, 1u << 0 },
	{ 0x9B400800, 0x800, 0x18, 0, 0x414, 12, 0x10, 1u << 0 },
	{ 0x9B401000, 0x800, 0x18, 0, 0x414, 13, 0x10, 1u << 10, 1u << 11 },
	{ 0x9B401800, 0x800, 0x18, 0, 0x414, 14, 0x10, 1u << 0 },
	{ 0x9C500000, 0x800, 0x20, 0, 0x424, 15 },
	{ 0x9B100000, 0x800, 0x2c, 0, 0x430, 16 },
	{ 0x9B300000, 0x800, 0x0c, 0, 0x408, 17, 0x2c, 1u << 16, 0x3c0400 },
	{ 0x9B500000, 0x800, 0x10, 0, 0x0c, 87, 0, 0, 0, 0x1c },
};
#define NENG (sizeof eng / sizeof *eng)

static void eng_irq(eng_t *e)
{
	irq_set(e->irq, (e->r[e->st / 4] & e->r[e->en / 4]) || (e->st2 && (e->r[e->st2 / 4] & e->r[(e->en + 4) / 4])));
}

/* Frame start (the front end's VD). The pre-process and 0x9B400000 units are
 * double-buffered: the firmware writes a register set at +0x000, raises the
 * unit's update request (+0x1C / +0x10) and withdraws it a few lines into
 * the next frame. At the frame start in between the unit takes the set over
 * (it reads back at +0x400, which is where the handlers read the interrupt
 * enables: +0x440 is +0x40) and raises its "latched" status bit: bit 10 of
 * the first pre-process unit's second status word (enable +0x44; 0x7DB152D2
 * makes the pending context current and marks the camera's request for that
 * frame, 0x7DB18B91), bit 1 for the other two, bit 0 for 0x9B400000 and
 * bit 10 for 0x9B401000. That last one is the focus evaluation unit, whose
 * handler (0x7DB47938) drops its current request at the latch, so bit 11
 * (values in, 0x7DB47330 hands them to the AF client of the camera settings)
 * has to come with it: the handler takes bit 11 first. 0x9B300000 (request
 * +0x2C, handler 0x7DB160E0) latches with bit 16 and has five such result
 * bits, 10 and 18-21, which the camera's request waits for the same way. */
void eng_frame(void)
{
	for (size_t i = 0; i < NENG; i++) {
		eng_t *e = &eng[i];
		if (!e->armed) continue;
		e->armed = 0;
		uint32_t st = e->r[e->st / 4], st2 = e->st2 ? e->r[e->st2 / 4] : 0;
		memcpy(&e->r[0x100], &e->r[0], 0x400);
		if (e->base == 0x9B400000) img_readout(e->r[0x208 / 4], e->r[0x20c / 4] >> 16 & 0xff);
		e->r[e->st / 4] = st;
		if (e->st2) e->r[e->st2 / 4] = st2 | e->latch;
		else e->r[e->st / 4] |= e->latch | e->done;
		if (getenv("EMU_ENG_LOG")) logmsg("eng irq %d latch (t=%.4f)\n", e->irq, emu_ns / 1e9);
		eng_irq(e);
	}
}

/* the memory map is 4 KiB pages, so one handler serves each page and picks
 * the unit (some are 0x800 apart) by address */
static eng_t *eng_at(uint32_t a, uint32_t *off)
{
	for (size_t i = 0; i < NENG; i++)
		if (a >= eng[i].base && a < eng[i].base + eng[i].size) {
			*off = a - eng[i].base;
			return &eng[i];
		}
	return NULL;
}

static uint32_t eng_rd(void *ctx, uint32_t off, int size)
{
	(void)size;
	eng_t *e = eng_at((uint32_t)(uintptr_t)ctx + off, &off);
	return e ? e->r[off / 4] : 0;
}

static void eng_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)size;
	eng_t *e = eng_at((uint32_t)(uintptr_t)ctx + off, &off);
	if (!e) return;
	if (getenv("EMU_ENG_WR")) logmsg("eng %08x wr %03x = %x (pc %08x t=%.4f)\n", e->base, off, v, PC, emu_ns / 1e9);
	if (off == e->st || (e->st2 && off == e->st2)) e->r[off / 4] &= ~v;
	else {
		e->r[off / 4] = v;
		if (e->latch) { if (off == e->req && (v & 1)) e->armed = 1; }
		else if (e->start ? off == e->start && v : off != e->en && !e->due) e->due = emu_ns + ENG_LAT;
	}
	eng_irq(e);
}

void eng_tick(void)
{
	for (size_t i = 0; i < NENG; i++) {
		eng_t *e = &eng[i];
		if (!e->due || emu_ns < e->due) continue;
		e->due = 0;
		uint32_t done = e->r[e->en / 4];
		if (e->start) {
			uint32_t st = e->r[e->start / 4];
			done = (st & 0xf ? 0x10 : 0) | (st & 0x70) << 1 | (st & 0x780 ? 0x1000 : 0);
			e->r[e->start / 4] = 0;
		}
		if (!done) continue;
		e->r[e->st / 4] |= done;
		if (getenv("EMU_ENG_LOG")) logmsg("eng irq %d done %x (t=%.4f)\n", e->irq, done, emu_ns / 1e9);
		eng_irq(e);
	}
}

uint64_t eng_next_event(void)
{
	uint64_t t = UINT64_MAX;
	for (size_t i = 0; i < NENG; i++)
		if (eng[i].due && eng[i].due < t) t = eng[i].due;
	return t;
}

void eng_init(void)
{
	for (size_t i = 0; i < NENG; i++) {
		uint32_t page = eng[i].base & ~0xfffu;
		mem_map_io(&(mmio_t){ "eng", page, 0x1000, eng_rd, eng_wr, (void *)(uintptr_t)page });
	}
}
