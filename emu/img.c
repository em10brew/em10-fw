/* Pictures through the still pipeline: the sensor read-out, the image
 * processor's Bayer jobs and the JPEG codec. The firmware sets every step up
 * itself; what a step computes is done here.
 *
 * The sensor: EMU_RAW=file is a raw frame in the camera's own layout, format
 * 0x107: 4640 x 3472 photosites, RGGB, 12 bits, ten to 16 bytes (five triplets
 * lo8 | hi4,lo4 | hi8 and a pad byte), 7424 bytes to a row, 25776128 in all
 * (tools/rawframe.py makes one). The first read-out unit, 0x9B400000, writes a
 * frame to the address in +0x208 with +0x20C bits 16-23 x 64 bytes to a row
 * (0x7DB47E0E). A full frame is 0x74 units; live view's smaller frames get no
 * data. After an exposure that opened the first curtain it is the file's
 * frame, otherwise (noise reduction's second exposure) a dark one at BLACK.
 *
 * The jobs, from the parameter input the firmware builds (hle.c, log_ipjob)
 * and run when the core that built one starts it:
 *  - 0x107 minus a second 0x107 at +0x54 into the one at +0x94: the dark
 *    frame's subtraction.
 *  - 0x107 to the outputs at +0x214, 0x38 bytes each {address, second address,
 *    u16 format, MemHw, width, height, OffsetH, OffsetV, codec settings}:
 *    developed to Y0 Cb Y1 Cr (0x302) or on into the codec (0x702).
 *  - 0x302 to the outputs at +0x114, laid out the same: the codec or a smaller
 *    copy (hle.c makes a copy that comes first, playback's).
 * Some inputs are built on the stack and hold leftovers past the first output,
 * so an output counts when the transfer unit has its address too (+0x9C9C.. of
 * the image processor, side B +0xA09C..) or it goes to the codec. Format 0x304 (a 320x240 copy for the face detector) is not made.
 *
 * What is the firmware's own in a developed picture: the crop and sizes, the
 * white balance gains (R B G G over 128) and the colour matrix (over 128), at
 * dev_gain and dev_matrix in models.c, the black level (0x10 before the gains,
 * quarter steps; BLACK while it is zero, as the optical black unit is not
 * modelled), the two chroma curves and the colour
 * key (YC stage registers), the quantiser tables, the rate control and the
 * file. What is a stand-in: the demosaic (bilinear, or a plain average when the
 * picture gets smaller), the sRGB curve in place of the camera's tone curve,
 * and WHITE. There is no sharpening, noise filter, lens correction, shading or
 * art filter. So the colours are not the camera's. */
#include "emu.h"
#include "models.h"

#include <jpeglib.h>

#define RAW_MEM 4640u
#define RAW_ROWS 3472u
#define RAW_PITCH (RAW_MEM / 10 * 16)
#define BLACK 256
#define WHITE 3600      /* above black */

static uint8_t *raw_file;
static int exposed;

/* the first curtain opened (mec.c) */
void img_exposed(void) { exposed = 1; }

static uint8_t *host(uint32_t a, uint64_t n)
{
	return a && n && n < (512u << 20) ? mem_host(a, n) : NULL;
}

/* A frame starts and read-out unit 0 has taken its registers over (eng.c). */
void img_readout(uint32_t dst, uint32_t units)
{
	if (units * 64 != RAW_PITCH || !raw_file) return;
	uint8_t *d = host(dst, RAW_PITCH * RAW_ROWS);
	if (!d) return;
	if (exposed) memcpy(d, raw_file, RAW_PITCH * RAW_ROWS);
	else {
		static const uint8_t two[3] = { BLACK & 0xff, BLACK >> 8 | (BLACK & 15) << 4, BLACK >> 4 };
		for (uint32_t g = 0; g < RAW_PITCH * RAW_ROWS; g += 16) {
			for (int t = 0; t < 5; t++) memcpy(d + g + 3 * t, two, 3);
			d[g + 15] = 0;
		}
	}
	logmsg("img: %s frame read out to %08x (t=%.4f)\n", exposed ? "raw" : "dark", dst, emu_ns / 1e9);
	exposed = 0;
}

