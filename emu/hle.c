/* Function-level stand-ins for firmware routines whose real data source is
 * not available yet. A hook fires when a core reaches `entry`; it does the
 * work natively, sets d0, and resumes at `ret` — an address of the routine's
 * own ret insn, so the frame the caller's `call [regs],imm` built is torn
 * down by the firmware's code. */
#include "emu.h"

typedef struct { uint32_t entry, ret; void (*fn)(cpu_t *c); const char *name; } hook_t;

/* Flash image of the STL volume as the updater lays it out: each firmware
 * block at its flash address with its 0x20-byte header, data after it. */
#define FLASH_BASE 0x40000000u
#define FLASH_SIZE 0x10000000u
static uint8_t *flash;
static void dump_load(const char *dir);
static uint8_t *flash_at(uint32_t rom, uint32_t n);

static void flash_load(const char *dir, const char *file, uint32_t addr, const uint8_t hdr[0x20])
{
	char p[4096];
	snprintf(p, sizeof p, "%s/%s", dir, file);
	FILE *f = fopen(p, "rb");
	if (!f) { perror(p); exit(1); }
	memcpy(flash + addr - FLASH_BASE, hdr, 0x20);
	size_t n = fread(flash + addr - FLASH_BASE + 0x20, 1, FLASH_SIZE - (addr - FLASH_BASE) - 0x20, f);
	fclose(f);
	logmsg("flash: %s at %08x (%zu bytes)\n", file, addr, n);
}

/* a word of block 00 as stored in flash (at its load address), for models
 * that need firmware tables before c_start has copied them into RAM */
uint32_t hle_image_rd(uint32_t vma, int size)
{
	uint32_t a = vma - 0x7D991020u + 0x40300020u - FLASH_BASE, v = 0;
	for (int i = size - 1; i >= 0; i--) v = v << 8 | flash[a + i];
	return v;
}

/* READ(nVol d0, rom a0, dst a1, size d1, …) at 0x7D992410 */
static void hle_read(cpu_t *c)
{
	uint32_t rom = c->regs[REG_A0 + 0], dst = c->regs[REG_A0 + 1], size = c->regs[REG_D0 + 1];
	logmsg("hle READ vol %u rom %08x -> %08x size %x\n", c->regs[0], rom, dst, size);
	for (uint32_t i = 0; i < size; i++) {
		/* 0x4xxxxxxx and 0x8xxxxxxx are two windows on the same flash */
		uint32_t a = rom + i, hi = a >> 28;
		uint8_t v = (hi == 4 || hi == 8) ? flash[a & (FLASH_SIZE - 1)] : 0xff;
		mem_wr(dst + i, v, 1);
	}
	c->regs[0] = 0;
}

/* The same read one step earlier in the boot: the first stage's library at
 * 0x7D971400 (flash offset 0x1000, loaded to DRAM by the bootstrap's own DMA
 * loader) reaches flash through 0x7D971C18 (a0 rom, a1 dst, d1 size) over a
 * sector translation layer that is not modelled, so it is served from the
 * flash image like READ. Block 00 is above this address, so the hook can
 * never fire outside a boot-loader run. */
static void boot_read(cpu_t *c)
{
	uint32_t rom = c->regs[REG_A0], dst = c->regs[REG_A0 + 1], size = c->regs[REG_D0 + 1];
	logmsg("hle boot READ rom %08x -> %08x size %x\n", rom, dst, size);
	for (uint32_t i = 0; i < size; i++) {
		uint32_t a = rom + i, hi = a >> 28;
		uint8_t v = (hi == 4 || hi == 8) ? flash[a & (FLASH_SIZE - 1)] : 0xff;
		mem_wr(dst + i, v, 1);
	}
	c->regs[0] = 0;
}

/* The second stage's erase and program, the pre-block-00 twins of ERASE and
 * WRITE. Both are hooked at the instruction after their call to the flash
 * access guard (0x7D9CA866), so a destination outside the guard's whitelist
 * still stops the run the way it would on the camera; what is skipped is only
 * the sector translation layer below them, which READ is already stood in
 * for. ERASE 0x7D971B5F has the address in a2 and the length at (4,sp),
 * WRITE 0x7D9B408C the address in a3, the length in a2 and the source in d3. */
static void boot_erase(cpu_t *c)
{
	uint32_t rom = c->regs[REG_A0 + 2], n = mem_rd(c->regs[REG_SP] + 4, 4);
	uint8_t *f = flash_at(rom, n);
	logmsg("hle boot ERASE rom %08x size %x\n", rom, n);
	if (f) memset(f, 0xff, (n + 0x1ffff) & ~0x1ffffu);
	c->regs[0] = 0;
}

