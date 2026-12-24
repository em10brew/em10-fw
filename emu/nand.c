/* Denali NAND flash controller at 0x98D00000 + a Toshiba 2 Gbit chip.
 *
 * Register layout: Denali register offset R (as in Linux denali.h) lives at
 * 0x98D01000 + R/4. The indexed host window is 0x98D01800 (address) /
 * 0x98D01804 (data); address bits [27:26] pick MAP00 (page buffer), MAP01
 * (PIO page transfer), MAP10 (command plane: erase, 64-bit DMA setup),
 * MAP11 (raw cmd/addr/data cycles, low bits 0/1/2), [25:24] the bank.
 *
 * The chip image is a file of (2048 + 128)-byte raw pages, erased = 0xFF.
 * ECC is not modelled: reads never report errors. */
#include "emu.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

extern uint8_t *dram;

#define PAGE 2048
#define SPARE 128
#define RAW (PAGE + SPARE)
#define PPB 64
#define BLOCKS 2048
#define NPAGES (PPB * BLOCKS)

/* INTR_STATUS bits (Linux denali.h) */
#define INTR_ECC_DONE 0x0001
#define INTR_DMA_CMD_COMP 0x0004
#define INTR_PROGRAM_COMP 0x0080
#define INTR_ERASE_COMP 0x0100
#define INTR_INT_ACT 0x1000
#define INTR_RST_COMP 0x2000
#define INTR_PAGE_XFER_INC 0x8000

static struct {
	uint8_t *img;
	uint32_t reg[0x200];          /* 0x98D01000.. word registers */
	uint32_t lo[0x400];           /* 0x98D00000..0x98D00FFF */
	uint32_t intr[4];
	uint32_t win_addr;
	/* raw chip state (MAP11) */
	uint8_t cmd, addr[8];
	int naddr;
	uint8_t out[RAW];             /* bytes the chip will return on data cycles */
	int outlen, outpos;
	uint8_t buf[RAW];             /* controller page buffer (MAP00) */
	uint32_t pio_page, pio_pos, pio_end; /* MAP01 streaming: byte column, end */
	uint32_t access;              /* MAP10 0x41 spare / 0x42 main / 0x43 both */
	/* MAP10 64-bit DMA setup: 3 writes */
	int dma_stage;
	uint32_t dma_cmd, dma_page, dma_lo;
	int log;
} n;

static uint8_t *page_ptr(uint32_t page) { return n.img + (uint64_t)(page % NPAGES) * RAW; }

static uint8_t *dma_host(uint32_t a, uint32_t len)
{
	if ((a >= 0x60000000 && a < 0x80000000) || (a >= 0xA0000000 && a < 0xC0000000) || a < 0x20000000) {
		uint32_t off = a & 0x1fffffff;
		if (off + len <= 0x20000000) return dram + off;
	}
	logmsg("nand: DMA to unmapped %08x\n", a);
	return NULL;
}

static void chip_cmd(uint8_t c)
{
	n.cmd = c;
	switch (c) {
	case 0xff: n.naddr = 0; n.outlen = 0; break;                    /* reset */
	case 0x70: n.out[0] = 0xe0; n.outlen = 1; n.outpos = 0; break;    /* status: ready, not WP */
	case 0x90: case 0x00: case 0x80: case 0x60: n.naddr = 0; break;
	case 0x30: {                                                       /* read page */
		uint32_t page = n.addr[2] | n.addr[3] << 8 | n.addr[4] << 16, col = n.addr[0] | n.addr[1] << 8;
		memcpy(n.out, page_ptr(page), RAW);
		n.outlen = RAW; n.outpos = col < RAW ? col : 0;
		break;
	}
	case 0xd0: {                                                       /* erase */
		uint32_t page = (n.addr[0] | n.addr[1] << 8 | n.addr[2] << 16) & ~(PPB - 1);
		memset(page_ptr(page), 0xff, (size_t)RAW * PPB);
		break;
	}
	default:
		logmsg("nand: raw command %02x not modelled (pc=%08x)\n", c, PC);
	}
}

static void chip_addr(uint8_t a)
{
	if (n.naddr < 8) n.addr[n.naddr++] = a;
	if (n.cmd == 0x90 && n.naddr == 1) {
		static const uint8_t id[] = { 0x98, 0xda, 0x90, 0x15, 0x76 };
		memcpy(n.out, id, sizeof id);
		n.outlen = sizeof id; n.outpos = 0;
	}
}