/* n photosites from column x of a packed row */
static void unpack(const uint8_t *row, uint32_t x, uint32_t n, uint16_t *out)
{
	for (uint32_t i = 0; i < n; i++, x++) {
		const uint8_t *b = row + x / 10 * 16 + x % 10 / 2 * 3;
		out[i] = x & 1 ? b[1] >> 4 | b[2] << 4 : b[0] | (b[1] & 15) << 8;
	}
}

typedef struct {
	uint32_t addr, fmt, mem, w, h, aw, ah, x0, y0;
} src_t;

static src_t src_at(uint32_t p)
{
	src_t s = { mem_rd(p, 4), mem_rd(p + 8, 2), mem_rd(p + 10, 2), mem_rd(p + 12, 2), mem_rd(p + 14, 2),
	            mem_rd(p + 16, 2), mem_rd(p + 18, 2) };
	uint32_t cx = mem_rd(p + 24, 2), cy = mem_rd(p + 26, 2);
	s.x0 = cx > s.aw / 2 ? (cx - s.aw / 2) & ~1u : 0;
	s.y0 = cy > s.ah / 2 ? cy - s.ah / 2 : 0;
	return s;
}

/* light - dark + BLACK, photosite by photosite */
static void subtract(uint32_t par)
{
	src_t a = src_at(par + 0x14), b = src_at(par + 0x54);
	uint32_t dst = mem_rd(par + 0x94, 4), pitch = a.mem / 10 * 16;
	uint64_t n = (uint64_t)pitch * a.h;
	uint8_t *pa = host(a.addr, n), *pb = host(b.addr, n), *pd = host(dst, n);
	if (!pa || !pb || !pd || a.mem != b.mem) return;
	for (uint64_t i = 0; i + 15 < n; i += 16) {
		uint8_t o[16] = { 0 };
		for (int t = 0; t < 15; t += 3) {
			const uint8_t *x = pa + i + t, *y = pb + i + t;
			int v0 = (x[0] | (x[1] & 15) << 8) - (y[0] | (y[1] & 15) << 8) + BLACK;
			int v1 = (x[1] >> 4 | x[2] << 4) - (y[1] >> 4 | y[2] << 4) + BLACK;
			v0 = v0 < 0 ? 0 : v0 > 4095 ? 4095 : v0;
			v1 = v1 < 0 ? 0 : v1 > 4095 ? 4095 : v1;
			o[t] = v0; o[t + 1] = v0 >> 8 | (v1 & 15) << 4; o[t + 2] = v1 >> 4;
		}
		memcpy(pd + i, o, 16);
	}
	logmsg("img: %08x - %08x -> %08x\n", a.addr, b.addr, dst);
}

/* ---- developing ---- */
typedef struct { uint8_t curve[2][256]; uint32_t key[5]; int key_on; } yc_t;

/* The YC stage's registers: its image is at 0x1400 (side B 0x5400) + 0x2C.
 * Word 0 bit 1 switches the chroma curves off; words 0x29 and 0x3A start the
 * Cb and Cr curves: a slope << 16 below the first knot, then sixteen knots
 * x | y << 8 | slope << 16, slopes over 128. Words 0x4B-0x4F are the colour
 * key (notes/plugins.md). */
static void yc_regs(const uint32_t *w, yc_t *y)
{
	for (int k = 0; k < 2; k++) {
		const uint32_t *c = w + (k ? 0x3a : 0x29);
		for (int i = 0; i < 256; i++) {
			int x = 0, v = 0, s = c[0] >> 16 & 0xff;
			for (int j = 1; j < 17 && (int)(c[j] & 0xff) <= i; j++)
				x = c[j] & 0xff, v = c[j] >> 8 & 0xff, s = c[j] >> 16 & 0xff;
			v += (i - x) * s / 128;
			y->curve[k][i] = w[0] & 2 ? i : v > 255 ? 255 : v;
		}
	}
	memcpy(y->key, w + 0x4b, sizeof y->key);
	y->key_on = y->key[4] >> 2 & 1;
}

