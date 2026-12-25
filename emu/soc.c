/* TruePic VII SoC: memory map and peripherals, filled in as the firmware
 * reaches them. Unknown MMIO is logged with the accessing PC. */
#include "emu.h"
#include "models.h"

uint8_t *dram;    /* 512 MiB, phys 0x20000000; cached at 0x6…, uncached at 0xA… */
uint8_t *onchip;  /* at 0x47000000; the boot ROM loads the first stage (0x7800 bytes) at +0x1000 */
#define ONCHIP_SIZE 0x10000u

/* Every core boots with SP = 0x47000FFC and copies the memcpy and memset
 * helpers to 0x47001000 for itself, so this RAM looks like each core's own.
 * On the Mark II it has to be: cpu1 and cpu2 start while cpu0 still has return
 * addresses there. The Mark I runs either way and keeps the one buffer. */
static uint8_t *onchip_of[NCPU];
void onchip_select(int cpu)
{
	static int now;
	if (!fw->onchip_percore || cpu == now) return;
	now = cpu;
	mem_map_ram(0x47000000, ONCHIP_SIZE, onchip_of[cpu], "onchip");
}
#define DRAM_SIZE 0x20000000u

uint32_t sysreg_rd(cpu_t *c, uint32_t off, int size)
{
	if (off == 0x50) return c->id;
	if (off == 0xa00) return c->irq_group * 4;
	if (off >= 0x900 && off < 0xa00 && !(off & 3)) {
		uint16_t v = c->sysreg[off / 2];
		return (v & ~0xf) | ((v >> 4) & (v >> 8) & 0xf);
	}
	uint32_t v = c->sysreg[off / 2];
	if (size == 4) v |= (uint32_t)c->sysreg[off / 2 + 1] << 16;
	else if (size == 1) v = (off & 1) ? v >> 8 : v & 0xff;
	return v;
}

void sysreg_wr(cpu_t *c, uint32_t off, uint32_t v, int size)
{
	if (off == 0x40 && (v & 8)) c->halted = 1; /* CPUM: halt until interrupt */
	/* 0x801C is the base the IVARn low halves are taken from; the core uses
	 * its top half.  The firmware writes it per core (CPU1's boot leaves
	 * 0x7D9C0050 there, the camera's own CPU0 reads 0x7D9A0000), so honour
	 * it rather than only the built-in table. */
	if (off == 0x1c && (v & 0xffff0000)) c->vbase = v & 0xffff0000;
	if (off >= 0x900 && off < 0xa00 && !(off & 3) && size != 1) {
		uint16_t *r = &c->sysreg[off / 2];
		uint16_t m = (v & 0xf) << 4;
		*r = (v & 0xff00) | (*r & 0xf0 & ~m) | (v & m);
		irq_eval(c); /* lines still pending re-assert their group */
		return;
	}
	if (size == 1) {
		uint16_t *r = &c->sysreg[off / 2];
		*r = (off & 1) ? (*r & 0xff) | (v & 0xff) << 8 : (*r & 0xff00) | (v & 0xff);
		return;
	}
	c->sysreg[off / 2] = v;
	if (size == 4) c->sysreg[off / 2 + 1] = v >> 16;
}

/* ---- unmodelled MMIO: behaves as plain registers, logs the first touch of
 * each address, and stops when one address is read over and over with no
 * write in between (the firmware is polling for hardware we don't model) ---- */
#define UNK_BITS 16
typedef struct { uint32_t addr; uint32_t val; uint32_t reads; uint8_t used; } unk_t;
static unk_t unk[1 << UNK_BITS];
int strict_poll = 1;

static unk_t *unk_find(uint32_t a)
{
	uint32_t i = (a * 2654435761u) >> (32 - UNK_BITS);
	while (unk[i].used && unk[i].addr != a) i = (i + 1) & ((1 << UNK_BITS) - 1);
	if (!unk[i].used) { unk[i].used = 1; unk[i].addr = a; unk[i].val = 0; unk[i].reads = 0; unk[i].used = 2; }
	return &unk[i];
}

/* Status bits of otherwise unmodelled blocks: on read, `clr` bits read 0
 * (busy flags the firmware waits on) and `set` bits read 1 (ready/done). */
