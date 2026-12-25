/* Image processor at 0x9E000000 (the cpu2 image sequencer's driver,
 * 0x7DDE3xxx-0x7DDFxxxx, IRQs 98-105).
 *
 * Top level: four interrupt status words, +0x68 / +0x70 (low / high, side A)
 * and +0x6C / +0x74 (side B), acknowledged by writing the bits back. Each
 * interrupt line has a pair of enables for one side's low and high word
 * (handlers 0x7DDEDA1D ...): IRQ 98 +0x78/+0x7C, 99 +0x90/+0x94, 100
 * +0x98/+0x9C, 101 +0xA8/+0xAC, 103 +0xC8/+0xCC, 104 +0xD8/+0xDC on side A;
 * 102 +0xB8/+0xBC and 105 +0xE8/+0xEC on side B. +0x10..+0x1C start module
 * groups (the driver's unit table at 0x7DF0DC94 holds the masks).
 *
 * Two transfer units, +0x9C00 (side A) and +0xA000 (side B), do the
 * sequencer's buffer jobs: +0x20 enables and +0x24 holds the unit's status
 * (bit 0 done, bit 1 error), which shows as bit 8 of its side's high status
 * word. The driver starts one by writing the module masks, the enable for
 * bit 8 and 0x100 to +0x58 (A) / +0x5C (B) (0x7DDE6B52); the model finishes
 * it IPU_LAT ns later. EMU_IPU_LOG logs the register writes. */
#include "emu.h"

#include <setjmp.h>
#include <jpeglib.h>

#define IPU_SIZE 0x100000u
#define IPU_LAT 200000ull
static uint32_t *r;
static uint64_t due[2];
static uint32_t pend[2];        /* start bits of each side still running */
static uint32_t pend_lo[2];     /* and the low status bits they end with */

static const struct { int irq; uint32_t en, st; } lines[] = {
	{ 98, 0x78, 0x68 }, { 99, 0x90, 0x68 }, { 100, 0x98, 0x68 }, { 101, 0xa8, 0x68 },
	{ 102, 0xb8, 0x6c }, { 103, 0xc8, 0x68 }, { 104, 0xd8, 0x68 }, { 105, 0xe8, 0x6c },
};

/* JPEG decoder: the modules of group +0x1C = 0x100E00, started with bits
 * 20-21 of +0x58 (0x7DDE4EE4..) while the codec is not set to encode (img.c),
 * which the same group does. The stream comes in through the DMA
 * channel at +0x2700 (+0x2704 its address, +0x2710 its length, 0xFFFFFFFF
 * when the driver does not know it) and the picture leaves as Y0 Cb Y1 Cr
 * through the one at +0x2580 (+0x258C address, +0x2590 bytes per row,
 * +0x2598 bytes in all). Playback decodes a picture's 1920x1440 preview
 * this way. Decoded here with libjpeg; a picture of another size is fitted
 * to the output by nearest neighbour, which the hardware's scaler (+0x2540)
 * would do properly. */
struct jerr { struct jpeg_error_mgr pub; jmp_buf jb; };

static void jpeg_fail(j_common_ptr c)
{
	longjmp(((struct jerr *)c->err)->jb, 1);
}

static void jpeg_decode(void)
{
	uint32_t src = r[0x2704 / 4], dst = r[0x258c / 4], pitch = r[0x2590 / 4], total = r[0x2598 / 4];
	if (!src || !dst || pitch < 4 || total < pitch) return;
	uint32_t ow = pitch / 2, oh = total / pitch, max = 12u << 20;
	uint8_t *in = malloc(max), *out = mem_host(dst, total);
	/* no length to go by, and a file's first end marker is its thumbnail's:
	 * libjpeg gets a generous window and stops at the picture's own end */
	uint32_t n = max;
	mem_read_block(src, in, n);
	struct jpeg_decompress_struct d;
	struct jerr e;
	uint8_t *volatile pix = NULL;
	d.err = jpeg_std_error(&e.pub);
	e.pub.error_exit = jpeg_fail;
	if (setjmp(e.jb)) {
		logmsg("ipu: JPEG at %08x does not decode\n", src);
		jpeg_destroy_decompress(&d);
		free(pix);
		free(in);
		return;
	}
	jpeg_create_decompress(&d);
	jpeg_mem_src(&d, in, n);
	jpeg_read_header(&d, TRUE);
	d.out_color_space = JCS_YCbCr;
	jpeg_start_decompress(&d);
	uint32_t w = d.output_width, h = d.output_height;
	pix = malloc((size_t)w * h * 3);
	while (d.output_scanline < h) {
		JSAMPROW row = pix + (size_t)d.output_scanline * w * 3;
		jpeg_read_scanlines(&d, &row, 1);
	}
	jpeg_finish_decompress(&d);
	jpeg_destroy_decompress(&d);
	for (uint32_t y = 0; y < oh; y++) {
		const uint8_t *sr = pix + (size_t)(y * h / oh) * w * 3;
		for (uint32_t x = 0; x + 1 < ow; x += 2) {
			const uint8_t *a = sr + (size_t)(x * w / ow) * 3, *b = sr + (size_t)((x + 1) * w / ow) * 3;
			uint8_t q[4] = { a[0], (a[1] + b[1] + 1) / 2, b[0], (a[2] + b[2] + 1) / 2 };
			if (out) memcpy(out + (size_t)y * pitch + 2 * x, q, 4);
			else for (int k = 0; k < 4; k++) mem_wr(dst + y * pitch + 2 * x + k, q[k], 1);
		}
	}
	logmsg("ipu: JPEG %ux%u at %08x -> %ux%u at %08x\n", w, h, src, ow, oh, dst);
	free(pix);
	free(in);
}