static void boot_write(cpu_t *c)
{
	uint32_t rom = c->regs[REG_A0 + 3], n = c->regs[REG_A0 + 2], src = c->regs[REG_D0 + 3];
	uint8_t *f = flash_at(rom, n);
	logmsg("hle boot WRITE rom %08x <- %08x size %x\n", rom, src, n);
	if (f)
		for (uint32_t i = 0; i < n; i++) f[i] = mem_rd(src + i, 1);
	c->regs[0] = 0;
}

/* EMU_FLASH_OUT=file: the three firmware blocks as they stand at exit
 * (flash 0x40300000-0x44600000), to see what an update actually wrote. */
void hle_flash_save(void)
{
	const char *p = getenv("EMU_FLASH_OUT");
	if (!p) return;
	FILE *f = fopen(p, "wb");
	if (!f) { perror(p); return; }
	fwrite(flash + 0x300000, 1, 0x4300000, f);
	fclose(f);
	logmsg("flash: %s (0x4300000 bytes from 40300000)\n", p);
}

/* The first stage's DRAM bring-up (0x47001CDB): clock, timing and PHY
 * training words for a memory controller that is not modelled, ending in
 * loops that wait for its status bits. DRAM here is a host buffer, so the
 * whole routine is skipped. */
static void boot_ddr(cpu_t *c) { c->regs[0] = 0; }

/* Hooks that exist only in a boot-loader run: on-chip RAM holds different
 * code once block 00 is up (its memcpy and memset helpers), so these must
 * never be looked up outside EMU_BOOT. */
static const hook_t boothooks[] = {
	{ 0x7D971C18, 0x7D971CE9, boot_read, "boot READ" },
	{ 0x47001CDB, 0x47001E45, boot_ddr, "boot DRAM init" },
	{ 0x7D971B77, 0x7D971C15, boot_erase, "boot ERASE" },
	{ 0x7D9B40BE, 0x7D9B41A4, boot_write, "boot WRITE" },
};

int hle_boot(void) { return getenv("EMU_BOOT") != NULL; }

/* EMU_BOOT: what the mask ROM leaves behind. It reads the first 0x1000 bytes
 * of flash into on-chip RAM and jumps to 0x47001000; the bootstrap there sets
 * up the clocks and DRAM, DMAs NAND pages 2.. to its library at 0x7D971400,
 * and calls boot_select (0x7D9760C7), which loads block 00 and jumps to it —
 * or, with OK held, loads the second stage and runs the card updater. */
void hle_boot_load(void)
{
	uint8_t *h = mem_host(0x47001000, 0x1000);
	if (!h) { fprintf(stderr, "EMU_BOOT: no on-chip RAM at 47001000\n"); exit(1); }
	if (flash[0] == 0xff) {
		fprintf(stderr, "EMU_BOOT needs EMU_DUMP: the boot stages are not in the BIN\n");
		exit(1);
	}
	memcpy(h, flash, 0x1000);
	nand_program(0, flash, 0x40000 / 2048);
	logmsg("boot: first stage at 47001000 from the flash image\n");
}

/* Flash ERASE(nVol d0, rom a0, size d1) at 0x7D9922AC and WRITE(nVol d0,
 * rom a0, size d1, src a1) at 0x7D9CBA1C, observed: the firmware's own code
 * still drives the NAND model, and the same change goes into the flash
 * image READ serves, so what the firmware writes (settings, banks) reads
 * back. Erases are whole 0x20000 blocks, as the routine requires. */
static uint8_t *flash_at(uint32_t rom, uint32_t n)
{
	uint32_t hi = rom >> 28, o = rom & (FLASH_SIZE - 1);
	if ((hi != 4 && hi != 8) || n > FLASH_SIZE - o) return NULL;
	return flash + o;
}

static void hle_erase(cpu_t *c)
{
	uint32_t rom = c->regs[REG_A0], n = c->regs[REG_D0 + 1];
	uint8_t *f = flash_at(rom, n);
	logmsg("hle ERASE vol %u rom %08x size %x\n", c->regs[REG_D0], rom, n);
	if (f && !(rom & 0x1ffff)) memset(f, 0xff, (n + 0x1ffff) & ~0x1ffffu);
}

static void hle_write(cpu_t *c)
{
	uint32_t rom = c->regs[REG_A0], n = c->regs[REG_D0 + 1], src = c->regs[REG_A0 + 1];
	uint8_t *f = flash_at(rom, n);
	logmsg("hle WRITE vol %u rom %08x <- %08x size %x\n", c->regs[REG_D0], rom, src, n);
	if (f)
		for (uint32_t i = 0; i < n; i++) f[i] = mem_rd(src + i, 1);
}