static const struct { uint32_t addr, clr, set; const char *what; } quirks[] = {
	/* a core's data cache control, 0x400 apart: the Mark II's flush
	 * (0x6007F577) sets bit 4 and waits for it to clear */
	{ 0x98100000, 0x10, 0, "cache" }, { 0x98100400, 0x10, 0, "cache" }, { 0x98100800, 0x10, 0, "cache" },
};

/* EMU_IOTRACE=base,size: log every access to unmodelled MMIO in that range */
static uint32_t trace_lo, trace_hi;
static int iotrace(uint32_t a) { return a >= trace_lo && a < trace_hi; }

static uint32_t unk_rd(void *ctx, uint32_t off, int size)
{
	uint32_t a = (uint32_t)(uintptr_t)ctx + off;
	unk_t *u = unk_find(a & ~3u);
	if (iotrace(a)) logmsg("cpu%d pc=%08x io rd%d %08x -> %x\n", emu_cpu->id, PC, size * 8, a, u->val);
	for (size_t i = 0; i < sizeof quirks / sizeof *quirks; i++)
		if (quirks[i].addr == (a & ~3u)) u->val = (u->val & ~quirks[i].clr) | quirks[i].set;
	if (u->used == 2) { logmsg("cpu%d pc=%08x io rd%d %08x (first)\n", emu_cpu->id, PC, size * 8, a); u->used = 1; }
	if (++u->reads == 1000000 && strict_poll) {
		logmsg("cpu%d pc=%08x polling %08x (=%08x) with no model\n", emu_cpu->id, PC, a, u->val);
		emu_stop = 1;
	}
	uint32_t v = u->val >> (8 * (a & 3));
	return size == 4 ? v : size == 2 ? v & 0xffff : v & 0xff;
}

static void unk_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	uint32_t a = (uint32_t)(uintptr_t)ctx + off;
	unk_t *u = unk_find(a & ~3u);
	if (iotrace(a)) logmsg("cpu%d pc=%08x io wr%d %08x = %x\n", emu_cpu->id, PC, size * 8, a, v);
	if (u->used == 2) { logmsg("cpu%d pc=%08x io wr%d %08x = %x (first)\n", emu_cpu->id, PC, size * 8, a, v); u->used = 1; }
	u->reads = 0;
	uint32_t sh = 8 * (a & 3), m = size == 4 ? 0xffffffff : size == 2 ? 0xffff : 0xff;
	u->val = (u->val & ~(m << sh)) | ((v & m) << sh);
}

/* ---- DRAM controller at 0x99E00000 (two channels, 0x99E10000 the second) ----
 * Only the first stage's bring-up touches it (0x47001CDB): it writes the
 * timing words and then runs commands through +0x04, each time waiting for
 * bit 0 of +0x10 to drop (accepted) and come back (done). Nothing after the
 * boot loader reads it, so the registers are plain and the status word is
 * ready except for the one read after a command. */
static uint32_t ddr_reg[0x20000 / 4];
static int ddr_busy[2];

static uint32_t ddr_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	int ch = off >= 0x10000;
	if ((off & 0xffff) == 0x10) {
		if (!ddr_busy[ch]) return 0xffffffffu;
		ddr_busy[ch] = 0;
		return 0xfffffffeu;
	}
	return ddr_reg[off / 4];
}

static void ddr_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if ((off & 0xffff) == 0x04) ddr_busy[off >= 0x10000] = 1;
	ddr_reg[off / 4] = v;
}

static void map_unknown(uint32_t base, uint32_t size)
{
	mem_map_io(&(mmio_t){ "unknown", base, size, unk_rd, unk_wr, (void *)(uintptr_t)base });
}

/* ---- DMA engine at 0x9C100000 (bss clearing at boot) ----
 * 0x24 start, 0x28 descriptor FIFO (6 words), 0x2C completion mask,
 * 0x04 status (write 1 to clear). Descriptor word 3: [31:22] row length in
 * 64-byte units, [21:11] row words - 1, [10:0] rows - 1; word 2 is the
 * destination << 3. Command 0x510 fills with word 5. */
/* DMA command engine at 0x9C100000 (boot fill 0x7D9914DD, OSD driver
 * 0x7E6A55B2, IRQ 109 handler 0x7E6A5804). Commands are pushed into the
 * FIFO at +0x28 (+0x2C = 1 resets it) or sit in a list in memory (+0x20 = 1,
 * list address at +0x18, +0x38 its length); a command word whose low byte is 0xFF ends them.
 * +0x24 starts (1 = list, 2 = FIFO), +0x04 is status (bit 0 done, bit 1
 * error; write 1 clears), +0x08 bits 0-1 enable the interrupt for them.
 * Known commands: 0x510 fill {0x510, ?, dst << 3, (w-1) << 11 | (h-1), ?,
 * value}; others are logged once (EMU_DMAC_LOG logs every run). */
