/* A lens on the mount (EMU_LENS=1): the far end of the body's lens link, the
 * MEC2 block at 0x9BB00000 (driver 0x7DAC122C-0x7DAC28DD, IRQ 3; the protocol
 * is notes/lens-protocol.md). Off by default: the mount switch then reads
 * "no lens" and the block is plain registers.
 *
 * It calls itself a 14-42mm EZ, but every answer is built from what the
 * body's parsers accept: the ID, the flags, the tables and everything marked
 * "guess" are made up, and nothing here says what a lens on a camera does.
 *
 * Block: a write of 1 to +0x34 sends the command word at +0x44 (type, code,
 * prm1, prm2) with +0x40 bytes of body from +0x54; +0x14 is 1 when a reply is
 * wanted and +0x1C its address. +0x08 is the interrupt status (write 1
 * clears), +0x0C the enables. The reply goes to +0x1C and +0x3C counts its
 * bytes; the body leaves the last byte of a 0xC_ or 0x8_ reply out, so those
 * end in a checksum. +0x30 = 7 is the connect probe, which only has to
 * finish without an error bit. +0x198 / +0x19C are two one-shot timers.
 *
 * Focus is one number, 0 to PULSE_MAX, that runs to its target at pulse_ns a
 * step; status bit 1 reads 1 meanwhile (0x7DDB0E84 waits for it to clear).
 * Movers: B_ A2-A4, and in live view the 60 80 / 60 81 / 60 00 command's
 * offset, absolute, scan, distance and stop modes. The body never sends a
 * Micro Four Thirds lens B_ A2-A4 for focusing (0x7DDAB7F8 picks 60 80), so
 * whether one obeys them while synchronised is unknown: this one does, and
 * with EMU_LENS=2 it answers them without moving. EMU_LENS_IGNORE=N does that
 * for the sum of 1 offset, 2 absolute, 4 B_ A2-A4, always; 8 leaves the pulse
 * count out of the status, 16 has 0 at the far end.
 * EMU_LENS_US=N is the time per pulse.
 * Console script: "!ring N" turns the focus ring by N, which moves the focus
 * only while the body has the lens in its MF mode; "!zoom N" sets the zoom
 * encoder (0-7). EMU_LENS_LOG=1 logs each command except status polls that
 * read as the last one did, =2 those too. */
#include "emu.h"

#define IRQ_LENS 3
#define ST_DONE 0x00100000u   /* transfer phase complete */
#define ST_DATA 0x01000000u   /* reply stored */

#define NZOOM 8               /* steps in the zoom tables */
#define PULSE_MAX 2000        /* guess: 0 near .. PULSE_MAX infinity */
static uint64_t pulse_ns = 50000;     /* guess: time per pulse */

static int strict, lens_log, ignore;
static uint32_t r[0x400];
static uint64_t due, poll_due[2];
static uint8_t out[0x2000];
static int nout;

/* the lens itself */
static uint16_t version = 0x130a;     /* protocol; the body wants bit 1 or 3 set and compares up to 0x1400 */
static uint32_t state = 0x8000;       /* bit 15 ready; the gate at 0x7DAB8093 drops moves without it */
static int pulse = 1000, zoom = 0, sync_on, act_mode;
static int from = 1000, target = 1000;     /* the move under way, or the last one */
static uint64_t move_t0;
static uint16_t aperture = 0x0400;

int lens_present(void)
{
	static int v = -1;
	if (v < 0) v = !getenv("EMU_LENS") ? 0 : atoi(getenv("EMU_LENS"));
	return v;
}

static void lens_irq(void)
{
	irq_set(IRQ_LENS, (r[0x08 / 4] & r[0x0c / 4]) != 0);
}

static void o8(int v) { if (nout < (int)sizeof out) out[nout++] = v; }
static void o16(int v) { o8(v); o8(v >> 8); }
static void o32(uint32_t v) { o16(v); o16(v >> 16); }
static void n16(int n, int v) { while (n--) o16(v); }
static void n8(int n, int v) { while (n--) o8(v); }