/* The end of every image-processor job (0x7DDE0D09, a0 -> {ctx}; ctx+4 the
 * parameter input, +8 the register image, +48 the job code). The input
 * opens with the picture it reads (+0x14 address, +0x1C u16 format, MemHw,
 * UseHw, UseVw, AreaHw, AreaVw, OffsetH, OffsetV, CenterH, CenterV) and
 * has the one it writes at +0x114 (address, +0x11C u16 format, MemHw,
 * width, height, OffsetH, OffsetV). Format 0x302 is Y0 Cb Y1 Cr with a
 * pitch of 2 x MemHw.
 *
 * The modules themselves are not modelled, so the one job that needs no
 * image science is done here: 0x302 to 0x302, the resize playback makes
 * from the decoded preview into the display buffer (nearest neighbour).
 * EMU_IPU_JOBS=1 logs every job's code and the input's nonzero words. */
static void ipjob_resize(uint32_t par)
{
	uint32_t src = mem_rd(par + 0x14, 4), dst = mem_rd(par + 0x114, 4);
	uint32_t sfmt = mem_rd(par + 0x1c, 2), dfmt = mem_rd(par + 0x11c, 2);
	if (!src || !dst || sfmt != 0x302 || dfmt != 0x302) return;
	uint32_t spitch = 2 * mem_rd(par + 0x1e, 2), dpitch = 2 * mem_rd(par + 0x11e, 2);
	uint32_t aw = mem_rd(par + 0x24, 2), ah = mem_rd(par + 0x26, 2);
	uint32_t cx = mem_rd(par + 0x2c, 2), cy = mem_rd(par + 0x2e, 2);
	uint32_t dw = mem_rd(par + 0x120, 2), dh = mem_rd(par + 0x122, 2);
	uint32_t dx = mem_rd(par + 0x124, 2), dy = mem_rd(par + 0x126, 2);
	if (!aw || !ah || !dw || !dh || cx < aw / 2 || cy < ah / 2 || dw > 8192 || dh > 8192) return;
	uint32_t x0 = (cx - aw / 2) & ~1u, y0 = cy - ah / 2;
	for (uint32_t y = 0; y < dh; y++) {
		uint32_t sy = y0 + y * ah / dh;
		for (uint32_t x = 0; x + 1 < dw; x += 2) {
			/* each output pair from the source pair under its first pixel */
			uint32_t sx = (x0 + x * aw / dw) & ~1u;
			uint32_t v = mem_rd(src + sy * spitch + 2 * sx, 4);
			mem_wr(dst + (dy + y) * dpitch + 2 * (dx + x), v, 4);
		}
	}
	logmsg("hle: image job %ux%u at %08x -> %ux%u at %08x\n", aw, ah, src, dw, dh, dst);
}

static void log_ipjob(cpu_t *c)
{
	uint32_t ctx = mem_rd(c->regs[REG_A0], 4);
	if (!ctx) return;
	uint32_t par = mem_rd(ctx + 4, 4), img = mem_rd(ctx + 8, 4);
	if (par) ipjob_resize(par);
	if (!getenv("EMU_IPU_JOBS")) return;
	logmsg("ipjob cpu%d code %08x param %08x image %08x t=%.4f\n", c->id, mem_rd(ctx + 48, 4), par, img, emu_ns / 1e9);
	for (uint32_t o = 0; par && o < 0x130; o += 4) {
		uint32_t v = mem_rd(par + o, 4);
		if (v) logmsg("  p+%03x %08x\n", o, v);
	}
}

/* irq_register(irq d0, cpu d1, {level, handler} a0) at 0x7D9C5AB8: logged
 * with EMU_IRQREG_LOG, then runs as normal (ret 0 = no skip) */
static void log_irqreg(cpu_t *c)
{
	if (!getenv("EMU_IRQREG_LOG")) return;
	uint32_t a0 = c->regs[REG_A0];
	logmsg("irq_register irq %u cpu %u level %u handler %08x\n", c->regs[0], c->regs[1], mem_rd(a0, 4), mem_rd(a0 + 4, 4));
}

/* Camera watchdog timeout (0x7DB666D2, "cam 0A243000 … 0A122018", damage
 * 0x3B83): the live-view frame handlers (0x7DB2AD3B, from the image
 * pipeline's interrupts, IRQ 8-17) kick it, and the pipeline is not modelled,
 * so it would send the camera to standby 1.5 s after power-on. Hooked after
 * the prologue, it returns through the routine's own ret. EMU_CAMWDT=1 keeps
 * the firmware's behaviour. */
static void cam_wdt(cpu_t *c)
{
	(void)c;
	static int said;
	if (!said++) logmsg("hle: camera watchdog expired (no live-view frames), ignored\n");
}

/* Exposure module wait for its live-view "cam adj post" (0x7DEC1DFD): with no
 * frames it times out after 2 s, logs exp 0E000036 and aborts the camera
 * (0x7DEC2333, damage 0x3B83, standby). The hook skips the abort and lets it
 * wait again. EMU_CAMWDT=1 keeps the firmware's behaviour here too. */