static struct { uint32_t fifo[256]; int n; uint32_t status; uint32_t regs[64]; } dmac;

static void dmac_irq(void)
{
	irq_set(109, (dmac.status & dmac.regs[0x08 / 4] & 3) != 0);
}

static uint32_t dmac_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	if (off == 0x04) return dmac.status;
	return dmac.regs[(off & 0xff) / 4];
}

/* 2D commands of the OSD driver (0x7E6A594C fill, 0x7E6A5D3D copy, 0x7E6A5A45
 * bitmap). Word 0: type in bits 0-7, log2 bits per pixel in 8-10, flags
 * 0x800-0x4000, destination address bits 29-30 in 29-30 and source address
 * bits 29-30 in 26-27. Addresses are physical, given as addr << 3 | bit
 * offset. A size word is (h - 1) | (w - 1) << 11 | (stride / 64) << 22,
 * stride in bytes at 8 bpp. Fill {w0, value, dst, size}; copy {w0, src,
 * src size, dst, dst size}; bitmap {w0, src, dst, stride / 64} plus a
 * 16-byte colour map with flag 0x1000, which the builder sets
 * for RLE images with flag 0x800; its source is a plain CPU address. */
static uint32_t dmac_addr(uint32_t w, uint32_t hi) { return hi | w >> 3; }

/* GUI image at CPU address src: descriptor {h-1:10, pad:2, w-1:10, type in
 * byte 3}, then run-length codes of colour and run-1. Type 3: 8-bit colour,
 * 2-bit run, six 10-bit codes per 64-bit word (bits 0-59). Type 2: 4-bit
 * colour, 4-bit run, one code per byte. Type 1: 2-bit colour, as a 4-bit
 * code per nibble (low nibble first), or with type bit 3 (the menu fonts,
 * 0x09) an 8-bit code with a 6-bit run. With a colour map (16 bytes) the
 * colour indexes it. Index 0 is transparent and not written. */
static void dmac_bitmap(uint32_t src, uint32_t dst, uint32_t stride, const uint8_t *map)
{
	uint32_t d = mem_rd(src, 4);
	uint32_t h = (d & 0x3ff) + 1, w = ((d >> 12) & 0x3ff) + 1, t = (d >> 24) & 0xf;
	uint32_t n = 0, a = src + 4;
	if (getenv("EMU_DMAC_LOG")) {
		logmsg("dmac 2d bitmap %08x -> %08x %ux%u type %x%s", src, dst, w, h, t, map ? " mapped" : "");
		for (int k = 0; map && k < 16; k++) logmsg(" %02x", map[k]);
		logmsg("\n");
	}
	while (n < w * h) {
		uint32_t cnt[6], col[6], k = 0;
		if ((t & 7) == 3) {
			uint64_t v = mem_rd(a, 4) | (uint64_t)mem_rd(a + 4, 4) << 32;
			a += 8;
			for (; k < 6; k++) { uint32_t cd = (v >> (10 * k)) & 0x3ff; col[k] = cd >> 2; cnt[k] = (cd & 3) + 1; }
		} else if (t == 1) {
			uint32_t b = mem_rd(a++, 1);
			col[0] = b >> 2 & 3; cnt[0] = (b & 3) + 1;
			col[1] = b >> 6; cnt[1] = (b >> 4 & 3) + 1;
			k = 2;
		} else {
			uint32_t b = mem_rd(a++, 1);
			if (t & 8) { col[0] = b >> 6; cnt[0] = (b & 63) + 1; }
			else { col[0] = b >> 4; cnt[0] = (b & 15) + 1; }
			k = 1;
		}
		for (uint32_t j = 0; j < k; j++) {
			uint32_t v = map ? map[col[j] & 15] : col[j];
			for (uint32_t r = 0; r < cnt[j] && n < w * h; r++, n++)
				if (v) mem_wr(dst + n / w * stride + n % w, v, 1);
		}
	}
}

