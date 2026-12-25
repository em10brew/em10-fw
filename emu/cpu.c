/* AM33-2 core: decode cache, interrupt entry, round-robin scheduling of the
 * three cores, and the support routines the GDB .igen bodies call. */
#include "emu.h"
#include <stdarg.h>
#include <setjmp.h>

cpu_t cpus[NCPU];
cpu_t *emu_cpu = &cpus[0];
const struct emu_arch emu_arch = { bfd_mach_am33_2 };
const struct fp_prec_t fp_single_prec = { 0 }, fp_double_prec = { 1 };
int emu_stop;
int trace;
static jmp_buf insn_abort;

#include "isa.inc"

/* ---- flags (op_utils.c) ---- */
static inline void setf(int z, int n, int c, int v)
{
	PSW &= ~(PSW_Z | PSW_N | PSW_C | PSW_V);
	PSW |= (z ? PSW_Z : 0) | (n ? PSW_N : 0) | (c ? PSW_C : 0) | (v ? PSW_V : 0);
}
void genericAdd(uint32_t s, uint32_t r)
{
	uint32_t d = State.regs[r], sum = s + d;
	State.regs[r] = sum;
	setf(sum == 0, sum >> 31, sum < s || sum < d, (~(d ^ s) & (d ^ sum)) >> 31);
}
void genericSub(uint32_t s, uint32_t r)
{
	uint32_t d = State.regs[r], diff = d - s;
	State.regs[r] = diff;
	setf(diff == 0, diff >> 31, s > d, ((d ^ s) & (d ^ diff)) >> 31);
}
void genericCmp(uint32_t l, uint32_t r)
{
	uint32_t v = r - l;
	setf(v == 0, v >> 31, l > r, ((r ^ l) & (r ^ v)) >> 31);
}
void genericOr(uint32_t s, uint32_t r) { State.regs[r] |= s; setf(State.regs[r] == 0, State.regs[r] >> 31, 0, 0); }
void genericXor(uint32_t s, uint32_t r) { State.regs[r] ^= s; setf(State.regs[r] == 0, State.regs[r] >> 31, 0, 0); }
void genericBtst(uint32_t l, uint32_t r) { uint32_t t = l & r; setf(t == 0, t >> 31, 0, 0); }

/* ---- FPU on host doubles; FP exception traps are not modelled ---- */
static double rdv(const void *r, const struct fp_prec_t *o)
{
	if (!o->dbl) return bits2f(*(const uint32_t *)r);
	const dword *d = r;
	uint64_t b = (uint64_t)d->high << 32 | d->low;
	double x; memcpy(&x, &b, 8); return x;
}
static void wrv(double x, void *r, const struct fp_prec_t *o)
{
	if (!o->dbl) { *(uint32_t *)r = f2bits((float)x); return; }
	uint64_t b; memcpy(&b, &x, 8);
	((dword *)r)->low = b; ((dword *)r)->high = b >> 32;
}
void fpu_disabled_exception(int a, int b, uint32_t cia) { (void)a; (void)b; emu_abort(cia, "FPU disabled exception"); }
void fpu_unimp_exception(int a, int b, uint32_t cia) { (void)a; (void)b; emu_abort(cia, "unimplemented FPU insn"); }
void fpu_rsqrt(int a, int b, uint32_t c, const void *i, void *o, const struct fp_prec_t *p) { (void)a; (void)b; (void)c; wrv(1.0 / sqrt(rdv(i, p)), o, p); }
void fpu_sqrt(int a, int b, uint32_t c, const void *i, void *o, const struct fp_prec_t *p) { (void)a; (void)b; (void)c; wrv(sqrt(rdv(i, p)), o, p); }
void fpu_cmp(int a, int b, uint32_t c, const void *i1, const void *i2, const struct fp_prec_t *p)
{
	(void)a; (void)b; (void)c;
	double m = rdv(i1, p), n = rdv(i2, p);
	FPCR &= ~(EC_MASK | FCC_MASK);
	/* GDB: cmp2fcc(sim_fpu_cmp(m, n)) classifies m - n */
	if (isnan(m) || isnan(n)) FPCR |= FCC_U;
	else if (m < n) FPCR |= FCC_L;
	else if (m > n) FPCR |= FCC_G;
	else FPCR |= FCC_E;
}
#define FOP2(name, expr) \
	void name(int a, int b, uint32_t c, const void *i1, const void *i2, void *o, const struct fp_prec_t *p) \
	{ (void)a; (void)b; (void)c; double m = rdv(i1, p), n = rdv(i2, p); FPCR &= ~EC_MASK; wrv(expr, o, p); }