static void exp_wait(cpu_t *c)
{
	(void)c;
	static int said;
	if (!said++) logmsg("hle: exposure wait timed out (no live-view frames), ignored\n");
}

/* Live-view start in the take module (0x7DAF6644) waits for the exposure
 * module's lv_start (bit 0x01) and the image sequencer on cpu2 (bit 0x04),
 * pending at 0x606C6684. The exposure module answers once the camera driver
 * has run its first frames; the sequencer's jobs go to the 0x9E000000 image
 * processor, which is not modelled, so the observer clears its pending bit
 * just before the wait is tested and live-view start completes. */
static void lv_start(cpu_t *c)
{
	(void)c;
	uint32_t p = mem_rd(0x606C6684, 4);
	if (p & 4) {
		static int said;
		if (!said++) logmsg("hle: live-view start reply of the image sequencer faked\n");
		mem_wr(0x606C6684, p & ~4u, 4);
	}
}

/* The same replies at live-view stop (0x7DAF5FDC) */
static void lv_stop(cpu_t *c)
{
	(void)c;
	uint32_t p = mem_rd(0x606C6684, 4);
	if (p) {
		static int said;
		if (!said++) logmsg("hle: live-view stop replies %x faked\n", p);
		mem_wr(0x606C6684, 0, 4);
	}
}

/* The take module's live-view stop and pause (0x7DAFB812, 0x7DAFBA..) wait
 * on its flag for the frame handler (0x7DAFDEE4) to report the last frame,
 * which comes through the image sequencer. The wait (0x7DAFD8BA) returns at
 * once instead. */
static void lv_wait(cpu_t *c)
{
	static int said;
	if (!said++) logmsg("hle: live-view stop wait %x skipped\n", c->regs[REG_D0]);
	c->regs[REG_D0] = 0;
}

/* Fast start picks the first display (0x7DA858B4): with property 0xE851 = 1
 * and 0x7FF1 = 0, as the blank settings give, it opens the built-in EVF
 * (device 6), which the GUI's Disp_Get_OpenDevice maps to "none", so it never
 * opens a display of its own. The observer makes the 0x7FF1 read 1, so the eye
 * sensor (no eye) selects the rear monitor (device 1). EMU_EVF=1 keeps the EVF. */
static void first_display(cpu_t *c)
{
	if (getenv("EMU_EVF")) return;
	c->regs[REG_D0] = 1;
}

/* Experiment: EMU_OUTLINE=1 turns the first EV_PRESS_MENU_KEY callback into
 * EV_ENABLE_CHANGE_OUTLINE (0xC5) in the SDK-to-GUI translator (0x7E221E56),
 * which the GUI's boot sub-app waits for before it shows its screens. */
/* "!sdk A B" in a console script: the next OK press (SDK event 0x44) and
 * release (0x45) reach the GUI as A and B, e.g. 2d 31 then 32 2e for a
 * half press, full press and let go (EV_*_1ST/2ND_RELEASE). */
static uint32_t sdk_press, sdk_release;
void hle_sdk_override(uint32_t press, uint32_t release) { sdk_press = press; sdk_release = release; }

static void outline_ev(cpu_t *c)
{
	static int done;
	uint32_t *ev = &c->regs[REG_D0 + 1];
	if (sdk_press && *ev == 0x44) { logmsg("hle: SDK event 44 sent as %x\n", sdk_press); *ev = sdk_press; sdk_press = 0; return; }
	if (sdk_release && *ev == 0x45) { logmsg("hle: SDK event 45 sent as %x\n", sdk_release); *ev = sdk_release; sdk_release = 0; return; }
	if (!getenv("EMU_OUTLINE") || done || c->regs[REG_D0 + 1] != 0x48) return;
	done = 1;
	logmsg("hle: MENU press sent to the GUI as EV_ENABLE_CHANGE_OUTLINE\n");
	c->regs[REG_D0 + 1] = 0xC5;
}

/* EMU_SD=dir stands in for the card under C:\PLUGINS\: the firmware's
 * fopen/fread/fwrite/fclose serve dir/PLUGINS/<name> (name matched without
 * case) and hand out handles from SD_HANDLE up; other paths and handles go
 * to the firmware as usual. Returning 1 skips to the routine's own ret. */
#define SD_HANDLE 0x5D000000u
static FILE *sd_files[16];
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

static void rd_str(uint32_t a, char *buf, int n)
{
	int i;
	for (i = 0; i < n - 1 && (buf[i] = mem_rd(a + i, 1)); i++) ;
	buf[i] = 0;
}