static inline int in_window(uint32_t w, int v) { return v >= (int)(w & 0xff) && v <= (int)(w >> 16 & 0xff); }

/* linear RGB, 0..65535, after the matrix, as a pair of pixels to Y0 Cb Y1 Cr */
static uint8_t gamma_lut[65536];

static void put_pair(uint8_t *o, const int *a, const int *b, const yc_t *yc)
{
	int y[2], cb = 0, cr = 0;
	const int *px[2] = { a, b };
	for (int i = 0; i < 2; i++) {
		int R = gamma_lut[px[i][0]], G = gamma_lut[px[i][1]], B = gamma_lut[px[i][2]];
		y[i] = (19595 * R + 38470 * G + 7471 * B + 32768) >> 16;
		cb += -11059 * R - 21709 * G + 32768 * B;
		cr += 32768 * R - 27439 * G - 5329 * B;
	}
	cb = 128 + ((cb + 65536) >> 17);
	cr = 128 + ((cr + 65536) >> 17);
	cb = yc->curve[0][cb < 0 ? 0 : cb > 255 ? 255 : cb];
	cr = yc->curve[1][cr < 0 ? 0 : cr > 255 ? 255 : cr];
	if (yc->key_on) {
		int in = in_window(yc->key[0], (y[0] + y[1]) / 2) && in_window(yc->key[1], cb) && in_window(yc->key[2], cr);
		if (in != (int)(yc->key[4] >> 1 & 1)) {
			if (!(yc->key[4] & 1)) y[0] = y[1] = yc->key[3] & 0xff;
			cb = yc->key[3] >> 8 & 0xff;
			cr = yc->key[3] >> 16 & 0xff;
		}
	}
	o[0] = y[0]; o[1] = cb; o[2] = y[1]; o[3] = cr;
}

typedef struct { int black[4], gain[3], m[9]; yc_t yc; } devp_t;

static void dev_params(uint32_t par, const uint32_t *ycw, devp_t *d)
{
	for (int i = 0; i < 4; i++) {
		int b = mem_rd(par + fw->dev_gain - 0x10 + 2 * i, 2);
		d->black[i] = b ? b / 4 : BLACK;
	}
	d->gain[0] = mem_rd(par + fw->dev_gain, 2);
	d->gain[2] = mem_rd(par + fw->dev_gain + 2, 2);
	d->gain[1] = mem_rd(par + fw->dev_gain + 4, 2);
	for (int i = 0; i < 9; i++) d->m[i] = (int16_t)mem_rd(par + fw->dev_matrix + 2 * i, 2);
	yc_regs(ycw, &d->yc);
	if (gamma_lut[65535]) return;
	for (int i = 0; i < 65536; i++) {
		double v = i / 65535.0;
		gamma_lut[i] = 255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - 0.055) + 0.5;
	}
}

/* camera RGB above black (in photosite units x 16) to clipped linear sRGB */
static void colour(const devp_t *d, const int *c, int *o)
{
	int v[3];
	for (int i = 0; i < 3; i++) {
		int64_t x = (int64_t)(c[i] < 0 ? 0 : c[i]) * d->gain[i] * 65535 / (128 * 16 * WHITE);
		v[i] = x > 65535 ? 65535 : x;
	}
	for (int i = 0; i < 3; i++) {
		int64_t x = ((int64_t)d->m[3 * i] * v[0] + (int64_t)d->m[3 * i + 1] * v[1] + (int64_t)d->m[3 * i + 2] * v[2]) / 128;
		o[i] = x < 0 ? 0 : x > 65535 ? 65535 : x;
	}
}