static int dmac_2d(uint32_t c, uint32_t (*next)(void *, int), void *ctx)
{
	uint32_t type = c & 0xff, bpp = 1u << ((c >> 8) & 7);
	uint32_t dhi = c & 0x60000000, shi = (c & 0x0c000000) << 3;
	if (type == 0x10) {
		uint32_t v = next(ctx, 0), dst = dmac_addr(next(ctx, 0), dhi), sz = next(ctx, 0);
		uint32_t h = (sz & 0x7ff) + 1, w = ((sz >> 11) & 0x7ff) + 1, stride = (sz >> 22) * 64;
		if (getenv("EMU_DMAC_LOG")) logmsg("dmac 2d fill %08x %ux%u stride %u bpp %u = %x\n", dst, w, h, stride, bpp, v);
		if (bpp != 8) return 1;
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++) mem_wr(dst + y * stride + x, v, 1);
		return 1;
	}
	if (type == 0x20) {
		uint32_t src = dmac_addr(next(ctx, 0), shi), ssz = next(ctx, 0);
		uint32_t dst = dmac_addr(next(ctx, 0), dhi), dsz = next(ctx, 0);
		uint32_t h = (ssz & 0x7ff) + 1, w = ((ssz >> 11) & 0x7ff) + 1;
		uint32_t ss = (ssz >> 22) * 64, ds = (dsz >> 22) * 64;
		if (getenv("EMU_DMAC_LOG")) logmsg("dmac 2d copy %08x -> %08x %ux%u bpp %u\n", src, dst, w, h, bpp);
		if (bpp != 8) return 1;
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++) mem_wr(dst + y * ds + x, mem_rd(src + y * ss + x, 1), 1);
		return 1;
	}
	if (type == 0x30) {
		uint32_t src = next(ctx, 0), dst = dmac_addr(next(ctx, 0), dhi), stride = next(ctx, 0) * 64;
		uint8_t map[16];
		if (c & 0x1000)
			for (int k = 0; k < 4; k++) { uint32_t m = next(ctx, 0); for (int b = 0; b < 4; b++) map[4 * k + b] = m >> 8 * b; }
		if (bpp == 8) dmac_bitmap(src, dst, stride, c & 0x1000 ? map : NULL);
		return 1;
	}
	if (type == 0x40) { next(ctx, 0); return 1; }
	return 0;
}

/* run commands from `next`; returns 0 at the end marker */
static void dmac_exec(uint32_t (*next)(void *, int), void *ctx)
{
	for (int guard = 0; guard < 4096; guard++) {
		uint32_t c = next(ctx, 0);
		if ((c & 0xff) == 0xff) return;
		if (c == 0x510) {
			uint32_t d[6] = { c };
			for (int k = 1; k < 6; k++) d[k] = next(ctx, 0);
			uint32_t dst = d[2] >> 3, rows = (d[3] & 0x7ff) + 1, words = ((d[3] >> 11) & 0x7ff) + 1;
			if (getenv("EMU_DMAC_LOG")) logmsg("dmac fill %08x %ux%u = %08x\n", dst, words, rows, d[5]);
			/* DMA addresses are 29-bit DRAM offsets */
			for (uint32_t r = 0; r < rows * words; r++) mem_wr(0xA0000000 + ((dst + r * 4) & 0x1fffffff), d[5], 4);
			continue;
		}
		if (dmac_2d(c, next, ctx)) continue;
		static int said;
		if (said++ < 20) {
			logmsg("dmac: unknown command %08x:", c);
			for (int k = 0; k < 8; k++) logmsg(" %08x", next(ctx, 1));
			logmsg("\n");
		}
		return;
	}
}

static int fifo_pos;
static uint32_t fifo_next(void *ctx, int peek)
{
	(void)ctx;
	if (fifo_pos >= dmac.n) return 0xff;
	return peek ? dmac.fifo[fifo_pos++] : dmac.fifo[fifo_pos++];
}
static uint32_t list_next(void *ctx, int peek)
{
	(void)peek;
	uint32_t *a = ctx;
	uint32_t v = mem_rd(0xA0000000 + (*a & 0x1fffffff), 4);
	*a += 4;
	return v;
}