/* fopen_media(media d0, path a0, mode a1) -> a0 */
static int sd_fopen(cpu_t *c)
{
	const char *dir = getenv("EMU_SD");
	char path[256], mode[8], host[4096];
	if (!dir || c->regs[REG_D0]) return 0;
	rd_str(c->regs[REG_A0], path, sizeof path);
	rd_str(c->regs[REG_A0 + 1], mode, sizeof mode);
	if (strncasecmp(path, "C:\\PLUGINS\\", 11)) return 0;
	const char *name = path + 11;
	snprintf(host, sizeof host, "%s/PLUGINS/%s", dir, name);
	DIR *d = opendir((snprintf(path + 128, 128, "%s/PLUGINS", dir), path + 128));
	struct dirent *e;
	while (d && (e = readdir(d)))
		if (!strcasecmp(e->d_name, name)) snprintf(host, sizeof host, "%s/PLUGINS/%s", dir, e->d_name);
	if (d) closedir(d);
	FILE *f = fopen(host, strchr(mode, 'w') ? "wb" : "rb");
	uint32_t h = 0;
	for (int i = 0; f && i < 16; i++)
		if (!sd_files[i]) { sd_files[i] = f; h = SD_HANDLE + i; break; }
	logmsg("sd: fopen %s \"%s\" -> %s\n", host, mode, h ? "ok" : "fail");
	c->regs[REG_A0] = c->regs[REG_D0] = h;
	return 1;
}

static FILE *sd_file(uint32_t h)
{
	return h - SD_HANDLE < 16 ? sd_files[h - SD_HANDLE] : NULL;
}

/* fread/fwrite(buf a0, size d0, n d1, f a1) -> d0 items */
static int sd_rw(cpu_t *c, int wr)
{
	FILE *f = sd_file(c->regs[REG_A0 + 1]);
	if (!f) return 0;
	uint32_t buf = c->regs[REG_A0], size = c->regs[REG_D0], n = c->regs[REG_D0 + 1], items = 0;
	for (; items < n; items++) {
		uint8_t b[512];
		uint32_t k = 0;
		for (uint32_t done = 0; done < size; done += k) {
			k = size - done < sizeof b ? size - done : sizeof b;
			uint32_t a = buf + items * size + done;
			if (wr) {
				for (uint32_t i = 0; i < k; i++) b[i] = mem_rd(a + i, 1);
				if (fwrite(b, 1, k, f) != k) goto out;
			} else {
				if (fread(b, 1, k, f) != k) goto out;
				for (uint32_t i = 0; i < k; i++) mem_wr(a + i, b[i], 1);
			}
		}
	}
out:
	logmsg("sd: %s %u x %u at %08x -> %u\n", wr ? "fwrite" : "fread", size, n, buf, items);
	c->regs[REG_D0] = items;
	return 1;
}
static int sd_fread(cpu_t *c) { return sd_rw(c, 0); }
static int sd_fwrite(cpu_t *c) { return sd_rw(c, 1); }

static int sd_fclose(cpu_t *c)
{
	uint32_t h = c->regs[REG_A0];
	FILE *f = sd_file(h);
	if (!f) return 0;
	fclose(f);
	sd_files[h - SD_HANDLE] = NULL;
	c->regs[REG_D0] = 0;
	return 1;
}

/* findfirst(pattern a0, 280-byte block a1) -> d0 handle, findnext(block a0,
 * handle d0) -> d0 0 while there is more, findclose(d0), for C:\PLUGINS\*
 * under EMU_SD. The block: attributes at 0, size at 0x10, name at 0x18. */
#define SD_FIND 0x5E000000u
static struct dirent **sd_dir;
static int sd_count, sd_next;
static char sd_host[4096];

static void sd_find_free(void)
{
	while (sd_count > 0) free(sd_dir[--sd_count]);
	free(sd_dir);
	sd_dir = NULL;
	sd_next = 0;
}

static int sd_find_entry(uint32_t block)
{
	struct dirent *e = sd_next < sd_count ? sd_dir[sd_next++] : NULL;
	struct stat st;
	char file[4096 + 256];
	if (!e || (snprintf(file, sizeof file, "%s/%s", sd_host, e->d_name), stat(file, &st))) return -1;
	mem_wr(block, S_ISDIR(st.st_mode) ? 0x10 : 0x20, 4);
	mem_wr(block + 0x10, st.st_size, 4);
	size_t n = strlen(e->d_name);
	for (size_t i = 0; i <= n && i < 256; i++) mem_wr(block + 0x18 + i, e->d_name[i], 1);
	return 0;
}

static int sd_findfirst(cpu_t *c)
{
	const char *dir = getenv("EMU_SD");
	char path[256];
	if (!dir) return 0;
	rd_str(c->regs[REG_A0], path, sizeof path);
	if (strcasecmp(path, "C:\\PLUGINS\\*")) return 0;
	snprintf(sd_host, sizeof sd_host, "%s/PLUGINS", dir);
	sd_find_free();
	/* by name: the host's own order differs from one disk to the next */
	if ((sd_count = scandir(sd_host, &sd_dir, NULL, alphasort)) < 0) sd_dir = NULL, sd_count = 0;
	c->regs[REG_D0] = sd_dir && !sd_find_entry(c->regs[REG_A0 + 1]) ? SD_FIND : ~0u;
	return 1;
}