/* a Bayer crop at ow x oh into Y0 Cb Y1 Cr rows of ow */
static uint8_t *develop(const src_t *s, uint32_t ow, uint32_t oh, const devp_t *d)
{
	uint32_t pitch = s->mem / 10 * 16;
	const uint8_t *raw = host(s->addr, (uint64_t)pitch * s->h);
	if (!raw || !s->aw || !s->ah || s->x0 + s->aw > s->mem || s->y0 + s->ah > s->h) return NULL;
	uint8_t *out = malloc((size_t)ow * oh * 2);
	int *line = malloc(sizeof(int) * 3 * ow);
	uint32_t n = s->aw + 2;         /* a column to spare on each side */
	uint16_t *rows = calloc(3 * n, 2);
	int64_t *sum = calloc(3 * ow, sizeof *sum);
	uint32_t *cnt = calloc(3 * ow, sizeof *cnt);
	int full = ow == s->aw && oh == s->ah;
	uint32_t lx = s->x0 ? 1 : 0;    /* whether that left column exists */
	for (uint32_t y = 0; y < oh; y++) {
		if (full) {
			uint32_t yy = s->y0 + y, up = yy ? yy - 1 : yy + 1, dn = yy + 1 < s->h ? yy + 1 : yy - 1;
			uint32_t want[3] = { up, yy, dn };
			for (int k = 0; k < 3; k++)
				unpack(raw + (size_t)want[k] * pitch, s->x0 - lx, s->aw + 1 + lx, rows + k * n + 1 - lx);
			const uint16_t *u = rows + 1, *m = rows + n + 1, *l = rows + 2 * n + 1;
			for (uint32_t x = 0; x < ow; x++) {
				int px = (s->x0 + x) & 1, py = yy & 1, xi = x;
				int h = m[xi - 1] + m[xi + 1], v = u[xi] + l[xi];
				int g = u[xi - 1] + u[xi + 1] + l[xi - 1] + l[xi + 1], c[3];
				if (px == py) {
					c[1] = 4 * (h + v);
					c[py ? 2 : 0] = 16 * m[xi];
					c[py ? 0 : 2] = 4 * g;
				} else {
					c[1] = 16 * m[xi];
					c[py ? 2 : 0] = 8 * h;
					c[py ? 0 : 2] = 8 * v;
				}
				c[0] -= 16 * d->black[0];
				c[1] -= 8 * (d->black[1] + d->black[2]);
				c[2] -= 16 * d->black[3];
				colour(d, c, line + 3 * x);
			}
		} else {
			uint32_t y0 = s->y0 + (uint64_t)y * s->ah / oh, y1 = s->y0 + (uint64_t)(y + 1) * s->ah / oh;
			if (y1 < y0 + 2) y1 = y0 + 2;
			memset(sum, 0, 3 * ow * sizeof *sum);
			memset(cnt, 0, 3 * ow * sizeof *cnt);
			for (uint32_t yy = y0; yy < y1 && yy < s->h; yy++) {
				unpack(raw + (size_t)yy * pitch, s->x0, s->aw, rows);
				for (uint32_t x = 0; x < s->aw; x++) {
					uint32_t o = (uint64_t)x * ow / s->aw, c = ((s->x0 + x) & 1) + (yy & 1);
					sum[3 * o + c] += rows[x] - d->black[2 * (yy & 1) + ((s->x0 + x) & 1)];
					cnt[3 * o + c]++;
				}
			}
			for (uint32_t x = 0; x < ow; x++) {
				int c[3];
				for (int k = 0; k < 3; k++) c[k] = cnt[3 * x + k] ? 16 * sum[3 * x + k] / cnt[3 * x + k] : 0;
				colour(d, c, line + 3 * x);
			}
		}
		for (uint32_t x = 0; x + 1 < ow; x += 2) put_pair(out + 2 * ((size_t)y * ow + x), line + 3 * x, line + 3 * x + 3, &d->yc);
	}
	free(line); free(rows); free(sum); free(cnt);
	return out;
}

