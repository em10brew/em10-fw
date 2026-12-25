/* E-M10 (TruePic VII) system emulator: shared declarations.
 * The ISA bodies in isa.inc are GDB's sim/mn10300 .igen code; the macros
 * below are the interface those bodies expect (State, PC, load_word …). */
#ifndef EMU_H
#define EMU_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef uint32_t reg_t;
typedef struct { uint32_t low, high; } dword;

#define NCPU 3

typedef struct cpu {
	reg_t regs[32];
	union { reg_t fs[32]; dword fd[16]; } fpregs;
	int id;
	int running;          /* released from reset */
	int halted;           /* sleep/halt until an interrupt */
	uint64_t icount;
	uint32_t irq_level;   /* level of the best pending group, 7 = none */
	uint32_t irq_group;   /* that group (IAGR reads group * 4) */
	uint32_t vbase;       /* upper half of interrupt vectors (per core) */
	uint16_t sysreg[0x800]; /* per-core 0x8000..0x8FFF special registers, 16-bit view */
} cpu_t;

extern cpu_t cpus[NCPU];
extern cpu_t *emu_cpu;
#define State (*emu_cpu)

#define PC  (State.regs[REG_PC])
#define SP  (State.regs[REG_SP])
#define PSW (State.regs[11])
#define LSBIT(n) (1u << (n))
#define LSMASK(h, l) ((uint32_t)((((uint64_t)1 << ((h) - (l) + 1)) - 1) << (l)))
#define PSW_Z 0x1
#define PSW_N 0x2
#define PSW_C 0x4
#define PSW_V 0x8
#define PSW_IE LSBIT(11)
#define PSW_LM LSMASK(10, 8)
#define PSW_FE LSBIT(20)
#define FPU_DISABLED !(PSW & PSW_FE)

#define REG_D0 0
#define REG_A0 4
#define REG_SP 8
#define REG_PC 9
#define REG_MDR 10
#define REG_PSW 11
#define REG_LIR 12
#define REG_LAR 13
#define REG_MDRQ 14
#define REG_E0 15
#define REG_SSP 23
#define REG_MSP 24
#define REG_USP 25
#define REG_MCRH 26
#define REG_MCRL 27
#define REG_MCVF 28
#define REG_FPCR 29
#define FPCR (State.regs[REG_FPCR])

#define FCC_MASK LSMASK(21, 18)
#define EC_MASK LSMASK(14, 10)
#define EE_MASK LSMASK(9, 5)
#define EF_MASK LSMASK(4, 0)
#define FPCR_MASK (FCC_MASK | EC_MASK | EE_MASK | EF_MASK)
#define FCC_L LSBIT(21)
#define FCC_G LSBIT(20)
#define FCC_E LSBIT(19)
#define FCC_U LSBIT(18)

#define XS2FS(X, S) State.fpregs.fs[((X << 4) | (S))]
#define AS2FS(A, S) State.fpregs.fs[((A << 2) | (S))]
#define Xf2FD(X, f) State.fpregs.fd[((X << 3) | (f))]