static int sd_findnext(cpu_t *c)
{
	if (c->regs[REG_D0] != SD_FIND || !sd_dir) return 0;
	c->regs[REG_D0] = sd_find_entry(c->regs[REG_A0]);
	return 1;
}

static int sd_findclose(cpu_t *c)
{
	if (c->regs[REG_D0] != SD_FIND || !sd_dir) return 0;
	sd_find_free();
	c->regs[REG_D0] = 0;
	return 1;
}

/* Key events reach the app through 0x7D9B12A2 (code d0: 0x0200xxxx press,
 * 0x0201xxxx release; `app key o` posts 0x0004). hle_key_override makes the
 * next OK press and release carry another code. */
static uint32_t key_override, post_override;
void hle_key_override(uint32_t code) { key_override = code; }
void hle_post_override(uint32_t ev) { post_override = ev; }

static int key_post(cpu_t *c)
{
	uint32_t v = c->regs[REG_D0];
	if (post_override && v == 0x02000004) {
		c->regs[REG_D0] = post_override;
		logmsg("hle: event %08x posted as %08x\n", v, post_override);
		post_override = 0;
		return 0;
	}
	if (key_override && (v & 0xffff) == 4 && (v >> 16 == 0x200 || v >> 16 == 0x201)) {
		c->regs[REG_D0] = (v & 0xffff0000) | key_override;
		logmsg("hle: key %08x posted as %08x\n", v, c->regs[REG_D0]);
		if (v >> 16 == 0x201) key_override = 0;
	}
	return 0;
}

typedef struct { uint32_t entry, ret; int (*fn)(cpu_t *c); } chook_t;
static const chook_t chooks[] = {
	{ 0x7DE9E753, 0x7DE9E77D, sd_fopen },
	{ 0x7DE9DA47, 0x7DE9DAD0, sd_fread },
	{ 0x7DE9D941, 0x7DE9D9CA, sd_fwrite },
	{ 0x7DE9D8C7, 0x7DE9D93E, sd_fclose },
	{ 0x7DE9E823, 0x7DE9E8BB, sd_findfirst },
	{ 0x7DE9E8BE, 0x7DE9E91E, sd_findnext },
	{ 0x7DE9E921, 0x7DE9E97C, sd_findclose },
	{ 0x7D9B12A2, 0, key_post },
};

static const hook_t hooks[] = {
	{ 0x7D992410, 0x7D9925A6, hle_read, "READ" },
	{ 0x7D9C5AB8, 0, log_irqreg, "irq_register" },
	{ 0x7DDE0D09, 0, log_ipjob, "ip job end" },
	{ 0x7D9922AC, 0, hle_erase, "ERASE" },
	{ 0x7D9CBA1C, 0, hle_write, "WRITE" },
	{ 0x7DB666E8, 0x7DB66763, cam_wdt, "cam watchdog" },
	{ 0x7DEC1E3A, 0x7DEC1E4F, exp_wait, "exp wait" },
	{ 0x7DAF6AC4, 0, lv_start, "lv start" },
	{ 0x7DAFD8BA, 0x7DAFD8D2, lv_wait, "lv wait" },
	{ 0x7DAF5FDC, 0, lv_stop, "lv stop" },
	{ 0x7DA858F7, 0, first_display, "first display" },
	{ 0x7E221E56, 0, outline_ev, "outline ev" },
};

/* EMU_WATCH=addr[,addr…]: log the registers each time a core reaches one of
 * these addresses (an observer, like the above); at a function entry reached
 * by `call`, mdr is the return address */
static uint32_t watch[32];
static int nwatch = -1;

static void watch_init(void)
{
	nwatch = 0;
	const char *s = getenv("EMU_WATCH");
	while (s && *s && nwatch < 32) {
		char *e;
		watch[nwatch++] = strtoul(s, &e, 16);
		s = *e ? e + 1 : e;
	}
}

static int watched(uint32_t pc)
{
	if (nwatch < 0) watch_init();
	for (int i = 0; i < nwatch; i++)
		if (watch[i] == pc) return 1;
	return 0;
}