/* ---- the JPEG codec at 0x99900000 (driver 0x7DE18A63, IRQ 97, handler
 * 0x7DDEDD70) ----
 * +0x1000 command (0x8000 set up, 0x20 only measure, 8 encode, 4 decode;
 * bit 0 starts), +0x1008 interrupt cause (1 done, 0x15.. errors), +0x1020 /
 * +0x1024 the coded size, low and high half, +0x1060 / +0x1064 width and
 * height, +0x1078 restart interval, +0x1C00 / +0x1C80 the two quantiser
 * tables, two steps to a word in the order they have in the file, +0 of the
 * block acknowledges. It puts a
 * whole JPEG after the firmware's 0xA400-byte EXIF header: SOI to SOS is 595
 * bytes, 589 with no restart interval, byte for byte the camera's layout. The
 * firmware reads the size and codes the picture again with other steps until
 * it is near its target. */
static uint32_t jr[0x800];
static uint64_t codec_due;

static const uint8_t zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

static uint8_t *put_table(uint8_t *p, int id, const JHUFF_TBL *t)
{
	int n = 0;
	*p++ = id;
	for (int i = 1; i <= 16; i++) n += *p++ = t->bits[i];
	memcpy(p, t->huffval, n);
	return p + n;
}

/* 4:2:2 picture (rows of w pixels) to a JPEG in memory; returns its size */
static uint32_t encode(const uint8_t *pix, uint32_t pitch, uint32_t w, uint32_t h, uint8_t **jpg)
{
	struct jpeg_compress_struct c;
	struct jpeg_error_mgr e;
	unsigned char *mem = NULL;
	unsigned long len = 0;
	c.err = jpeg_std_error(&e);
	jpeg_create_compress(&c);
	jpeg_mem_dest(&c, &mem, &len);
	c.image_width = w;
	c.image_height = h;
	c.input_components = 3;
	c.in_color_space = JCS_YCbCr;
	jpeg_set_defaults(&c);
	c.raw_data_in = TRUE;
	c.do_fancy_downsampling = FALSE;
	c.comp_info[0].h_samp_factor = 2;
	c.comp_info[0].v_samp_factor = 1;
	c.restart_interval = jr[0x1078 / 4] & 0xffff;
	uint8_t q[2][64];
	for (int t = 0; t < 2; t++) {
		unsigned int steps[64];
		for (int i = 0; i < 64; i++) {
			q[t][i] = jr[(0x1c00 + 0x80 * t) / 4 + i / 2] >> 8 * (i & 1);
			if (!q[t][i]) q[t][i] = 1;
			steps[zigzag[i]] = q[t][i];
		}
		jpeg_add_quant_table(&c, t, steps, 100, TRUE);
	}
	jpeg_start_compress(&c, TRUE);
	uint32_t bw = (w + 15) & ~15u;
	uint8_t *pl = malloc(8 * bw * 2);
	JSAMPROW yr[8], br[8], rr[8];
	JSAMPARRAY planes[3] = { yr, br, rr };
	for (int k = 0; k < 8; k++) yr[k] = pl + k * bw, br[k] = pl + 8 * bw + k * bw / 2, rr[k] = pl + 12 * bw + k * bw / 2;
	while (c.next_scanline < h) {
		for (uint32_t k = 0; k < 8; k++) {
			uint32_t y = c.next_scanline + k < h ? c.next_scanline + k : h - 1;
			const uint8_t *s = pix + (size_t)y * pitch;
			for (uint32_t x = 0; x < bw; x += 2) {
				const uint8_t *p = s + 2 * (x + 1 < w ? x : w - 2);
				yr[k][x] = p[0]; br[k][x / 2] = p[1]; yr[k][x + 1] = p[2]; rr[k][x / 2] = p[3];
			}
		}
		jpeg_write_raw_data(&c, planes, 8);
	}
	jpeg_finish_compress(&c);
	free(pl);
	/* libjpeg's own header out, the camera's in */
	uint32_t i = 2;
	while (mem[i + 1] != 0xda) i += 2 + (mem[i + 2] << 8 | mem[i + 3]);
	i += 2 + (mem[i + 2] << 8 | mem[i + 3]);
	uint8_t *o = malloc(len + 1024), *p = o;
	memcpy(p, "\xff\xd8\xff\xdb\0\x84", 6), p += 6;
	for (int t = 0; t < 2; t++) *p++ = t, memcpy(p, q[t], 64), p += 64;
	const uint8_t sof[] = { 0xff, 0xc0, 0, 17, 8, h >> 8, h, w >> 8, w, 3, 1, 0x21, 0, 2, 0x11, 1, 3, 0x11, 1 };
	memcpy(p, sof, sizeof sof), p += sizeof sof;
	memcpy(p, "\xff\xc4\x01\xa2", 4), p += 4;
	p = put_table(p, 0x00, c.dc_huff_tbl_ptrs[0]);
	p = put_table(p, 0x10, c.ac_huff_tbl_ptrs[0]);
	p = put_table(p, 0x01, c.dc_huff_tbl_ptrs[1]);
	p = put_table(p, 0x11, c.ac_huff_tbl_ptrs[1]);
	if (c.restart_interval) *p++ = 0xff, *p++ = 0xdd, *p++ = 0, *p++ = 4, *p++ = c.restart_interval >> 8, *p++ = c.restart_interval;
	memcpy(p, "\xff\xda\0\x0c\x03\1\0\2\x11\3\x11\0\x3f\0", 14), p += 14;
	memcpy(p, mem + i, len - i), p += len - i;
	jpeg_destroy_compress(&c);
	free(mem);
	*jpg = o;
	return p - o;
}

