/* SD card slot: the SoC's TMIO-style SD host (core at 0x99002000, register
 * names from the driver's dump table at 0x7DF5C6D0) and its DMA front end
 * at 0x99000000, with an SD card backed by a raw image (EMU_SDIMG=file,
 * e.g. a FAT32 image from mkfs.fat). Driver 0x7DEACxxx-0x7DEB2xxx.
 *
 * Core registers are 16-bit at a 4-byte stride: CMD 0x000 (index | 0x40 app
 * command | 0x800 data | 0x1000 read | 0x2000 multi-block; response type
 * from the index), ARG0/ARG1, SECCNT 0x014, responses 0x018-0x034 (16 bits
 * each; R2 is bits 127:8 as TMIO stores it), INFO1 0x038 (bit 0 response
 * end, 2 access end, 3 removed, 4 inserted, 5 card present, 7 writable),
 * INFO2 0x03C (bit 6 command timeout, 8 read buffer ready, 9 write buffer
 * ready, 13 clock divider ready, 14 command busy), their masks at 0x040 /
 * 0x044 (1 = masked), SIZE 0x04C, data port 0x060 (PIO), IO_INFO1 0x06C
 * (SDIO, write 0 to clear), SOFT_RST 0x1C0, EXT_SDIO 0x1E8, EXT_CD 0x1F0. DMA: MODE 0x00 (1 card to memory), TRG 0x04, ENDCLR 0x10,
 * STATUS 0x14, START_ADR 0x18, CNT 0x1C, BLK 0x20.
 * Core register 0x004 picks the port: 0 the card slot, 1 the Wi-Fi chip
 * (wlan.c), whose card interrupt is EXT_SDIO bit 0, masked by bit 8.
 * IRQs: 82 DMA end, 83 card detect (cleared at 0x99000030), 84 core.
 * The card answers as an SDHC card on the legacy bus; UHS-II registers read
 * as plain registers, so the driver finds no UHS-II link. */
#include "emu.h"

#define DMA 0x99000000u
#define CORE 0x99002000u
static uint32_t dma[0x40], core[0x400];
static FILE *img;
static uint64_t img_blocks;           /* 512-byte blocks */
static int app, rca = 0x4567, state;  /* 0 idle 1 ready 2 ident 3 stby 4 tran */
static uint8_t xfer[512 * 64];        /* PIO buffer */
static uint32_t xfer_len, xfer_pos;
static struct { int active, write, multi, buf; uint32_t lba, blocks; } dx;  /* buf: data is xfer[] */
static int logon;
static int wl_read, wl_write;         /* a CMD53 data phase of the Wi-Fi chip is due */

#define INFO1 core[0x38 / 4]
#define INFO2 core[0x3c / 4]

static void sd_irq(void)
{
	int c = (INFO1 & ~core[0x40 / 4] & 0x31d) || (INFO2 & ~core[0x44 / 4] & 0x837f);
	if (wlan_irq()) core[0x1e8 / 4] |= 1;                  /* port 1's card interrupt, a level */
	c = c || (core[0x1e8 / 4] & ~(core[0x1e8 / 4] >> 8) & 7);
	irq_set(84, c);
	irq_set(82, (dma[0x14 / 4] & 1) != 0);
}

void sd_card_irq(void)
{
	sd_irq();
}

static void put_rsp32(uint32_t v)
{
	core[0x18 / 4] = v & 0xffff;
	core[0x1c / 4] = v >> 16;
}

/* 136-bit register (CID/CSD) as 16 bytes, MSB first; TMIO keeps bits 127:8 */
static void put_rsp128(const uint8_t b[16])
{
	uint8_t s[16] = { 0 };
	memcpy(s + 1, b, 15);                /* drop the CRC byte, shift right 8 */
	for (int i = 0; i < 8; i++) core[0x18 / 4 + i] = s[15 - 2 * i] | s[14 - 2 * i] << 8;
}

static uint32_t status_r1(void)
{
	return (uint32_t)state << 9 | 0x100 | (app ? 0x20 : 0);   /* READY_FOR_DATA */
}

static void csd(uint8_t b[16])
{
	/* CSD v2: C_SIZE = blocks / 1024 - 1 at bits 69:48 */
	uint32_t c = (uint32_t)(img_blocks / 1024) - 1;
	static const uint8_t t[16] = { 0x40, 0x0e, 0x00, 0x32, 0x5b, 0x59, 0x00, 0, 0, 0, 0x7f, 0x80, 0x0a, 0x40, 0x00, 0x01 };
	memcpy(b, t, 16);
	b[7] = c >> 16 & 0x3f; b[8] = c >> 8; b[9] = c;
}

static void cid(uint8_t b[16])
{
	static const uint8_t t[16] = { 0x03, 'S', 'D', 'E', 'M', 'U', '1', '0', 0x10, 0x12, 0x34, 0x56, 0x78, 0x01, 0x6a, 0x01 };
	memcpy(b, t, 16);
}