/* sim_fpu stand-in: host double. */
typedef double sim_fpu;
static inline float bits2f(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
static inline uint32_t f2bits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
#define FS2FPU(FS, F) ((F) = bits2f(FS))
#define FPU2FS(F, FS) ((FS) = f2bits((float)(F)))
#define sim_fpu_abs(o, i) (*(o) = fabs(*(i)))
#define sim_fpu_neg(o, i) (*(o) = -*(i))

struct fp_prec_t { int dbl; };
extern const struct fp_prec_t fp_single_prec, fp_double_prec;
#define FP_SINGLE (&fp_single_prec)
#define FP_DOUBLE (&fp_double_prec)

#define SD 0
#define CPU 0
#define SD_ 0
enum { bfd_mach_mn10300, bfd_mach_am33, bfd_mach_am33_2 };
struct emu_arch { int mach; };
extern const struct emu_arch emu_arch;
#define STATE_ARCHITECTURE(sd) (&emu_arch)
enum { SIM_SIGILL = 4, SIM_SIGTRAP = 5, SIM_SIGFPE = 8 };

#define EXTEND4(x) ((uint32_t)(((int32_t)((x) << 28)) >> 28))
#define EXTEND8(x) ((uint32_t)(int32_t)(int8_t)(x))
#define EXTEND16(x) ((uint32_t)(int32_t)(int16_t)(x))
#define EXTEND24(x) ((uint32_t)(((int32_t)((x) << 8)) >> 8))
#define EXTEND32(x) ((uint32_t)(x))
#define FETCH32(a, b, c, d) ((a) + ((b) << 8) + ((c) << 16) + ((uint32_t)(d) << 24))
#define FETCH24(a, b, c) ((a) + ((b) << 8) + ((c) << 16))
#define FETCH16(a, b) ((a) + ((b) << 8))

/* memory */
uint32_t mem_rd(uint32_t a, int size);
void mem_wr(uint32_t a, uint32_t v, int size);
void mem_wwatch_init(void);
uint8_t *mem_host(uint32_t a, uint32_t len); /* NULL unless plain RAM */
/* The CPU's own data accesses. The MN103S requires word accesses on a
 * multiple of 4 and half-words on a multiple of 2 (ISA manual, data types);
 * em10emu reports every misaligned one, since the camera does not do the
 * byte-exact access it performs here. Instruction fetch is byte-wise. */
void mem_misaligned(uint32_t a, int size, int wr);
#define CPU_ALIGN(A, N, W) ((A) & ((N) - 1) ? mem_misaligned((A), (N), (W)) : (void)0)
#define load_byte(A) mem_rd((A), 1)
#define load_half(A) (CPU_ALIGN((A), 2, 0), mem_rd((A), 2))
#define load_word(A) (CPU_ALIGN((A), 4, 0), mem_rd((A), 4))
#define store_byte(A, D) mem_wr((A), (D), 1)
#define store_half(A, D) (CPU_ALIGN((A), 2, 1), mem_wr((A), (D), 2))
#define store_word(A, D) (CPU_ALIGN((A), 4, 1), mem_wr((A), (D), 4))
static inline dword load_dword_(uint32_t a) { dword d = { mem_rd(a, 4), mem_rd(a + 4, 4) }; return d; }
#define load_dword(A) load_dword_(A)
#define store_dword(A, D) do { dword d_ = (D); mem_wr((A), d_.low, 4); mem_wr((A) + 4, d_.high, 4); } while (0)

typedef struct {
	const char *name;
	uint32_t base, size;
	uint32_t (*rd)(void *ctx, uint32_t off, int size);
	void (*wr)(void *ctx, uint32_t off, uint32_t v, int size);
	void *ctx;
} mmio_t;
void mem_map_ram(uint32_t base, uint32_t size, uint8_t *host, const char *name);
void mem_map_io(const mmio_t *io);
uint8_t *mem_alloc(uint32_t size);

/* flags */
void genericAdd(uint32_t source, uint32_t destReg);
void genericSub(uint32_t source, uint32_t destReg);
void genericCmp(uint32_t l, uint32_t r);
void genericOr(uint32_t source, uint32_t destReg);
void genericXor(uint32_t source, uint32_t destReg);
void genericBtst(uint32_t l, uint32_t r);

void fpu_disabled_exception(int, int, uint32_t);
void fpu_unimp_exception(int, int, uint32_t);
void fpu_rsqrt(int, int, uint32_t, const void *, void *, const struct fp_prec_t *);
void fpu_sqrt(int, int, uint32_t, const void *, void *, const struct fp_prec_t *);
void fpu_cmp(int, int, uint32_t, const void *, const void *, const struct fp_prec_t *);
void fpu_add(int, int, uint32_t, const void *, const void *, void *, const struct fp_prec_t *);
void fpu_sub(int, int, uint32_t, const void *, const void *, void *, const struct fp_prec_t *);
void fpu_mul(int, int, uint32_t, const void *, const void *, void *, const struct fp_prec_t *);
void fpu_div(int, int, uint32_t, const void *, const void *, void *, const struct fp_prec_t *);
void fpu_fmadd(int, int, uint32_t, const void *, const void *, const void *, void *, const struct fp_prec_t *);
void fpu_fmsub(int, int, uint32_t, const void *, const void *, const void *, void *, const struct fp_prec_t *);
void fpu_fnmadd(int, int, uint32_t, const void *, const void *, const void *, void *, const struct fp_prec_t *);
void fpu_fnmsub(int, int, uint32_t, const void *, const void *, const void *, void *, const struct fp_prec_t *);

enum { EMU_TRAP_TRAP, EMU_TRAP_SYSCALL, EMU_TRAP_ILLEGAL, EMU_TRAP_BREAK };
uint32_t emu_trap(int kind, int n, uint32_t cia, uint32_t next);
void program_interrupt(int sd, int cpu, uint32_t cia, int sig);
#define sim_engine_abort(sd, cpu, cia, ...) emu_abort(cia, __VA_ARGS__)
void emu_abort(uint32_t cia, const char *fmt, ...) __attribute__((noreturn));

typedef uint32_t (*emu_insn_fn)(const uint8_t *b, uint32_t cia);

/* cpu.c */
int cpu_decode(uint32_t pc, emu_insn_fn *fn, uint8_t *bytes);
const char *cpu_insn_name(emu_insn_fn fn);
void cpu_run(uint64_t budget, uint64_t tlimit);
uint64_t soc_next_event(void);
uint64_t timer_next_event(void);
uint64_t adc_next_event(void);
void irq_update(cpu_t *c);
void irq_eval(cpu_t *c);
void irq_set(int irq, int on);
void intc_init(void);
void timer_tick(void);
void adc_init(void);
void gpio_init(void);
void mec_init(void);
void stb_init(void);
void stb_xcontact(void);
void img_init(void);
void img_tick(void);
uint64_t img_next_event(void);
void img_exposed(void);
void img_readout(uint32_t dst, uint32_t units);
void img_job(int cpu, uint32_t par);
int img_codec(const uint32_t *ipu, uint64_t lat);
void img_start(int cpu, const uint32_t *ipu, int side, uint64_t lat);
void mec_tick(void);
uint64_t mec_next_event(void);
int lens_present(void);   /* EMU_LENS */
void lens_init(void);
void lens_tick(void);
uint64_t lens_next_event(void);
void lens_ring(int n);
void lens_zoom(int n);
void fe_init(void);
void fe_tick(void);
uint64_t fe_next_event(void);
void dcon_init(void);
void sd_init(void);
int sd_present(void);
void sd_card_irq(void);  /* look at the Wi-Fi chip's interrupt again */
void wlan_init(void);
int wlan_present(void);
int wlan_irq(void);
int wlan_cmd(int idx, uint32_t arg, uint32_t *rsp);
void wlan_data(uint8_t *b, uint32_t n, int write);
void wlan_tick(void);
uint64_t wlan_next_event(void);
void eng_init(void);
void eng_tick(void);
void eng_frame(void);
uint64_t eng_next_event(void);
void dcon_tick(void);
void ipu_init(void);
void mem_read_block(uint32_t a, uint8_t *buf, uint32_t n);
uint32_t dcon_reg(uint32_t off);
void sio_type(const char *text);
extern int ui_on;
void ui_init(void);
void ui_tick(void);
uint64_t ui_next_event(void);
void ipu_tick(void);
uint64_t ipu_next_event(void);
uint64_t dcon_next_event(void);
void fe_dump(void);
void intc_dump(void);
void sio_init(void);
void sio_rx_push(int ch, uint8_t b);
void alex_frame_reset(void);
void alex_request(int level);
void sio_script(const char *path);
void sio_tick(void);
uint64_t sio_next_event(void);
void gpio_set(int pin, int level);
void gpio_tick(void);
uint64_t gpio_next_event(void);
void adc_tick(void);
extern uint64_t emu_ns;
void irq_request(int cpu, int group, int sub);
void cpu_start(int cpu, uint32_t pc);
void cpu_dump(cpu_t *c);
extern int emu_stop;
extern int trace, trace_calls;

/* soc.c */
void soc_init(void);
void onchip_select(int cpu);
void soc_set_pwrheld(int mask);   /* power/wake inputs at 0x98E00058.. */
int soc_get_pwrheld(void);
void soc_tick(uint64_t cycles);
uint32_t sysreg_rd(cpu_t *c, uint32_t off, int size);
void sysreg_wr(cpu_t *c, uint32_t off, uint32_t v, int size);

void nand_init(const char *path);
void nand_program(uint32_t page, const uint8_t *data, uint32_t npages);
int hle_boot(void);      /* EMU_BOOT: start in the boot loader, not block 00 */
void hle_boot_load(void);
void hle_flash_save(void); /* EMU_FLASH_OUT, at exit */
void hle_init(const char *dissected, const char *bin);
int hle_is_hook(uint32_t pc);
int hle_check(cpu_t *c);
void hle_load_files(void);
void hle_key_override(uint32_t code);
void hle_post_override(uint32_t ev); /* next OK press posts this whole event */
void hle_sdk_override(uint32_t press, uint32_t release); /* next OK as other SDK events */ /* next `app key o` posts this key code */
uint32_t hle_image_rd(uint32_t vma, int size); /* block 00 bytes from flash */ /* EMU_LOAD, after the firmware is in RAM */
int hle_dump_record(const char *name, uint32_t addr, uint8_t *out, uint32_t n);

void logmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#endif