static void settle(void)
{
	uint64_t n = (emu_ns - move_t0) / pulse_ns, d = abs(target - from);
	pulse = n >= d ? target : target > from ? from + (int)n : from - (int)n;
	state = (state & ~2u) | (pulse != target ? 2 : 0);
}

static void move_to(int to, const char *why)
{
	settle();
	from = pulse;
	target = to < 0 ? 0 : to > PULSE_MAX ? PULSE_MAX : to;
	move_t0 = emu_ns;
	if (lens_log) logmsg("lens: focus %d -> %d, %s (t=%.6f)\n", from, target, why, emu_ns / 1e9);
	settle();
}

/* "!ring N" and "!zoom N" in a console script (sio.c) */
void lens_ring(int n)
{
	if (act_mode == 6) move_to(target + n, "ring");
	else if (lens_log) logmsg("lens: ring turned, not in MF mode\n");
}

void lens_zoom(int n)
{
	zoom = n < 0 ? 0 : n >= NZOOM ? NZOOM - 1 : n;
}

static uint8_t fc_enc(void) { return pulse * 15 / PULSE_MAX; }

/* object distance in 5 mm units, 0xFFFF infinity (guess: 1/distance is linear) */
static uint16_t distance(void)
{
	int p = ignore & 16 ? PULSE_MAX - pulse : pulse;
	return p >= PULSE_MAX ? 0xffff : 40u * PULSE_MAX / (PULSE_MAX - p);
}

/* C3 F0, parsed by 0x7DAAAB1E; the length has to come out as 0x7DAAB688 has it */
static void data_page(void)
{
	static const int fl[NZOOM] = { 14, 17, 20, 24, 28, 33, 38, 42 };
	const char *name = "OLYMPUS M.14-42mm F3.5-5.6 EZ";
	o32(0x00400000);                              /* ref: motor zoom, nothing else that asks for a page */
	o8(0); o8(0); o8(0x23); o8(0x10); o8(0); o8(0); /* id */
	for (int i = 0; i < 32; i++) o8(i < (int)strlen(name) ? name[i] : 0);
	o8(NZOOM); o8(NZOOM); o8(16); o8(4); o8(4); o8(3);
	o16(14); o16(42);
	for (int i = 0; i < 12; i++) o8("EMULATED0001"[i]);
	o16(0x1200);
	for (int i = 0; i < NZOOM; i++) o16(fl[i]);
	n16(NZOOM, 0x039c); n16(NZOOM, 0x0900);       /* av_official: open, closed, 1/256 AV */
	n16(NZOOM, 0x039c); n16(NZOOM, 0x0900);       /* av_effect */
	n16(NZOOM, 0x0010); n16(NZOOM, 0x0400); n16(NZOOM, 200);
	n8(0x41, 0xff); o8(0); n16(3, 0x100);
	n16(NZOOM, 1); n8(NZOOM, 1); n8(NZOOM, 1); n8(4, 1);
	n16(4 * 5 * 3 * 6, 0);
	n16(3 * 4 * 4, 0); n8(5 * 4 * 4, 0);
	o32(0);
	n16(4, 64); n16(4, 1); n16(4, 64); n16(3, 64);
	n8(4, 32); n8(4, 1); n8(4, 8);
	n16(9, 0x100); o16(0x400); o16(0x400); o8(4); o8(0); o16(0x42a);
}

/* C1 80 / C1 00, parsed by 0x7DAAC37D */
static void status_page(int n, int flags)
{
	o32(state);
	o8(zoom); o8(fc_enc()); o16(distance()); o16(aperture); o8(0); o8(0);
	if (flags & 2) n16(8, 0);
	o16(ignore & 8 ? 0x8000 : pulse);
	for (int i = 1; i < n; i++) o16(0x8000);
	if (flags & 8) { o16(0); o16(0); }
}

static void direct(int to, const char *why)
{
	if (ignore & 4) logmsg("lens: %s ignored\n", why);
	else if (strict && sync_on) logmsg("lens: %s ignored, live-view sync is on (EMU_LENS=2)\n", why);
	else move_to(to, why);
}