static void dmac_start(uint32_t mode)
{
	if (mode & 2) {
		if (getenv("EMU_DMAC_LIST")) {
			logmsg("dmac fifo (%d):", dmac.n);
			for (int k = 0; k < dmac.n; k++) logmsg(" %08x", dmac.fifo[k]);
			logmsg("\n");
		}
		fifo_pos = 0; dmac_exec(fifo_next, NULL); dmac.n = 0;
	}
	if (mode & 1) {
		uint32_t a = dmac.regs[0x18 / 4];
		if (getenv("EMU_DMAC_LIST")) {
			logmsg("dmac list %08x (%u):", a, dmac.regs[0x38 / 4]);
			for (uint32_t k = 0; k < 512; k++)
				logmsg(" %08x", mem_rd(0xA0000000 + ((a + 4 * k) & 0x1fffffff), 4));
			logmsg("\n");
		}
		dmac_exec(list_next, &a);
	}
	dmac.status |= 1;
	dmac_irq();
}

static void dmac_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (getenv("EMU_DMAC_LOG")) logmsg("dmac wr %02x = %x\n", off, v);
	switch (off) {
	case 0x04: dmac.status &= ~v; break;
	case 0x24: dmac.regs[off / 4] = v; dmac_start(v); break;
	case 0x28: if (dmac.n < 256) dmac.fifo[dmac.n++] = v; break;
	case 0x2c: if (v & 1) dmac.n = 0; break;
	default: dmac.regs[(off & 0xff) / 4] = v;
	}
	dmac_irq();
}

/* ---- system control at 0x98800000: plain registers, except that setting
 * bit 24 / 25 of +0xD8 releases CPU1 / CPU2 from reset at the boot address
 * c_start leaves in 0x98D00140 / 0x98D00144 ---- */
static uint32_t sysctl_reg[0x400];
uint32_t nand_lo_reg(uint32_t off);

static uint32_t sysctl_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	return sysctl_reg[off / 4];
}

static void sysctl_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	uint32_t old = sysctl_reg[off / 4];
	sysctl_reg[off / 4] = v;
	if (off == 0xd8) {
		if ((v & ~old) & (1u << 24)) cpu_start(1, nand_lo_reg(0x140));
		if ((v & ~old) & (1u << 25)) cpu_start(2, nand_lo_reg(0x144));
	}
}

/* ---- watchdog / reset controller at 0x98E00000 ----
 * +0xA4: writing the key 0x20041001 runs the command set up in +0x8C and
 * reads non-zero until it completes. 0x8A in +0x8C is the firmware's
 * "reset the system" (its fatal error paths spin after requesting it). */
/* Wake source: +0x00 bit 1 says the power controller woke the system and
 * +0x48 bit k names input k (0x7D9DB37F turns it into code k + 1, which
 * selects the power-on factor from 0x7DBC12D4: 0x0C, 0x100, 0x1506, 0x04,
 * 0x400); +0x58..+0x68 bit 31 are the same five inputs as held levels
 * (key_matrix_power, 0x7D9DB6AD). With no source the firmware returns to
 * standby. The factors are key codes, and the GUI turns them into its
 * wake-up issue (0x7DFEF8A7): 0x0C (input 0) is the power lever
 * (API_WUI_POWER_BUTTON), 0x1506 (input 2) the card door, 0x04 (input 3)
 * the OK button, 0x400 (input 4) USB power. Woken by OK the fast start
 * still brings up live view in P/A/S/M, but the GUI's own start (which
 * every other dial position takes) reads "battery inserted" and powers
 * off again, so the wake input here is the lever.
 * Held levels: the camera-on check (ErrLeBat 0x7D9B0EA2) wants bit 3 set
 * and bit 0 clear ("ErrLePwrState" otherwise) before it opens the display
 * and starts the camera; input 4 held means no USB power ("ErrLeVbus"
 * without it), input 2 held means no SD card (the media module reports SD
 * NOT_PRESENT instead of mounting a card that isn't modelled).
 * Input 1 (factor 0x100) is the shutter button's first stage, the key the
 * firmware calls TRIG1: its level set is "not pressed", and a half press
 * (console "!pwr -1") clears it. The second stage is GPIO pin 0x3D.
 * EMU_PWRKEY picks the wake input (default 0), EMU_PWRHELD the held mask
 * (default 0x1A: shutter and OK up, no USB power; and 0x04 with no card). */
static int pwrkey = -1, pwrheld;
static uint32_t wdt_reg[0x400];