/* Buffer fill of transfer unit A (0x7DDE6B52): +0x9C9C and +0x9CB0 both the
 * buffer, +0x9E68 its bytes, +0x9E64 = 2, +0x9E60 the level in 14 bits.
 * Seen for the display buffer before a picture goes into it (0x5C0, so
 * luma 0x17) and for an 8-bit luma buffer (0x2000, 0x80). Written as luma
 * and neutral chroma in turn, which is right for both. */
static void unit_fill(void)
{
	uint32_t a = r[0x9c9c / 4], n = r[0x9e68 / 4];
	if (!a || a != r[0x9cb0 / 4] || r[0x9e64 / 4] != 2 || !n || n > (32u << 20)) return;
	uint8_t *h = mem_host(a, n), y = (r[0x9e60 / 4] >> 6) & 0xff;
	if (!h) return;
	for (uint32_t i = 0; i < n; i++) h[i] = i & 1 ? 0x80 : y;
}

/* The low status word has a bit per module output. Which outputs a start has is
 * in the module masks, which are not decoded; the driver enables the ones it
 * waits for before the start (0x800 of side B for the live view's first job),
 * so those are the ones that end with it. */
static uint32_t low_enables(int side)
{
	uint32_t v = 0;
	for (size_t i = 0; i < sizeof lines / sizeof *lines; i++)
		if ((lines[i].st == 0x6c) == side) v |= r[lines[i].en / 4];
	return v;
}

static void ipu_irq(void)
{
	for (size_t i = 0; i < sizeof lines / sizeof *lines; i++) {
		uint32_t en = lines[i].en / 4, st = lines[i].st / 4;
		irq_set(lines[i].irq, (r[st] & r[en]) || (r[st + 2] & r[en + 1]));
	}
}

static uint32_t ipu_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	if (getenv("EMU_IPU_RLOG")) logmsg("ipu rd %05x = %x (cpu%d pc %08x t=%.4f)\n", off, r[off / 4], emu_cpu->id, PC, emu_ns / 1e9);
	return r[off / 4];
}

static void ipu_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (getenv("EMU_IPU_LOG") && (off < 0x10000 || off >= 0x20000))
		logmsg("ipu wr %05x = %x (cpu%d pc %08x t=%.4f)\n", off, v, emu_cpu->id, PC, emu_ns / 1e9);
	switch (off) {
	case 0x68: case 0x6c: case 0x70: case 0x74: r[off / 4] &= ~v; break;
	case 0x58: case 0x5c:
		if (v) {
			if (off == 0x58 && (v & 0x300000) && (r[0x1c / 4] & 0x100e00) == 0x100e00 && !img_codec(r, IPU_LAT / 2)) jpeg_decode();
			if (off == 0x58 && (v & 0x100)) unit_fill();
			img_start(emu_cpu->id, r, off == 0x5c, IPU_LAT / 2);
			pend[off == 0x5c] |= v;
			pend_lo[off == 0x5c] |= low_enables(off == 0x5c);
			due[off == 0x5c] = emu_ns + IPU_LAT;
		}
		break;
	case 0x9c24: case 0xa024: r[off / 4] &= ~v; break;
	default: r[off / 4] = v;
	}
	ipu_irq();
}

void ipu_tick(void)
{
	for (int u = 0; u < 2; u++) {
		if (!due[u] || emu_ns < due[u]) continue;
		due[u] = 0;
		/* a job in two passes: the first ends with low bit 11 and the
		 * unit's status bit 7, on which the handler (0x7DDEDAC3) starts
		 * the second */
		if (pend[u] & 0x100) r[(u ? 0xa024 : 0x9c24) / 4] |= pend_lo[u] & 0x800 ? 0x80 : 1;
		r[(u ? 0x74 : 0x70) / 4] |= pend[u];
		r[(u ? 0x6c : 0x68) / 4] |= pend_lo[u];
		if (getenv("EMU_IPU_LOG")) logmsg("ipu side %c done %x %x (t=%.4f)\n", "AB"[u], pend_lo[u], pend[u], emu_ns / 1e9);
		pend[u] = pend_lo[u] = 0;
		ipu_irq();
	}
}

uint64_t ipu_next_event(void)
{
	uint64_t t = UINT64_MAX;
	for (int u = 0; u < 2; u++)
		if (due[u] && due[u] < t) t = due[u];
	return t;
}

void ipu_init(void)
{
	r = calloc(IPU_SIZE / 4, 4);
	mem_map_io(&(mmio_t){ "ipu", 0x9E000000, IPU_SIZE, ipu_rd, ipu_wr, NULL });
}