static void codec_run(const uint8_t *pix, uint32_t pitch, uint32_t w, uint32_t h, uint32_t dst, uint64_t lat)
{
	uint32_t cmd = jr[0x1000 / 4];
	if (!(cmd & 1) || w < 16 || h < 8) return;
	uint8_t *j, *d;
	uint32_t n = encode(pix, pitch, w, h, &j);
	int measure = cmd >> 5 & 1;
	if (!measure && (d = host(dst, n))) memcpy(d, j, n);
	free(j);
	logmsg("img: JPEG %ux%u%s %08x, %u bytes, first steps %x (t=%.4f)\n", w, h, measure ? " measured for" : " to", dst, n,
	       jr[0x1c00 / 4], emu_ns / 1e9);
	jr[0x1020 / 4] = n & 0xffff;
	jr[0x1024 / 4] = n >> 16;
	codec_due = emu_ns + lat;
}

static uint32_t codec_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	return jr[off / 4];
}

static void codec_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (off == 0) { if (v & 1) irq_set(97, 0); return; }
	jr[off / 4] = v;
}

void img_tick(void)
{
	if (!codec_due || emu_ns < codec_due) return;
	codec_due = 0;
	jr[0x1000 / 4] &= ~1u;
	jr[0x1008 / 4] = 1;
	irq_set(97, 1);
}

uint64_t img_next_event(void) { return codec_due ? codec_due : UINT64_MAX; }

/* the codec fed from memory with no image job around it, as the forced
 * (e-Portrait) route codes its thumbnail: +0x258C the picture, +0x2590 its bytes
 * per row, +0x2704 where the JPEG goes. Returns 0 when the codec is set to
 * decode, which ipu.c does */
int img_codec(const uint32_t *ipu, uint64_t lat)
{
	if (!(jr[0x1000 / 4] & 8)) return 0;
	uint32_t w = jr[0x1060 / 4], h = jr[0x1064 / 4], pitch = ipu[0x2590 / 4];
	const uint8_t *pix = host(ipu[0x258c / 4], (uint64_t)pitch * h);
	if (pix && w <= 8192 && pitch >= 2 * w) codec_run(pix, pitch, w, h, ipu[0x2704 / 4], lat);
	return 1;
}