static void dma_run(void)
{
	uint32_t page = n.dma_page & 0xffffff, cnt = n.dma_cmd & 0xff, write = n.dma_cmd & 0x100;
	uint8_t *h = dma_host(n.dma_lo, cnt * PAGE);
	if (n.log) logmsg("nand: DMA %s page %u x%u at %08x\n", write ? "write" : "read", page, cnt, n.dma_lo);
	if (h) {
		for (uint32_t i = 0; i < cnt; i++) {
			uint8_t *p = page_ptr(page + i);
			if (write) {
				for (int k = 0; k < PAGE; k++) p[k] &= h[i * PAGE + k];
			} else {
				memcpy(n.buf, p, RAW);
				memcpy(h + i * PAGE, p, PAGE);
			}
		}
	}
	n.intr[0] |= INTR_DMA_CMD_COMP | INTR_INT_ACT | INTR_PAGE_XFER_INC | (write ? INTR_PROGRAM_COMP : 0);
}

static void map10(uint32_t a, uint32_t v)
{
	uint32_t page = a & 0xffffff;
	if (n.dma_stage == 0 && (v & 0xffff0000) == 0x01400000 && (v & 0xfe00) == 0x2000) {
		n.dma_cmd = v; n.dma_page = page; n.dma_stage = 1;
		return;
	}
	if (n.dma_stage == 1) { n.dma_lo = v; n.dma_stage = 2; return; }
	if (n.dma_stage == 2) { n.dma_stage = 0; dma_run(); return; }
	switch (v) {
	case 0x01:                                                         /* erase block */
		memset(page_ptr(page & ~(PPB - 1)), 0xff, (size_t)RAW * PPB);
		n.intr[0] |= INTR_ERASE_COMP | INTR_INT_ACT;
		break;
	case 0x41: case 0x42: case 0x43:                                   /* spare / main / both access mode */
		n.access = v;
		n.pio_page = ~0u;
		break;
	default:
		logmsg("nand: MAP10 page %x cmd %x not modelled (pc=%08x)\n", page, v, PC);
	}
}

/* MAP01 transfers run from a column to an end set by the access mode:
 * spare mode uses +0x105C (column, e.g. 0x838) / +0x1060 (length, e.g.
 * 0x24) as the firmware programs them before the transfer (0x7D994BD7). */
static void pio_begin(uint32_t page)
{
	n.pio_page = page;
	if (n.access == 0x41) {
		n.pio_pos = n.reg[(0x105c - 0x1000) / 4] % RAW;
		n.pio_end = n.pio_pos + n.reg[(0x1060 - 0x1000) / 4];
		if (n.pio_end > RAW || n.pio_end == n.pio_pos) n.pio_end = RAW;
	} else {
		n.pio_pos = 0;
		n.pio_end = n.access == 0x43 ? RAW : PAGE;
	}
}

static void win_wr(uint32_t v)
{
	uint32_t a = n.win_addr;
	if (n.log > 1) logmsg("nand: win %08x <- %08x (pc %08x)\n", a, v, PC);
	switch (a >> 26 & 3) {
	case 0: memcpy(n.buf + (a & 0xffc) % RAW, &v, 4); break;
	case 1: {
		uint32_t page = a & 0xffffff;
		if (page != n.pio_page) pio_begin(page);
		uint8_t *p = page_ptr(page) + n.pio_pos;
		for (int i = 0; i < 4 && n.pio_pos + i < RAW; i++) p[i] &= v >> (8 * i); /* NAND programs 1 -> 0 */
		n.pio_pos += 4;
		if (n.pio_pos >= n.pio_end) {
			n.intr[0] |= INTR_PROGRAM_COMP | INTR_PAGE_XFER_INC | INTR_INT_ACT;
			n.pio_page = ~0u;
		}
		break;
	}
	case 2: map10(a, v); break;
	case 3:
		switch (a & 3) {
		case 0: chip_cmd(v); break;
		case 1: chip_addr(v); break;
		case 2: logmsg("nand: raw data write %02x\n", v); break;
		}
	}
}