/* fills `out`; returns how long the lens is busy with the command */
static uint64_t command(int type, int code, int p1, int p2, const uint8_t *body, int len)
{
	int val = p1 | p2 << 8;
	settle();
	switch (type << 8 | code) {
	case 0xC0F6: case 0xC1F6: o16(version); o16(12000); break;
	case 0xC0F4: o16(0); o16(0); break;           /* no high-speed transfer */
	case 0xC0F9: case 0xC1F9:
		o8(0); o8(0); o8(0x23); o8(0x10); o8(0); o8(0);
		for (int i = 0; i < 12; i++) o8("EMULATED0001"[i]);
		o16(0x1200);
		break;
	case 0xC3F0: data_page(); break;
	case 0xC2F3: n8(NZOOM * 34, 0); break;
	case 0x81E4: n16(NZOOM, 0x100); break;
	case 0xC101: n16(32, 0); break;
	case 0xC1D0: for (int i = 0; i < NZOOM; i++) o8(i * 255 / (NZOOM - 1)); break;
	case 0xC12F: o8(5); o8(5); break;
	case 0xC180: case 0xC100: status_page(p1, p2); break;
	case 0xB188: sync_on = 1; o16(0); break;
	case 0xB189: sync_on = 0; o16(0); break;
	case 0xB0A2: case 0xB1A2: direct(val, "B_ A2"); break;
	case 0xB0A3: case 0xB1A3:              /* 5 mm units, the inverse of distance() */
		direct(val == 0xffff ? PULSE_MAX : val < 40 ? 0 : PULSE_MAX - 40 * PULSE_MAX / val, "B_ A3");
		break;
	case 0xB0A4: case 0xB1A4: direct(target + (int16_t)val, "B_ A4"); break;
	/* p1 focus mode, p2 aperture mode; body: exposure delay, aperture (2 bytes
	 * each), aperture speed, flags, then four bytes the focus mode defines
	 * (0x7DABA381) */
	case 0x6080: case 0x6081: case 0x6000: {
		int a = len >= 10 ? (int16_t)(body[6] | body[7] << 8) : 0, b = len >= 10 ? (int16_t)(body[8] | body[9] << 8) : 0;
		if (p2 != 0xfe && len >= 4) aperture = body[2] | body[3] << 8;
		if (p1 != 0xfe) act_mode = p1;
		if ((p1 == 2 && ignore & 1) || (p1 == 3 && ignore & 2)) logmsg("lens: SetActLv mode %d ignored\n", p1);
		else if (p1 == 2) move_to(target + b, "SetActLv offset");
		else if (p1 == 3 || p1 == 4) move_to(a, p1 == 3 ? "SetActLv absolute" : "SetActLv scan");
		else if (p1 == 5) move_to((uint16_t)a == 0xffff ? PULSE_MAX : (uint16_t)a < 40 ? 0 : PULSE_MAX - 40 * PULSE_MAX / (uint16_t)a, "SetActLv distance");
		else if (p1 == 0xff) move_to(pulse, "SetActLv stop");
		break;
	}
	default:
		if ((type & 0xf0) == 0xb0) o16(0);
		else if ((type & 0xf0) == 0xc0 || (type & 0xf0) == 0x80) {
			logmsg("lens: no reply modelled for %02x %02x %02x %02x\n", type, code, p1, p2);
			n8(64, 0);
		}
	}
	if ((type & 0xf0) == 0xb0 && !nout) o16(target);  /* guess: where it stops */
	/* guess: a direct command answers when the move is over, which is why the
	 * body allows B_ commands 3.5 s; a 60 command has no answer */
	return (type & 0xf0) == 0xb0 ? abs(target - pulse) * pulse_ns : 0;
}