/* A power input that changes level sets its bit in +0x50 (the handler
 * 0x7D9DB941 writes the bits back to clear them). IRQ 117 is high while a
 * set bit belongs to an input whose control word (+0x58 + 4k) has bit 24:
 * the running firmware sets that for input 1 alone (0x010000DD), the
 * shutter button's first stage. The key scanner reads the levels then. */
static void pwr_irq(void)
{
	int on = 0;
	for (int k = 0; k < 5; k++)
		if ((wdt_reg[0x50 / 4] >> k & 1) && (wdt_reg[0x58 / 4 + k] & 1u << 24)) on = 1;
	irq_set(117, on);
}

void soc_set_pwrheld(int mask)
{
	wdt_reg[0x50 / 4] |= (uint32_t)(mask ^ pwrheld) & 0x1f;
	pwrheld = mask;
	logmsg("power inputs held: %x\n", mask);
	pwr_irq();
}
int soc_get_pwrheld(void) { return pwrheld; }

static uint32_t wdt_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	if (off >= 0x58 && off <= 0x68 && (pwrheld >> (off - 0x58) / 4 & 1))
		return wdt_reg[off / 4] | 0x80000000u;
	if (off == 0x00 && pwrkey >= 0) return wdt_reg[0] | 2;
	if (off == 0x48 && pwrkey >= 0) return wdt_reg[0x48 / 4] | 1u << pwrkey;
	return wdt_reg[off / 4];
}

static void wdt_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (off == 0xa4) {
		if (v == 0x20041001 && wdt_reg[0x8c / 4] == 0x8a) {
			logmsg("cpu%d pc=%08x: firmware requested a system reset\n", emu_cpu->id, PC);
			emu_stop = 1;
		}
		return; /* commands complete at once; the register reads 0 */
	}
	if (getenv("EMU_PWR_LOG") && off != 0xa4) logmsg("pwr wr %02x = %x (pc %08x t=%.4f)\n", off, v, PC, emu_ns / 1e9);
	if (off == 0x50) { wdt_reg[off / 4] &= ~v; pwr_irq(); return; }
	wdt_reg[off / 4] = v;
	if (off >= 0x58 && off <= 0x68) pwr_irq();
}

void soc_init(void)
{
	pwrkey = getenv("EMU_PWRKEY") ? atoi(getenv("EMU_PWRKEY")) : 0;
	const char *t = getenv("EMU_IOTRACE");
	if (t) {
		uint32_t b = strtoul(t, (char **)&t, 0), n = *t == ',' ? strtoul(t + 1, NULL, 0) : 0x1000;
		trace_lo = b; trace_hi = b + n;
	}
	map_unknown(0x80000000, 0x20000000);
	map_unknown(0xC0000000, 0x40000000);
	mem_map_io(&(mmio_t){ "dmac", 0x9C100000, 0x1000, dmac_rd, dmac_wr, NULL });
	mem_map_io(&(mmio_t){ "ddr", 0x99E00000, 0x20000, ddr_rd, ddr_wr, NULL });
	sio_init();
	mem_map_ram(0x8FF00000, 0x10000, mem_alloc(0x10000), "scratch");
	mem_map_io(&(mmio_t){ "sysctl", 0x98800000, 0x1000, sysctl_rd, sysctl_wr, NULL });
	intc_init();
	adc_init();
	fe_init();
	mec_init();
	stb_init();
	img_init();
	lens_init();
	dcon_init();
	sd_init();
	/* input 2 held is "no card": the card-detect level follows EMU_SDIMG */
	pwrheld = getenv("EMU_PWRHELD") ? (int)strtol(getenv("EMU_PWRHELD"), NULL, 16)
	                                : sd_present() ? 0x1a : 0x1e;
	eng_init();
	ipu_init();
	mem_map_io(&(mmio_t){ "wdt", 0x98E00000, 0x1000, wdt_rd, wdt_wr, NULL });
	dram = mem_alloc(DRAM_SIZE);
	/* Block 00's address range (0x7D991020-0x7EB91000) holds noise at
	 * power-on: the boot loader fills only its start and c_start copies the
	 * sections, never the padding between them, so code placed there fails
	 * as it does on the camera. The rest of DRAM starts zeroed, which the
	 * firmware needs (a card error otherwise). EMU_GARBAGE=0 gives zeros
	 * everywhere, EMU_GARBAGE=all noise everywhere. */
	const char *g = getenv("EMU_GARBAGE");
	if (!g || strcmp(g, "0")) {
		uint32_t lo = (fw->code & 0x1fffffff), hi = (fw->code_end & 0x1fffffff), x = 0x2545F491;
		if (g && !strcmp(g, "all")) lo = 0, hi = DRAM_SIZE;
		for (uint32_t i = lo & ~3u; i < hi; i += 4) {
			x ^= x << 13; x ^= x >> 17; x ^= x << 5;
			memcpy(dram + i, &x, 4);
		}
	}
	mem_map_ram(0x60000000, DRAM_SIZE, dram, "dram");
	mem_map_ram(0xA0000000, DRAM_SIZE, dram, "dram-uc");
	mem_map_ram(0x20000000, DRAM_SIZE, dram, "dram-phys");
	/* the Mode bank at 0x7FFEA000 is read as a whole 0x20000 flash block,
	 * so RAM runs past 0x80000000 */
	mem_map_ram(0x80000000, 0x100000, mem_alloc(0x100000), "dram-tail");
	for (int i = 0; i < NCPU; i++) onchip_of[i] = mem_alloc(ONCHIP_SIZE);
	onchip = onchip_of[0];
	mem_map_ram(0x47000000, ONCHIP_SIZE, onchip, "onchip");
	for (int i = 0; i < NCPU; i++) {
		/* vector pages each core's IVAR low halves are linked against */
		cpus[i].id = i;
		cpus[i].irq_level = 7;
		cpus[i].vbase = fw->vbase[i];
	}
}