/* ---- jobs ---- */
static uint32_t job[NCPU];      /* the parameter input each core built last */

void img_job(int cpu, uint32_t par) { job[cpu] = par; }

/* the last full-size picture: the firmware codes the same one several times */
static struct { uint8_t *pix; uint64_t hash; uint32_t w, h; } last;

static uint64_t hash(uint64_t x, const void *p, size_t n)
{
	const uint64_t *w = p;
	for (n /= 8; n--; w++) x = (x ^ *w) * 0x9E3779B97F4A7C15u, x ^= x >> 29;
	return x;
}

/* whether the side's transfer unit writes to `a` */
static int unit_has(const uint32_t *ipu, int side, uint32_t a)
{
	for (uint32_t o = 0x9c; o < 0xd8; o += 4)
		if (ipu[((side ? 0xa000 : 0x9c00) + o) / 4] == a) return 1;
	return 0;
}

static void store(const uint8_t *pix, uint32_t w, uint32_t h, uint32_t o)
{
	uint32_t dst = mem_rd(o, 4), mem = mem_rd(o + 10, 2), ox = mem_rd(o + 16, 2), oy = mem_rd(o + 18, 2);
	uint8_t *to = host(dst, 2ull * mem * (oy + h));
	for (uint32_t y = 0; to && y < h; y++) memcpy(to + 2 * ((size_t)(oy + y) * mem + ox), pix + 2 * (size_t)y * w, 2 * w);
}

/* the output's size if it is one this job makes, else 0 */
static uint32_t output(uint32_t o, const uint32_t *ipu, int side, uint32_t *w, uint32_t *h)
{
	uint32_t fmt = mem_rd(o + 8, 2);
	*w = mem_rd(o + 12, 2);
	*h = mem_rd(o + 14, 2);
	if ((fmt != 0x302 && fmt != 0x702) || !*w || !*h || *w > 8192 || *h > 8192) return 0;
	if ((uint32_t)mem_rd(o + 10, 2) < *w + mem_rd(o + 16, 2)) return 0;
	return fmt == 0x702 || unit_has(ipu, side, mem_rd(o, 4)) ? fmt : 0;
}

static void bayer_job(uint32_t par, const uint32_t *ipu, int side, uint64_t lat)
{
	src_t s = src_at(par + 0x14);
	devp_t d;
	memset(&d, 0, sizeof d);
	dev_params(par, ipu + (side ? 0x542c : 0x142c) / 4, &d);
	for (uint32_t o = par + 0x214; o < par + 0x214 + 3 * 0x38; o += 0x38) {
		uint32_t w, h, dst = mem_rd(o, 4), fmt = output(o, ipu, side, &w, &h);
		if (!fmt) continue;
		const uint8_t *raw = host(s.addr, (uint64_t)s.mem / 10 * 16 * s.h);
		if (!raw) return;
		uint64_t k = hash(hash(hash(w << 16 | h, &s, sizeof s), &d, sizeof d), raw, (size_t)s.mem / 10 * 16 * s.h);
		uint8_t *pix = last.pix;
		if (!pix || last.hash != k) {
			pix = develop(&s, w, h, &d);
			if (!pix) return;
			if (w == s.aw) free(last.pix), last.pix = pix, last.hash = k;
		}
		if (fmt == 0x702) codec_run(pix, 2 * w, w, h, dst, lat);
		else {
			store(pix, w, h, o);
			logmsg("img: raw %ux%u at %08x developed to %ux%u at %08x\n", s.aw, s.ah, s.addr, w, h, dst);
		}
		if (pix != last.pix) free(pix);
	}
}