/* a short read (SCR, switch status, SD status) the driver takes by PIO or DMA */
static void pio_data(const void *p, uint32_t n)
{
	memcpy(xfer, p, n);
	xfer_len = n;
	xfer_pos = 0;
	dx.active = 1;
	dx.buf = 1;
	dx.write = 0;
}

/* a command on port 1, where the Wi-Fi chip (wlan.c) is */
static void wlan_command(int idx, uint32_t arg)
{
	uint32_t r;
	int k = wlan_cmd(idx, arg, &r);
	INFO2 &= ~0x407f;
	if (!k) { INFO2 |= 0x40; sd_irq(); return; }
	put_rsp32(r);
	INFO1 |= 1;
	wl_read = k == 2 && !(arg >> 31);
	wl_write = k == 2 && arg >> 31;
	if (k == 2) INFO2 |= wl_write ? 0x200 : 0x100;
	sd_irq();
}

static void wlan_dma(void)
{
	static uint8_t b[512 * 512];
	uint32_t a = dma[0x18 / 4], n = dma[0x1c / 4] * dma[0x20 / 4];
	if (n > sizeof b) n = sizeof b;
	INFO2 &= ~0x300u;
	if (wl_write) for (uint32_t i = 0; i < n; i++) b[i] = mem_rd(a + i, 1);
	wlan_data(b, n, wl_write);
	if (wl_read) for (uint32_t i = 0; i < n; i++) mem_wr(a + i, b[i], 1);
	wl_read = wl_write = 0;
	dma[0x14 / 4] |= 1;
	INFO1 |= 4;
	sd_irq();
}

static void command(uint32_t v)
{
	int idx = v & 0x3f, acmd = (v & 0x40) || app;
	uint32_t arg = core[0x08 / 4] | core[0x0c / 4] << 16;
	if (wlan_present() && (core[0x04 / 4] & 3) == 1) { wlan_command(idx, arg); return; }
	if (logon) logmsg("sd: %sCMD%d arg %08x (cmd reg %04x) t=%.4f\n", acmd ? "A" : "", idx, arg, v, emu_ns / 1e9);
	INFO2 &= ~0x407f;
	app = 0;
	if (!img) { INFO2 |= 0x40; sd_irq(); return; }
	int ok = 1;
	uint8_t r[16];
	if (acmd) switch (idx) {
	case 41: /* SD_SEND_OP_COND: ready, SDHC */
		put_rsp32(arg ? 0xc0ff8000 : 0x00ff8000);
		if (arg) state = 1;
		break;
	case 6: /* SET_BUS_WIDTH */
	case 42:
		put_rsp32(status_r1());
		break;
	case 51: { /* SEND_SCR: SD 3.0, 1+4 bit bus */
		static const uint8_t scr[8] = { 0x02, 0x35, 0x80, 0x03, 0, 0, 0, 0 };
		put_rsp32(status_r1());
		pio_data(scr, 8);
		break;
	}
	case 13: { /* SD_STATUS */
		uint8_t st[64] = { 0 };
		put_rsp32(status_r1());
		pio_data(st, 64);
		break;
	}
	case 23:
		put_rsp32(status_r1());
		break;
	default: ok = 0;
	} else switch (idx) {
	case 0: state = 0; break;
	case 8: put_rsp32(arg & 0xfff); break;                 /* SEND_IF_COND echo */
	case 55: app = 1; put_rsp32(status_r1() | 0x20); break;
	case 2: cid(r); put_rsp128(r); state = 2; break;
	case 3: put_rsp32((uint32_t)rca << 16 | 0x500); state = 3; break;
	case 9: csd(r); put_rsp128(r); break;
	case 10: cid(r); put_rsp128(r); break;
	case 7: state = (arg >> 16) == (uint32_t)rca ? 4 : 3; put_rsp32(status_r1()); break;
	case 13: put_rsp32(status_r1()); break;
	case 16: put_rsp32(status_r1()); break;
	case 12: dx.active = 0; put_rsp32(status_r1()); break;
	case 6: { /* SWITCH_FUNC: 64-byte status, high speed supported */
		uint8_t st[64] = { 0 };
		st[0] = 0; st[1] = 0x64; st[13] = 0x03; st[16] = (arg & 0x80000000) ? 1 : 0;
		put_rsp32(status_r1());
		pio_data(st, 64);
		break;
	}
	case 17: case 18: case 24: case 25:
		dx.active = 1;
		dx.buf = 0;
		dx.write = idx >= 24;
		dx.multi = idx == 18 || idx == 25;
		dx.lba = arg;
		dx.blocks = dx.multi ? core[0x14 / 4] : 1;
		put_rsp32(status_r1());
		break;
	default: ok = 0;
	}
	if (!ok) {
		if (logon) logmsg("sd: no answer to %sCMD%d\n", acmd ? "A" : "", idx);
		INFO2 |= 0x40;
	} else {
		INFO1 |= 1;
		/* data is ready (read) or wanted (write) once the response is in */
		if (dx.active) INFO2 |= dx.write ? 0x200 : 0x100;
	}
	sd_irq();
}

