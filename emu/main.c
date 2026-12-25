/* em10emu: run the E-M10 (Mark I) or E-M10 Mark II v1.4 firmware (models.c).
 *   em10emu [-t] [-c] [-n insns] [-N nand.img] DISSECTED_DIR FIRMWARE.BIN
 * DISSECTED_DIR is oly_fw_manip's OLY_E_113_1400.dissected (unpacked/ or
 * patched/); the BIN supplies the block headers. -c logs first calls. */
#include "emu.h"
#include "models.h"
#include <unistd.h>

extern uint8_t *dram;

static void load(const char *path, uint32_t addr, long max)
{
	FILE *f = fopen(path, "rb");
	if (!f) { perror(path); exit(1); }
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	if (max && n > max) n = max;
	fseek(f, 0, SEEK_SET);
	uint8_t *h = mem_host(addr, n);
	if (!h || fread(h, 1, n, f) != (size_t)n) { fprintf(stderr, "load %s at %08x failed\n", path, addr); exit(1); }
	fclose(f);
	logmsg("loaded %s: %ld bytes at %08x\n", path, n, addr);
}

/* -m: write non-zero 4 KiB pages of RAM plus the core states, for tools/core.py */
static void core_dump(const char *path)
{
	static const struct { uint32_t base, size; } r[] = {
		{ 0x47000000, 0x10000 }, { 0x8FF00000, 0x10000 }, { 0x60000000, 0x20000000 },
	};
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); return; }
	fwrite("EMCORE01", 1, 8, f);
	fwrite(cpus, sizeof cpus, 1, f);
	static const uint8_t zero[4096];
	for (size_t i = 0; i < sizeof r / sizeof *r; i++)
		for (uint32_t o = 0; o < r[i].size; o += 4096) {
			uint8_t *h = mem_host(r[i].base + o, 4096);
			if (!h || !memcmp(h, zero, 4096)) continue;
			uint32_t a = r[i].base + o;
			fwrite(&a, 4, 1, f);
			fwrite(h, 1, 4096, f);
		}
	/* the display controller's registers, as a page at 0xFFFFF000 (shot.py
	 * finds the picture plane through them) */
	uint32_t a = 0xFFFFF000, reg[1024];
	for (int i = 0; i < 1024; i++) reg[i] = dcon_reg(4 * i);
	fwrite(&a, 4, 1, f);
	fwrite(reg, 4, 1024, f);
	fclose(f);
	logmsg("core: %s\n", path);
}

int main(int argc, char **argv)
{
	uint64_t budget = 100000000;
	const char *nandpath = "nand.img", *corepath = NULL;
	double seconds = 0;
	int opt;
	while ((opt = getopt(argc, argv, "tcwn:N:m:s:i:")) != -1) {
		switch (opt) {
		case 't': trace = 1; break;
		case 'c': trace_calls = 1; break;
		case 'w': ui_on = 1; budget = UINT64_MAX; break;
		case 'n': budget = strtoull(optarg, NULL, 0); break;
		case 'N': nandpath = optarg; break;
		case 'm': corepath = optarg; break;
		case 'i': sio_script(optarg); break;
		case 's': seconds = atof(optarg); budget = UINT64_MAX; break;
		default: goto usage;
		}
	}
	if (optind != argc - 2) {
	usage:
		fprintf(stderr, "usage: %s [-t] [-w] [-n insns | -s seconds] [-i console-script] [-N nand.img] [-m core] DISSECTED_DIR FIRMWARE.BIN\n", argv[0]);
		return 2;
	}
	char p[4096];
	model_select(argv[optind + 1]);
	soc_init();
	nand_init(nandpath);
	hle_init(argv[optind], argv[optind + 1]);
	mem_wwatch_init();
	snprintf(p, sizeof p, "%s/00.main-code-01.bin", argv[optind]);
	if (!hle_boot())
	/* The boot loader puts only the start of block 00 in RAM, up to the
	 * vector pages at 0x7D9A0000; c_start READs every other section from
	 * flash itself and skips the 0xFF padding between them, so code placed
	 * in that padding is not in RAM on the camera. EMU_FULLLOAD=1 loads
	 * the whole block as earlier versions did. */
		load(p, fw->code, getenv("EMU_FULLLOAD") ? 0 : fw->loaded_to - fw->code);
	hle_load_files();
	gpio_init(); /* reads the firmware's pin table */

	if (getenv("EMU_DECODE_TEST")) { /* stdin: "addr len mnemonic" from objdump */
		unsigned a, l; char m[64]; long bad = 0, n = 0;
		while (scanf("%x %u %63s", &a, &l, m) == 3) {
			emu_insn_fn fn; uint8_t b[8];
			int got = cpu_decode(a, &fn, b);
			n++;
			if (l <= 7 && (unsigned)got != l && bad++ < 100000)
				printf("%08x objdump %s/%u, emu %s/%d\n", a, m, l, got ? cpu_insn_name(fn) : "-", got);
		}
		printf("%ld insns, %ld length mismatches\n", n, bad);
		return 0;
	}
	if (!hle_boot())
		for (int i = 0; i < fw->nhandoff; i++) mem_wr(0x60000000 + fw->handoff[i][0], fw->handoff[i][1], 4);
	if (fw->verbose) mem_wr(fw->verbose, getenv("EMU_VERBOSE") ? 2 : 0, 1); /* firmware debug print level */

	if (ui_on) ui_init();
	cpu_t *c = &cpus[0];
	c->running = 1;
	if (hle_boot()) {
		hle_boot_load();
		c->regs[REG_PC] = 0x47001000;
		c->regs[REG_SP] = 0x47000FFC; /* the mask ROM's stack */
	} else {
		c->regs[REG_PC] = fw->code;
		c->regs[REG_SP] = 0x47000FF0; /* the boot loader's stack; c_start resets it */
	}
	cpu_run(budget, (uint64_t)(seconds * 1e9));
	for (int i = 0; i < NCPU; i++)
		if (cpus[i].running) cpu_dump(&cpus[i]);
	if (getenv("EMU_DUMP_IRQ")) { intc_dump(); fe_dump(); }
	if (corepath) core_dump(corepath);
	hle_flash_save();
	return 0;
}