/* the crop of a 0x302 picture at w x h, by averaging */
static uint8_t *shrink(const src_t *sp, const uint8_t *src, uint32_t w, uint32_t h)
{
	src_t s = *sp;
	uint8_t *pix = malloc((size_t)w * h * 2);
	for (uint32_t y = 0; y < h; y++) {
		uint32_t y0 = (uint64_t)y * s.ah / h, y1 = (uint64_t)(y + 1) * s.ah / h;
		if (y1 <= y0) y1 = y0 + 1;
		for (uint32_t x = 0; x + 1 < w; x += 2) {
			/* a pair of output pixels is the mean of the pairs under it */
			uint32_t x0 = (uint64_t)x * s.aw / w / 2, x1 = (uint64_t)(x + 2) * s.aw / w / 2, a[4] = { 0 }, m = 0;
			uint32_t mid;
			if (x1 <= x0) x1 = x0 + 1;
			mid = (x0 + x1) / 2;
			uint32_t n0 = 0, n1 = 0;
			for (uint32_t yy = y0; yy < y1; yy++) {
				const uint8_t *p = src + 2 * ((size_t)(s.y0 + yy) * s.mem + s.x0);
				for (uint32_t i = x0; i < x1; i++) {
					const uint8_t *q = p + 4 * i;
					a[1] += q[1]; a[3] += q[3]; m++;
					if (x1 - x0 == 1) a[0] += q[0], n0++, a[2] += q[2], n1++;
					else if (i < mid) a[0] += q[0] + q[2], n0 += 2;
					else a[2] += q[0] + q[2], n1 += 2;
				}
			}
			uint8_t *t = pix + 2 * ((size_t)y * w + x);
			t[0] = (a[0] + n0 / 2) / n0; t[1] = (a[1] + m / 2) / m; t[2] = (a[2] + n1 / 2) / n1; t[3] = (a[3] + m / 2) / m;
		}
	}
	return pix;
}

static void ycc_job(uint32_t par, const uint32_t *ipu, int side, uint64_t lat)
{
	src_t s = src_at(par + 0x14);
	const uint8_t *src = host(s.addr, 2ull * s.mem * s.h);
	if (!src || !s.aw || !s.ah || s.x0 + s.aw > s.mem || s.y0 + s.ah > s.h) return;
	for (uint32_t o = par + 0x114; o < par + 0x114 + 2 * 0x38; o += 0x38) {
		uint32_t w, h, fmt = output(o, ipu, side, &w, &h);
		if (!fmt || (fmt == 0x302 && o == par + 0x114)) continue;
		uint8_t *pix = shrink(&s, src, w, h);
		if (fmt == 0x702) codec_run(pix, 2 * w, w, h, mem_rd(o, 4), lat);
		else store(pix, w, h, o);
		free(pix);
	}
}

/* the core `cpu` starts the job it built on that side of the image processor,
 * whose registers are at ipu; the codec reports after lat ns */
void img_start(int cpu, const uint32_t *ipu, int side, uint64_t lat)
{
	uint32_t par = job[cpu];
	job[cpu] = 0;
	if (!par) return;
	uint32_t fmt = mem_rd(par + 0x1c, 2);
	if (fmt == 0x107 && mem_rd(par + 0x5c, 2) == 0x107 && mem_rd(par + 0x9c, 2) == 0x107) subtract(par);
	else if (fmt == 0x107) bayer_job(par, ipu, side, lat);
	else if (fmt == 0x302) ycc_job(par, ipu, side, lat);
}

void img_init(void)
{
	const char *p = getenv("EMU_RAW");
	mem_map_io(&(mmio_t){ "jpeg", 0x99900000, 0x2000, codec_rd, codec_wr, NULL });
	if (!p) return;
	FILE *f = fopen(p, "rb");
	if (!f) { perror(p); exit(1); }
	raw_file = malloc(RAW_PITCH * RAW_ROWS);
	if (fread(raw_file, 1, RAW_PITCH * RAW_ROWS, f) != RAW_PITCH * RAW_ROWS || fgetc(f) != EOF) {
		fprintf(stderr, "%s: a raw frame is %u bytes (tools/rawframe.py)\n", p, RAW_PITCH * RAW_ROWS);
		exit(1);
	}
	fclose(f);
}
