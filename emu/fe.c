/* Image sensor front end at 0x9B000000 (driver 0x7DB52xxx-0x7DB56xxx, IRQs 4-7).
 * Two status words, +0x04 and +0x60, are acknowledged by writing the bits
 * back. IRQ 4 / 5 / 6 / 7 is asserted while a status bit is set that is
 * also enabled in its masks: +0x08 / +0x0C / +0x10 / +0x14 for +0x04 and
 * +0x64 / +0x68 / +0x6C / +0x70 for +0x60 (handlers 0x7DB541B2 ...
 * 0x7DB55120). A command list at +0x600 (pairs of words) is started by
 * writing +0x3C8; the engine finishes at once and sets +0x04 bit 28, which
 * IRQ 7 dispatches to the callback the driver registered (0x606EF250).
 * Each status bit k goes to a static handler (0x7DBF5CF0) and a callback the
 * drivers register (0x606EF128). Bit 25 is the sensor's vertical sync (VD,
 * callback 0x7DB52031 runs the VD client list at 0x606EEE58): the model
 * raises it every FE_VD ns while it is enabled (+0x10, IRQ 6).
 * Frame-synchronous updates: writing 1 to a start register with its request
 * register set completes at the next VD with a status bit, whose static
 * handler clears the request: +0xE0/+0xE4 bit 24 (FE command 0x81,
 * 0x7DB53F40), +0xEC/+0xF0 bit 23, +0x468/+0x46C bit 31, and +0x2C8 bit 0
 * with +0x2C4 bit 4 at every VD while armed.
 * Line timers: +0x5A0 reads the line within the frame (frame length in lines
 * +0x13C & 0x7FFF, spread evenly over FE_VD); comparator k at +0x158 + 4k
 * (bit 16 arms, low 15 bits the line, 0x7DB53F62) sets status bit 13 + k when
 * the counter reaches it (IRQ 5; the FE driver's frame-count waits,
 * 0x7DB52185). The frame is +0xC4 & 0x7FFF lines + 1 once the timing
 * generator is set up. Frame positions: six more comparators at +0x140 + 4k
 * (same format) set status bit 7 + k every frame (IRQ 4), which runs the
 * one-shot callback lists of "kind" k (0x7DB51E99, lists at 0x606EEE60 +
 * 12 kind + 4 index, registered by 0x7DB5210A): kind 1 is the camera frame
 * sync's tick (0x7DB2AD35), which executes the queued camera settings.
 * +0x298 + 4k is taken to be the same for bits 19-22. */
#include "emu.h"

static uint32_t r[0x400];
#define FE_VD 16666667ull
#define VD (1u << 25)
static uint64_t vd_next = FE_VD, vd_last;
static uint64_t tim_due[6], pos_due[10];

static uint32_t fe_lines(void)
{
	uint32_t n = r[0xc4 / 4] & 0x7fff;
	if (n) return n + 1;
	n = r[0x13c / 4] & 0x7fff;
	return n ? n : 1;
}

static uint32_t fe_line(void)
{
	return (uint32_t)((emu_ns - vd_last) * fe_lines() / FE_VD) % fe_lines();
}

static void fe_irq(void)
{
	for (int k = 0; k < 4; k++)
		irq_set(4 + k, (r[1] & r[2 + k]) || (r[0x60 / 4] & r[0x64 / 4 + k]));
}

static uint32_t fe_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	if (off == 0x5a0) return fe_line();
	return r[off / 4];
}

static void fe_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (getenv("EMU_FE_LOG")) logmsg("fe wr %03x = %x (pc %08x t=%.4f)\n", off, v, PC, emu_ns / 1e9);
	switch (off) {
	case 0x04: case 0x60: r[off / 4] &= ~v; break;
	case 0x3c8: r[off / 4] = v; r[1] |= 1u << 28; break;
	case 0x158: case 0x15c: case 0x160: case 0x164: case 0x168: case 0x16c: {
		int k = (off - 0x158) / 4;
		r[off / 4] = v;
		tim_due[k] = 0;
		if (v & 0x10000) {
			uint32_t now = fe_line(), at = v & 0x7fff, d = at > now ? at - now : at + fe_lines() - now;
			tim_due[k] = emu_ns + (uint64_t)d * FE_VD / fe_lines();
		}
		break;
	}
	case 0x140: case 0x144: case 0x148: case 0x14c: case 0x150: case 0x154:
	case 0x298: case 0x29c: case 0x2a0: case 0x2a4: {
		int k = off < 0x200 ? (off - 0x140) / 4 : 6 + (off - 0x298) / 4;
		r[off / 4] = v;
		pos_due[k] = 0;
		if ((v & 0x10000) && (v & 0x7fff) < fe_lines()) {
			uint32_t now = fe_line(), at = v & 0x7fff, d = at > now ? at - now : at + fe_lines() - now;
			pos_due[k] = emu_ns + (uint64_t)d * FE_VD / fe_lines();
		}
		break;
	}
	default: r[off / 4] = v;
	}
	fe_irq();
}

void fe_dump(void)
{
	logmsg("fe: st04 %08x st60 %08x en04 %08x %08x %08x %08x en60 %08x %08x %08x %08x\n",
	       r[1], r[0x18], r[2], r[3], r[4], r[5], r[0x19], r[0x1a], r[0x1b], r[0x1c]);
}

static const struct { uint16_t start, req; uint8_t bit; } fsync[] = {
	{ 0xe0, 0xe4, 24 }, { 0xec, 0xf0, 23 }, { 0x468, 0x46c, 31 },
};

void fe_tick(void)
{
	for (int k = 0; k < 6; k++)
		if (tim_due[k] && emu_ns >= tim_due[k]) {
			tim_due[k] = 0;
			r[1] |= 1u << (13 + k);
			fe_irq();
		}
	for (int k = 0; k < 10; k++)
		if (pos_due[k] && emu_ns >= pos_due[k]) {
			pos_due[k] += FE_VD;
			r[1] |= 1u << (k < 6 ? 7 + k : 13 + k);
			fe_irq();
		}
	if (emu_ns < vd_next) return;
	vd_last = emu_ns;
	vd_next = emu_ns + FE_VD;
	for (size_t i = 0; i < sizeof fsync / sizeof *fsync; i++)
		if ((r[fsync[i].start / 4] & 1) && r[fsync[i].req / 4]) {
			r[fsync[i].start / 4] = 0;
			r[1] |= 1u << fsync[i].bit;
		}
	if ((r[0x2c8 / 4] & 1) && r[0x2c4 / 4]) r[1] |= 1u << 4;
	if (r[0x10 / 4] & VD) r[1] |= VD;
	fe_irq();
	eng_frame();
}

uint64_t fe_next_event(void)
{
	uint64_t t = vd_next;
	for (int k = 0; k < 6; k++)
		if (tim_due[k] && tim_due[k] < t) t = tim_due[k];
	for (int k = 0; k < 10; k++)
		if (pos_due[k] && pos_due[k] < t) t = pos_due[k];
	return t;
}

void fe_init(void)
{
	mem_map_io(&(mmio_t){ "fe", 0x9B000000, 0x1000, fe_rd, fe_wr, NULL });
}