static void watch_log(cpu_t *c)
{
	uint32_t *r = c->regs;
	logmsg("watch cpu%d %08x d0 %08x d1 %08x d2 %08x d3 %08x a0 %08x a1 %08x a2 %08x a3 %08x mdr %08x t=%.4f\n",
	       c->id, r[REG_PC], r[REG_D0], r[REG_D0 + 1], r[REG_D0 + 2], r[REG_D0 + 3],
	       r[REG_A0], r[REG_A0 + 1], r[REG_A0 + 2], r[REG_A0 + 3], r[REG_MDR], emu_ns / 1e9);
	for (int i = 0; i < 4; i++) {
		uint32_t a = r[REG_A0 + i];
		if ((a >> 28) != 6 && (a >> 28) != 0xa) continue;
		logmsg("  (a%d) %08x %08x %08x %08x %08x %08x\n", i, mem_rd(a, 4), mem_rd(a + 4, 4),
		       mem_rd(a + 8, 4), mem_rd(a + 12, 4), mem_rd(a + 16, 4), mem_rd(a + 20, 4));
	}
}

/* EMU_NO_HLE=1: no stand-ins at all.  For running something other than the
 * camera's firmware (openkernel/), whose own code sits at the addresses these
 * hooks watch. */
static int no_hle(void)
{
	static int v = -1;
	if (v < 0) v = getenv("EMU_NO_HLE") != NULL;
	return v;
}

int hle_is_hook(uint32_t pc)
{
	if (no_hle()) return 0;
	if (watched(pc)) return 1;
	for (size_t i = 0; i < sizeof hooks / sizeof *hooks; i++)
		if (pc == hooks[i].entry) return 1;
	for (size_t i = 0; i < sizeof chooks / sizeof *chooks; i++)
		if (pc == chooks[i].entry) return 1;
	if (hle_boot())
		for (size_t i = 0; i < sizeof boothooks / sizeof *boothooks; i++)
			if (pc == boothooks[i].entry) return 1;
	return 0;
}

int hle_check(cpu_t *c)
{
	if (no_hle()) return 0;
	if (watched(c->regs[REG_PC])) watch_log(c);
	for (size_t i = 0; i < sizeof chooks / sizeof *chooks; i++)
		if (c->regs[REG_PC] == chooks[i].entry && chooks[i].fn(c)) {
			c->regs[REG_PC] = chooks[i].ret;
			return 1;
		}
	if (hle_boot())
		for (size_t i = 0; i < sizeof boothooks / sizeof *boothooks; i++)
			if (c->regs[REG_PC] == boothooks[i].entry) {
				boothooks[i].fn(c);
				c->regs[REG_PC] = boothooks[i].ret;
				return 1;
			}
	for (size_t i = 0; i < sizeof hooks / sizeof *hooks; i++)
		if (c->regs[REG_PC] == hooks[i].entry) {
			if ((hooks[i].fn == cam_wdt || hooks[i].fn == exp_wait || hooks[i].fn == lv_start || hooks[i].fn == lv_wait || hooks[i].fn == lv_stop) && getenv("EMU_CAMWDT")) return 0;
			hooks[i].fn(c);
			if (!hooks[i].ret) return 0; /* observer: run the routine itself */
			c->regs[REG_PC] = hooks[i].ret;
			return 1;
		}
	return 0;
}

void hle_init(const char *dissected, const char *bin)
{
	flash = mem_alloc(FLASH_SIZE);
	memset(flash, 0xff, FLASH_SIZE);
	uint8_t hdr[3][0x20];
	FILE *f = fopen(bin, "rb");
	if (!f) { perror(bin); exit(1); }
	/* BIN: three blocks, each a 0x20-byte header + len bytes + 0x20 trailer */
	static const uint32_t len[3] = { 0x11fffc0, 0x17fffc0, 0x18fffc0 };
	long off = 0;
	for (int i = 0; i < 3; i++) {
		fseek(f, off, SEEK_SET);
		if (fread(hdr[i], 1, 0x20, f) != 0x20) { fprintf(stderr, "%s: short\n", bin); exit(1); }
		off += 0x20 + len[i] + 0x20;
	}
	fclose(f);
	flash_load(dissected, "00.main-code-01.bin", 0x40300000, hdr[0]);
	flash_load(dissected, "01.main-lang.bin", 0x41500000, hdr[1]);
	flash_load(dissected, "02.main-b106.bin", 0x42D00000, hdr[2]);
	if (getenv("EMU_DUMP")) dump_load(getenv("EMU_DUMP"));
}

/* EMU_DUMP=dir: what plugins/sysdump read on a camera (C:\PLUGINS\ of
 * that card, e.g. patched/card-test26/results).
 *   SD_BOOT.BIN  flash 0x40000000-0x40300000 as it stands: the boot
 *                stages, the parameter bank (calibration), the Bank and
 *                Mode_Bank pairs and the settings at 0x40280000
 *   SD_Fnn.BIN   flash after block 02: the factory PIC block (menu
 *                backgrounds, mode guides, art-filter frames, sounds)
 *   SD_ROM.BIN   the 2 KiB boot ROM the CPU sees at 0x40000000
 * Records inside the three firmware blocks are left out, so a patched
 * build stays what it is. */