static void block_io(uint32_t lba, uint8_t *buf, int write)
{
	if (lba >= img_blocks) { memset(buf, 0, 512); return; }
	fseek(img, (long)lba * 512, SEEK_SET);
	if (write) fwrite(buf, 1, 512, img);
	else if (fread(buf, 1, 512, img) != 512) memset(buf, 0, 512);
}

/* DMATRG: move the pending block command's data between card and memory */
static void dma_run(void)
{
	uint32_t a = dma[0x18 / 4], n = dx.blocks ? dx.blocks : dma[0x1c / 4];
	if (logon) {
		if (dx.buf) logmsg("sd: dma %u-byte status at %08x\n", xfer_len, a);
		else logmsg("sd: dma %s lba %u x%u at %08x\n", dx.write ? "write" : "read", dx.lba, n, a);
	}
	uint8_t b[512];
	INFO2 &= ~0x300u;
	if (dx.active && dx.buf) {
		for (uint32_t k = 0; k < xfer_len; k++) mem_wr(a + k, xfer[k], 1);
		n = 0;
	}
	for (uint32_t i = 0; dx.active && i < n; i++) {
		if (dx.write) {
			for (int k = 0; k < 512; k++) b[k] = mem_rd(a + 512 * i + k, 1);
			block_io(dx.lba + i, b, 1);
		} else {
			block_io(dx.lba + i, b, 0);
			for (int k = 0; k < 512; k++) mem_wr(a + 512 * i + k, b[k], 1);
		}
	}
	if (dx.write) fflush(img);
	dx.active = 0;
	dma[0x14 / 4] |= 1;
	INFO1 |= 4;
	sd_irq();
}

static uint32_t dma_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	return dma[off / 4];
}

static void dma_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (logon > 1) logmsg("sd: dma wr %02x = %x (pc %08x)\n", off, v, PC);
	switch (off) {
	case 0x04:
		if (!(v & 1)) break;
		if (wl_read || wl_write) wlan_dma();
		else dma_run();
		break;
	case 0x10: if (v & 1) dma[0x14 / 4] &= ~1u; break;
	case 0x30: break;                                      /* card detect ack */
	default: dma[off / 4] = v;
	}
	sd_irq();
}

static uint32_t core_rd(void *ctx, uint32_t off, int size)
{
	(void)ctx; (void)size;
	uint32_t v;
	switch (off) {
	case 0x38: v = INFO1 | (img ? 0xa0 : 0); break;
	case 0x3c: v = INFO2 | 0x2000; break;
	case 0x60: /* PIO data port, 4 bytes per read */
		v = 0;
		for (int i = 0; i < 4 && xfer_pos < xfer_len; i++) v |= (uint32_t)xfer[xfer_pos++] << 8 * i;
		if (xfer_pos >= xfer_len && (INFO2 & 0x100)) { INFO2 &= ~0x100u; INFO1 |= 4; dx.active = 0; sd_irq(); }
		break;
	case 0x1f0: v = img ? 0x5 : 0x2; break;                /* EXT_CD: inserted */
	default: v = core[off / 4];
	}
	if (logon > 1) logmsg("sd: rd %03x -> %x (pc %08x)\n", off, v, PC);
	return v;
}

static void core_wr(void *ctx, uint32_t off, uint32_t v, int size)
{
	(void)ctx; (void)size;
	if (logon > 1) logmsg("sd: wr %03x = %x (pc %08x)\n", off, v, PC);
	switch (off) {
	case 0x00: command(v); return;
	case 0x38: INFO1 &= v; break;                          /* write 0 to clear */
	case 0x3c: INFO2 &= v | 0x2000; break;
	case 0x6c: core[off / 4] &= v; break;                  /* IO_INFO1: write 0 to clear */
	case 0x1e8:                                            /* EXT_SDIO: status 3:0 (write 0 */
		core[off / 4] = (core[off / 4] & v & 0xf) | (v & ~0xfu);   /* to clear), the rest plain */
		break;
	case 0x1c0: if (!(v & 1)) { INFO1 &= 0xa0; INFO2 = 0; } core[off / 4] = v; break;
	default: core[off / 4] = v;
	}
	sd_irq();
}

void sd_init(void)
{
	const char *e = getenv("EMU_SD_LOG");
	logon = e ? atoi(e) ? atoi(e) : 1 : 0;
	const char *p = getenv("EMU_SDIMG");
	if (p) {
		img = fopen(p, "r+b");
		if (!img) { perror(p); exit(1); }
		fseek(img, 0, SEEK_END);
		img_blocks = (uint64_t)ftell(img) / 512;
		logmsg("sd: card %s, %llu MiB\n", p, (unsigned long long)(img_blocks / 2048));
	}
	wlan_init();
	mem_map_io(&(mmio_t){ "sd-dma", DMA, 0x100, dma_rd, dma_wr, NULL });
	mem_map_io(&(mmio_t){ "sd", CORE, 0x1000, core_rd, core_wr, NULL });
}

int sd_present(void)
{
	return img != NULL;
}
