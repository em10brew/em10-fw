/* 4 KiB page table over the 32-bit address space: each page is either host
 * RAM (fast path) or an MMIO handler. 0x8000–0x8FFF is per-core. */
#include "emu.h"
#include <sys/mman.h>

#define NPAGES (1u << 20)
typedef struct { uint8_t *host; const mmio_t *io; } page_t;
static page_t pages[NPAGES];

uint8_t *mem_alloc(uint32_t size)
{
	/* +8 so an 8-byte instruction prefetch at the very end stays in bounds */
	void *p = mmap(NULL, (size_t)size + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (p == MAP_FAILED) { perror("mmap"); exit(1); }
	return p;
}

void mem_map_ram(uint32_t base, uint32_t size, uint8_t *host, const char *name)
{
	(void)name;
	for (uint64_t o = 0; o < size; o += 4096)
		pages[(base + o) >> 12] = (page_t){ host + o, NULL };
}

void mem_map_io(const mmio_t *io)
{
	mmio_t *c = malloc(sizeof *c);
	*c = *io;
	for (uint64_t o = 0; o < io->size; o += 4096)
		pages[(io->base + o) >> 12] = (page_t){ NULL, c };
}

uint8_t *mem_host(uint32_t a, uint32_t len)
{
	page_t *p = &pages[a >> 12];
	if (!p->host || (a & 0xfff) + len > 4096) {
		/* allow spans over contiguous host pages */
		if (!p->host) return NULL;
		for (uint32_t o = 4096 - (a & 0xfff); o < len; o += 4096) {
			page_t *q = &pages[(a + o) >> 12];
			if (q->host != p->host + ((a + o) & ~0xfffu) - (a & ~0xfffu)) return NULL;
		}
	}
	return p->host + (a & 0xfff);
}

static unsigned unmapped_logs;

static uint32_t slow_rd(uint32_t a, int size)
{
	if (a >= 0x8000 && a < 0x9000)
		return sysreg_rd(emu_cpu, a - 0x8000, size);
	page_t *p = &pages[a >> 12];
	if (p->io)
		return p->io->rd(p->io->ctx, a - p->io->base, size);
	if (p->host) { /* RAM access straddling a page */
		uint32_t v = 0;
		for (int i = 0; i < size; i++) v |= mem_rd(a + i, 1) << (8 * i);
		return v;
	}
	if (unmapped_logs++ < 200)
		logmsg("cpu%d pc=%08x unmapped rd%d %08x\n", emu_cpu->id, PC, size * 8, a);
	return 0;
}

static void slow_wr(uint32_t a, uint32_t v, int size)
{
	if (a >= 0x8000 && a < 0x9000) {
		sysreg_wr(emu_cpu, a - 0x8000, v, size);
		return;
	}
	page_t *p = &pages[a >> 12];
	if (p->io) {
		p->io->wr(p->io->ctx, a - p->io->base, v, size);
		return;
	}
	if (p->host) {
		for (int i = 0; i < size; i++) mem_wr(a + i, v >> (8 * i), 1);
		return;
	}
	if (unmapped_logs++ < 200)
		logmsg("cpu%d pc=%08x unmapped wr%d %08x = %x\n", emu_cpu->id, PC, size * 8, a, v);
}

/* EMU_RWATCH=addr[,len]: log every data read of that range (EMU_WWATCH for
 * writes), through any view of the same RAM */
static uint8_t *rw_lo, *rw_hi, *ww_lo, *ww_hi;

uint32_t mem_rd(uint32_t a, int size)
{
	page_t *p = &pages[a >> 12];
	if (p->host && (a & 0xfff) + size <= 4096) {
		uint8_t *h = p->host + (a & 0xfff);
		if (h < rw_hi && h + size > rw_lo && emu_cpu && (PC & ~3u) != (a & ~3u))
			logmsg("rwatch cpu%d pc %08x rd%d %08x t=%.4f\n", emu_cpu->id, PC, size * 8, a, emu_ns / 1e9);
		switch (size) {
		case 1: return *h;
		case 2: { uint16_t v; memcpy(&v, h, 2); return v; }
		default: { uint32_t v; memcpy(&v, h, 4); return v; }
		}
	}
	return slow_rd(a, size);
}

static void watch_range(const char *var, uint8_t **lo, uint8_t **hi)
{
	const char *s = getenv(var);
	if (!s) return;
	char *e;
	uint32_t a = strtoul(s, &e, 16), n = *e ? strtoul(e + 1, NULL, 16) : 4;
	page_t *p = &pages[a >> 12];
	if (!p->host) { logmsg("%s: %08x is not RAM\n", var, a); return; }
	*lo = p->host + (a & 0xfff);
	*hi = *lo + n;
}

void mem_wwatch_init(void)
{
	watch_range("EMU_WWATCH", &ww_lo, &ww_hi);
	watch_range("EMU_RWATCH", &rw_lo, &rw_hi);
}

void mem_wr(uint32_t a, uint32_t v, int size)
{
	page_t *p = &pages[a >> 12];
	if (p->host && (a & 0xfff) + size <= 4096) {
		uint8_t *h = p->host + (a & 0xfff);
		if (h < ww_hi && h + size > ww_lo)
			logmsg("wwatch cpu%d pc %08x wr%d %08x = %x t=%.4f\n", emu_cpu ? emu_cpu->id : -1,
			       emu_cpu ? PC : 0, size * 8, a, v, emu_ns / 1e9);
		switch (size) {
		case 1: *h = v; return;
		case 2: { uint16_t x = v; memcpy(h, &x, 2); return; }
		default: memcpy(h, &v, 4); return;
		}
	}
	slow_wr(a, v, size);
}

/* A misaligned CPU data access (see emu.h): logged, the first 20 in full and
 * then a count; EMU_MISALIGN=stop ends the run at the first one. */
void mem_misaligned(uint32_t a, int size, int wr)
{
	static int n, stop = -1;
	if (stop < 0) stop = getenv("EMU_MISALIGN") && !strcmp(getenv("EMU_MISALIGN"), "stop");
	if (++n <= 20 || !(n & (n - 1)))
		logmsg("misaligned cpu%d pc %08x %s%d %08x (#%d) t=%.4f\n", emu_cpu ? emu_cpu->id : -1,
		       emu_cpu ? PC : 0, wr ? "wr" : "rd", size * 8, a, n, emu_ns / 1e9);
	if (stop) {
		logmsg("misaligned access: stopping (EMU_MISALIGN=stop)\n");
		exit(3);
	}
}

/* copy n bytes of RAM at a into buf (unmapped bytes read as 0) */
void mem_read_block(uint32_t a, uint8_t *buf, uint32_t n)
{
	while (n) {
		uint32_t k = 4096 - (a & 0xfff);
		if (k > n) k = n;
		page_t *p = &pages[a >> 12];
		if (p->host) memcpy(buf, p->host + (a & 0xfff), k);
		else memset(buf, 0, k);
		a += k; buf += k; n -= k;
	}
}