FOP2(fpu_add, m + n)
FOP2(fpu_sub, m - n)
FOP2(fpu_mul, m * n)
FOP2(fpu_div, m / n)
#define FOP3(name, expr) \
	void name(int a, int b, uint32_t c, const void *i1, const void *i2, const void *i3, void *o, const struct fp_prec_t *p) \
	{ (void)a; (void)b; (void)c; double m = rdv(i1, p), n = rdv(i2, p), q = rdv(i3, p); FPCR &= ~EC_MASK; wrv(expr, o, p); }
FOP3(fpu_fmadd, m * n + q)
FOP3(fpu_fmsub, m * n - q)
FOP3(fpu_fnmadd, -(m * n) - q)
FOP3(fpu_fnmsub, -(m * n) + q)

/* ---- traps ---- */
void logmsg(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

void emu_abort(uint32_t cia, const char *fmt, ...)
{
	va_list ap;
	fprintf(stderr, "cpu%d abort at %08x: ", emu_cpu->id, cia);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	emu_stop = 1;
	longjmp(insn_abort, 1);
}

void program_interrupt(int sd, int cpu, uint32_t cia, int sig)
{
	(void)sd; (void)cpu;
	emu_trap(sig == SIM_SIGILL ? EMU_TRAP_ILLEGAL : EMU_TRAP_BREAK, sig, cia, cia);
	longjmp(insn_abort, 1);
}

uint32_t emu_trap(int kind, int n, uint32_t cia, uint32_t next)
{
	static const char *k[] = { "trap", "syscall", "illegal", "break" };
	logmsg("cpu%d %s %d at %08x\n", emu_cpu->id, k[kind], n, cia);
	cpu_dump(emu_cpu);
	emu_stop = 1;
	return next;
}

/* ---- decode cache: entries are validated against the live bytes, so
 * code copied or patched at run time needs no invalidation ---- */
#define DC_BITS 20
typedef struct { uint32_t pc; uint8_t len, call, hook; uint8_t b[8]; emu_insn_fn fn; } dce_t;
static dce_t *dcache;

int cpu_decode(uint32_t pc, emu_insn_fn *fn, uint8_t *bytes)
{
	for (int i = 0; i < 8; i++) bytes[i] = mem_rd(pc + i, 1);
	return isa_decode(bytes, fn);
}

const char *cpu_insn_name(emu_insn_fn fn) { return isa_name(fn); }

void cpu_dump(cpu_t *c)
{
	static const char *n[] = { "d0", "d1", "d2", "d3", "a0", "a1", "a2", "a3", "sp", "pc", "mdr", "psw", "lir", "lar", "mdrq" };
	fprintf(stderr, "cpu%d icount=%llu\n", c->id, (unsigned long long)c->icount);
	for (int i = 0; i < 15; i++)
		fprintf(stderr, "  %-4s %08x%s", n[i], c->regs[i], i % 5 == 4 ? "\n" : "");
	for (int i = 0; i < 8; i++)
		fprintf(stderr, "  e%-3d %08x%s", i, c->regs[REG_E0 + i], i % 4 == 3 ? "\n" : "");
}

/* MN103 interrupt controller, per core: GxICR at 0x8900 + 4*g (16-bit):
 * LV [14:12], IE [11:8], IR [7:4], ID [3:0] (reads IR & IE). On a write the
 * ID nibble of the data is the mask of IR bits that take the written value.
 * IAGR (0x8A00) reads the best pending group * 4; IVARn (0x8000 + 4n) holds
 * the low half of the level-n vector. */
#define NGROUP 64
static inline uint16_t *icr(cpu_t *c, int g) { return &c->sysreg[(0x900 + 4 * g) / 2]; }

void irq_update(cpu_t *c)
{
	uint32_t best = 7, grp = 0;
	for (int g = 0; g < NGROUP; g++) {
		uint16_t v = *icr(c, g);
		if (((v >> 4) & (v >> 8) & 0xf) && ((v >> 12) & 7) < best) {
			best = (v >> 12) & 7;
			grp = g;
		}
	}
	c->irq_level = best;
	c->irq_group = grp;
}

void irq_request(int cpu, int group, int sub)
{
	cpu_t *c = &cpus[cpu];
	*icr(c, group) |= 0x10 << sub;
	irq_update(c);
	if (c->irq_level < 7) c->halted = 0;
}

void cpu_start(int cpu, uint32_t pc)
{
	cpu_t *c = &cpus[cpu];
	if (c->running) return;
	logmsg("cpu%d released at %08x\n", cpu, pc);
	c->running = 1;
	c->regs[REG_PC] = pc;
}

static void take_irq(cpu_t *c)
{
	cpu_t *s = emu_cpu;
	emu_cpu = c;
	uint32_t lv = c->irq_level;
	uint32_t sp = SP - 8;
	store_word(sp + 4, PC);
	store_word(sp, PSW);
	SP = sp;
	PSW = (PSW & ~(PSW_IE | PSW_LM)) | (lv << 8);
	PC = c->vbase | c->sysreg[lv * 2];
	c->halted = 0;
	emu_cpu = s;
}

static inline int irq_ok(cpu_t *c)
{
	uint32_t psw = c->regs[REG_PSW];
	return c->irq_level < 7 && (psw & PSW_IE) && c->irq_level < ((psw >> 8) & 7);
}

/* -c: log each function the first time it is called */
int trace_calls;
static uint8_t *seen;
static void note_call(cpu_t *c, uint32_t from, uint32_t to)
{
	if (!seen) seen = calloc(1, 1 << 29);
	if (seen[to >> 3] & (1 << (to & 7))) return;
	seen[to >> 3] |= 1 << (to & 7);
	logmsg("cpu%d call %08x from %08x @%llu\n", c->id, to, from, (unsigned long long)c->icount);
}

/* EMU_CALLS=from,to (seconds of virtual time): log every call made in that
 * window with its first arguments */
static uint64_t calls_from, calls_to = 1;
static void calls_init(void)
{
	const char *s = getenv("EMU_CALLS");
	calls_to = 0;
	if (!s) return;
	char *e;
	calls_from = strtod(s, &e) * 1e9;
	calls_to = *e ? strtod(e + 1, NULL) * 1e9 : ~0ull;
}

static void run_slice(cpu_t *c, uint64_t n)
{
	if (calls_to == 1) calls_init();
	emu_cpu = c;
	if (setjmp(insn_abort)) {
		emu_stop = 1;
		return;
	}
	while (n-- && !emu_stop) {
		if (irq_ok(c)) take_irq(c);
		if (c->halted) return;
		uint32_t pc = PC;
		dce_t *e = &dcache[(pc ^ (pc >> DC_BITS)) & ((1u << DC_BITS) - 1)];
		uint8_t *h = mem_host(pc, 8);
		uint8_t live[8];
		if (!h) {
			for (int i = 0; i < 8; i++) live[i] = mem_rd(pc + i, 1);
			h = live;
		}
		if (e->pc != pc || !e->fn || memcmp(e->b, h, e->len)) {
			memcpy(e->b, h, 8);
			e->pc = pc;
			e->len = isa_decode(e->b, &e->fn);
			e->hook = hle_is_hook(pc);
			e->call = e->len && (!strcmp(isa_name(e->fn), "call") || !strcmp(isa_name(e->fn), "calls"));
			if (!e->len) {
				e->fn = NULL;
				logmsg("cpu%d undecodable insn at %08x: %02x %02x %02x %02x\n", c->id, pc, h[0], h[1], h[2], h[3]);
				cpu_dump(c);
				emu_stop = 1;
				return;
			}
		}
		if (e->hook && hle_check(c)) continue;
		if (trace) logmsg("cpu%d %08x %s\n", c->id, pc, isa_name(e->fn));
		PC = e->fn(e->b, pc);
		c->icount++;
		if (PC == pc) { /* branch to self: the RTOS idle loop (0x7D9A730B) */
			c->halted = 1;
			return;
		}
		if (e->call && trace_calls) note_call(c, pc, PC);
		if (e->call && calls_to && emu_ns >= calls_from && emu_ns < calls_to)
			logmsg("cpu%d call %08x from %08x d0 %x d1 %x d2 %x a0 %x t=%.4f\n", c->id, PC, pc,
			       c->regs[REG_D0], c->regs[REG_D0 + 1], c->regs[REG_D0 + 2], c->regs[REG_A0], emu_ns / 1e9);
	}
}

#define SLICE 2000
/* budget: instructions per core; tlimit: virtual nanoseconds (0 = none). A
 * halted core waits for an interrupt; when all are halted, virtual time jumps
 * to the next timer event instead of spinning. */
void cpu_run(uint64_t budget, uint64_t tlimit)
{
	if (!dcache) dcache = calloc(1u << DC_BITS, sizeof *dcache);
	uint64_t done = 0;
	while (!emu_stop && done < budget && (!tlimit || emu_ns < tlimit)) {
		int busy = 0;
		for (int i = 0; i < NCPU && !emu_stop; i++)
			if (cpus[i].running) {
				onchip_select(i);
				run_slice(&cpus[i], SLICE);
				busy |= !cpus[i].halted;
			}
		done += SLICE;
		if (busy) {
			soc_tick(SLICE);
		} else {
			uint64_t next = soc_next_event();
			if (next > emu_ns) emu_ns = next;
			soc_tick(0);
		}
	}
}