static uint8_t *read_file(const char *dir, const char *name, long *len)
{
	char p[4096];
	snprintf(p, sizeof p, "%s/%s", dir, name);
	FILE *f = fopen(p, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	*len = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *b = malloc(*len ? *len : 1);
	if (fread(b, 1, *len, f) != (size_t)*len) { free(b); b = NULL; }
	fclose(f);
	return b;
}

static int in_fw_block(uint32_t a, uint32_t n)
{
	return a + n > 0x40300000u && a < 0x44600000u;
}

/* SDMP records: 'SDMP', address, length, status (0 = data follows) */
static void dump_records(const char *dir, const char *name, int to_flash)
{
	long len;
	uint8_t *b = read_file(dir, name, &len);
	if (!b) return;
	uint32_t kept = 0;
	for (long o = 0; o + 16 <= len;) {
		uint32_t h[4];
		memcpy(h, b + o, 16);
		o += 16;
		if (h[0] != 0x504d4453) { logmsg("dump: %s: no record at %lx\n", name, o - 16); break; }
		if (h[3]) continue;
		if (o + h[2] > (uint64_t)len) break;
		if (to_flash && (h[1] >> 28) == 4 && !in_fw_block(h[1], h[2]) && h[1] - FLASH_BASE + h[2] <= FLASH_SIZE) {
			memcpy(flash + h[1] - FLASH_BASE, b + o, h[2]);
			kept += h[2];
		}
		o += h[2];
	}
	free(b);
	if (kept) logmsg("dump: %s: %u bytes of flash\n", name, kept);
}

/* n bytes of the record at `addr` in one of the dump's record files; 0 when
 * there is no dump or no such record */
int hle_dump_record(const char *name, uint32_t addr, uint8_t *out, uint32_t n)
{
	long len;
	uint8_t *b = getenv("EMU_DUMP") ? read_file(getenv("EMU_DUMP"), name, &len) : NULL;
	int ok = 0;
	for (long o = 0; b && o + 16 <= len;) {
		uint32_t h[4];
		memcpy(h, b + o, 16);
		o += 16;
		if (h[0] != 0x504d4453) break;
		if (h[3]) continue;
		if (o + h[2] > (uint64_t)len) break;
		if (h[1] == addr && h[2] >= n) { memcpy(out, b + o, n); ok = 1; break; }
		o += h[2];
	}
	free(b);
	return ok;
}

/* The boot ROM decodes 11 address bits: 0x40000000-0x4000FFFF reads it
 * repeated every 0x800 (as the camera's 64 KiB read showed). */
static void dump_rom(const char *dir)
{
	long len;
	uint8_t *b = read_file(dir, "SD_ROM.BIN", &len);
	if (!b) return;
	if (len >= 16 + 0x800 && !memcmp(b, "SDMP", 4) && !b[12]) {
		uint8_t *rom = mem_alloc(0x10000);
		for (uint32_t o = 0; o < 0x10000; o += 0x800) memcpy(rom + o, b + 16, 0x800);
		mem_map_ram(0x40000000, 0x10000, rom, "bootrom");
		logmsg("dump: boot ROM at 40000000\n");
	}
	free(b);
}

static void dump_load(const char *dir)
{
	long len;
	uint8_t *b = read_file(dir, "SD_BOOT.BIN", &len);
	if (b && len == 0x300000) {
		memcpy(flash, b, len);
		logmsg("dump: SD_BOOT.BIN at 40000000\n");
	} else logmsg("dump: %s/SD_BOOT.BIN missing or not 3 MiB\n", dir);
	free(b);
	for (int i = 0; i < 256; i++) {
		char name[16];
		snprintf(name, sizeof name, "SD_F%02x.BIN", i);
		dump_records(dir, name, 1);
	}
	dump_rom(dir);
}

void hle_load_files(void)
{
	/* EMU_LOAD=file@addr[,file@addr…]: copy files into RAM before the run */
	const char *ld = getenv("EMU_LOAD");
	while (ld && *ld) {
		char spec[4096];
		size_t n = strcspn(ld, ",");
		snprintf(spec, sizeof spec, "%.*s", (int)n, ld);
		ld += n + (ld[n] == ',');
		char *at = strrchr(spec, '@');
		if (!at) { fprintf(stderr, "EMU_LOAD: %s has no @addr\n", spec); exit(1); }
		*at = 0;
		uint32_t a = strtoul(at + 1, NULL, 16);
		FILE *lf = fopen(spec, "rb");
		if (!lf) { perror(spec); exit(1); }
		int ch;
		uint32_t len = 0;
		while ((ch = fgetc(lf)) != EOF) mem_wr(a + len++, ch, 1);
		fclose(lf);
		logmsg("EMU_LOAD: %s at %08x (%u bytes)\n", spec, a, len);
	}
}