static void go(void)
{
	uint32_t w = r[0x44 / 4];
	int type = w & 0xff, code = w >> 8 & 0xff, len = r[0x40 / 4] & 0xff;
	uint64_t t = 200000;
	nout = 0;
	if (r[0x30 / 4] == 7) {
		if (lens_log) logmsg("lens: probe (t=%.6f)\n", emu_ns / 1e9);
	} else {
		uint8_t body[132];
		if ((type & 0xf0) != 0x60 && type != 0xf0 && type != 0x90) len = 0;
		if (len > 129) len = 129;
		for (int i = 0; i < len; i++) body[i] = r[0x54 / 4 + i / 4] >> 8 * (i % 4);
		t += command(type, code, w >> 16 & 0xff, w >> 24, body, len);
		if (nout && ((type & 0xf0) == 0xc0 || (type & 0xf0) == 0x80)) {
			int sum = 0;
			for (int i = 0; i < nout; i++) sum += out[i];
			o8(sum);
		}
		static uint8_t last[64];
		int poll = type == 0xc1 && (code == 0x80 || code == 0x00), same = poll && nout <= 64 && !memcmp(last, out, nout);
		if (poll && nout <= 64) memcpy(last, out, nout);
		if (lens_log > same) {
			logmsg("lens: %02x %02x %02x %02x", type, code, w >> 16 & 0xff, w >> 24);
			if (len) logmsg(" body");
			for (int i = 0; i < len; i++) logmsg(" %02x", body[i]);
			if (nout) logmsg(" ->");
			for (int i = 0; i < nout && i < 40; i++) logmsg(" %02x", out[i]);
			logmsg("%s (mode %x, focus %d, t=%.6f)\n", nout > 40 ? " ..." : "", r[0x30 / 4], pulse, emu_ns / 1e9);
		}
	}
	due = emu_ns + t;
}

static uint32_t lens_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx;
	uint32_t v = r[off / 4] >> 8 * (off & 3);
	return size == 4 ? v : v & ((1u << 8 * size) - 1);
}

static void lens_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (off == 0x08) { r[off / 4] &= ~v; lens_irq(); return; }
	r[off / 4] = v;
	if (off == 0x0c) lens_irq();
	if (off == 0x34) { if (v & 1) go(); else due = 0; }
	if (off == 0x198 || off == 0x19c) {
		if (lens_log && v) logmsg("lens: timer %d = %x (t=%.6f)\n", off == 0x19c, v, emu_ns / 1e9);
		poll_due[off == 0x19c] = v & 1 ? emu_ns + (v >> 16) * 1000ull : 0;
	}
}

void lens_tick(void)
{
	if (due && emu_ns >= due) {
		due = 0;
		uint32_t st = ST_DONE;
		if (r[0x14 / 4]) {
			for (int i = 0; i < nout; i++) mem_wr(r[0x1c / 4] + i, out[i], 1);
			st |= ST_DATA;
		}
		for (int i = 0; i < nout && i < 0x80; i++) {
			uint32_t *w = &r[(0xd8 + i) / 4];
			*w = (*w & ~(0xffu << 8 * (i & 3))) | (uint32_t)out[i] << 8 * (i & 3);
		}
		r[0x3c / 4] = nout;
		r[0x34 / 4] = 0;
		r[0x08 / 4] |= st;
		lens_irq();
	}
	for (int k = 0; k < 2; k++)
		if (poll_due[k] && emu_ns >= poll_due[k]) {
			poll_due[k] = 0;
			r[0x08 / 4] |= 0x10u << k;
			lens_irq();
		}
}

uint64_t lens_next_event(void)
{
	uint64_t t = due ? due : UINT64_MAX;
	for (int k = 0; k < 2; k++)
		if (poll_due[k] && poll_due[k] < t) t = poll_due[k];
	return t;
}

void lens_init(void)
{
	if (!lens_present()) return;
	strict = lens_present() == 2;
	lens_log = getenv("EMU_LENS_LOG") ? atoi(getenv("EMU_LENS_LOG")) : 0;
	if (getenv("EMU_LENS_IGNORE")) ignore = atoi(getenv("EMU_LENS_IGNORE"));
	if (getenv("EMU_LENS_US")) pulse_ns = atoi(getenv("EMU_LENS_US")) * 1000ull;
	if (getenv("EMU_LENS_VER")) version = strtoul(getenv("EMU_LENS_VER"), NULL, 16);
	mem_map_io(&(mmio_t){ "lens", 0x9BB00000, 0x1000, lens_rd, lens_wr, NULL });
}