static uint32_t win_rd(int size)
{
	uint32_t a = n.win_addr, v = 0;
	switch (a >> 26 & 3) {
	case 0: memcpy(&v, n.buf + (a & 0xffc) % RAW, 4); return v;
	case 1: {
		uint32_t page = a & 0xffffff;
		if (page != n.pio_page) { pio_begin(page); memcpy(n.buf, page_ptr(page), RAW); }
		if (n.pio_pos < RAW) memcpy(&v, n.buf + n.pio_pos, 4);
		n.pio_pos += 4;
		if (n.pio_pos >= n.pio_end) {
			n.intr[0] |= INTR_PAGE_XFER_INC | INTR_ECC_DONE | INTR_INT_ACT;
			n.pio_page = ~0u;
		}
		return v;
	}
	case 3:
		if ((a & 3) == 2) {
			for (int i = 0; i < size; i++)
				v |= (uint32_t)(n.outpos < n.outlen ? n.out[n.outpos++] : 0) << (8 * i);
			return v;
		}
	}
	return 0;
}

static uint32_t nand_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx;
	if (off == 0x1800) return n.win_addr;
	if (off == 0x1804) return win_rd(size);
	if (off >= 0x1104 && off < 0x1104 + 4 * 0x14 && (off - 0x1104) % 0x14 == 0)
		return n.intr[(off - 0x1104) / 0x14];
	if (off >= 0x1000 && off < 0x1800) return n.reg[(off - 0x1000) / 4];
	return n.lo[(off & 0xfff) / 4];
}

static void nand_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (off == 0x1800) { n.win_addr = v; return; }
	if (off == 0x1804) { win_wr(v); return; }
	if (n.log > 1) logmsg("nand: reg %04x <- %08x (pc %08x)\n", off, v, PC);
	if (off >= 0x1104 && off < 0x1104 + 4 * 0x14 && (off - 0x1104) % 0x14 == 0) {
		n.intr[(off - 0x1104) / 0x14] &= ~v;
		return;
	}
	if (off == 0x1000) { /* DEVICE_RESET: bank mask */
		for (int b = 0; b < 4; b++) if (v & (1 << b)) n.intr[b] |= INTR_RST_COMP;
	}
	/* The first stage's controller bring-up (0x7D971A2A) writes 0x19 then 0
	 * here, waits, and then expects INTR_RST_COMP without touching
	 * DEVICE_RESET, so this is the block's own reset: releasing it resets
	 * the chip as a DEVICE_RESET would. */
	if (off == 0x158 && !v)
		for (int b = 0; b < 4; b++) n.intr[b] |= INTR_RST_COMP;
	if (off >= 0x1000 && off < 0x1800) n.reg[(off - 0x1000) / 4] = v;
	else if (off < 0x1000) n.lo[off / 4] = v;
}

uint32_t nand_lo_reg(uint32_t off) { return n.lo[off / 4]; }

/* Fill data pages from a flash image. The boot volume is linear — 512-byte
 * logical sectors, four to a 2048-byte page — so the first stage's own DMA
 * loader (0x47001400) finds what the camera's does. Spare stays erased. */
void nand_program(uint32_t page, const uint8_t *data, uint32_t npages)
{
	for (uint32_t i = 0; i < npages; i++)
		memcpy(page_ptr(page + i), data + (size_t)i * PAGE, PAGE);
	logmsg("nand: %u data pages programmed from page %u\n", npages, page);
}

void nand_init(const char *path)
{
	size_t sz = (size_t)RAW * NPAGES;
	int fd = open(path, O_RDWR | O_CREAT, 0644);
	struct stat st;
	if (fd < 0 || fstat(fd, &st)) { perror(path); exit(1); }
	int fresh = st.st_size != (off_t)sz;
	if (fresh && ftruncate(fd, sz)) { perror("ftruncate"); exit(1); }
	n.img = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (n.img == MAP_FAILED) { perror("mmap nand"); exit(1); }
	if (fresh) memset(n.img, 0xff, sz);
	n.intr[0] = INTR_RST_COMP; /* the boot ROM has already reset the chip */
	n.pio_page = ~0u;
	n.log = getenv("EMU_NAND_LOG") ? atoi(getenv("EMU_NAND_LOG")) : 0;
	mem_map_io(&(mmio_t){ "nand", 0x98D00000, 0x2000, nand_rd, nand_wr, NULL });
	logmsg("nand: %s (%s)\n", path, fresh ? "new, erased" : "existing");
}