uint64_t soc_next_event(void)
{
	uint64_t t = timer_next_event(), a = adc_next_event(), c = sio_next_event(), g = gpio_next_event();
	if (a < t) t = a;
	if (c < t) t = c;
	if (g < t) t = g;
	if (dcon_next_event() < t) t = dcon_next_event();
	if (fe_next_event() < t) t = fe_next_event();
	if (mec_next_event() < t) t = mec_next_event();
	if (lens_next_event() < t) t = lens_next_event();
	if (eng_next_event() < t) t = eng_next_event();
	if (ipu_next_event() < t) t = ipu_next_event();
	if (img_next_event() < t) t = img_next_event();
	if (wlan_next_event() < t) t = wlan_next_event();
	if (ui_on && ui_next_event() < t) t = ui_next_event();
	return t == UINT64_MAX ? emu_ns + 1000000 : t;
}

/* 3 cores advance together; one instruction ≈ 5 ns (a ~200 MHz core) */
/* EMU_POKE=addr=val[@seconds][,…]: write a word into memory once virtual
 * time reaches the given point (default 0), e.g. a debug level the firmware
 * initialises during boot */
static struct { uint32_t addr, val; uint64_t at; int done; } poke[16];
static int npoke = -1;

static void poke_tick(void)
{
	if (npoke < 0) {
		npoke = 0;
		for (const char *s = getenv("EMU_POKE"); s && *s && npoke < 16;) {
			char *e;
			poke[npoke].addr = strtoul(s, &e, 16);
			poke[npoke].val = *e == '=' ? strtoul(e + 1, &e, 16) : 0;
			poke[npoke].at = *e == '@' ? (uint64_t)(strtod(e + 1, &e) * 1e9) : 0;
			npoke++;
			s = *e ? e + 1 : e;
		}
	}
	for (int i = 0; i < npoke; i++)
		if (!poke[i].done && emu_ns >= poke[i].at) {
			mem_wr(poke[i].addr, poke[i].val, 4);
			poke[i].done = 1;
		}
}

void soc_tick(uint64_t insns)
{
	/* Virtual time per instruction and core. At 5 ns (200 MHz) the camera
	 * driver misses its live-view frame deadlines after some seconds
	 * (cam 0A093000 00000597, final), sooner with a card to mount; the
	 * camera never does, and from 3 ns on neither does the model. */
	static int ns = -1;
	if (ns < 0) ns = getenv("EMU_NS_PER_INSN") ? atoi(getenv("EMU_NS_PER_INSN")) : 3;
	emu_ns += insns * ns;
	poke_tick();
	timer_tick();
	adc_tick();
	sio_tick();
	gpio_tick();
	dcon_tick();
	fe_tick();
	mec_tick();
	lens_tick();
	eng_tick();
	img_tick();
	ipu_tick();
	wlan_tick();
	if (ui_on) ui_tick();
}
