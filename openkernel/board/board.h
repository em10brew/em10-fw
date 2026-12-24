/* TruePic VII board support for the open kernel: the debug console UART, the
 * timer that drives the tick, and the interrupt controller.  Register
 * addresses and semantics all come from the reverse engineering in
 * ../notes/system.md and ../notes/rtos.md; em10emu models each of them. */
#ifndef BOARD_H
#define BOARD_H

#include <stddef.h>
#include <stdint.h>

#define REG(a) (*(volatile uint32_t *)(a))
#define REG16(a) (*(volatile uint16_t *)(a))

/* Debug console: SIO channel 5.  A byte written to +0x18 goes out of the pad
 * the camera's `S_SHELL` prompt comes out of (em10emu prints it as [uart0]). */
#define SIO5_BASE   0x98700000u
#define SIO_TXD     0x18

/* Timer block, channels 0..9.  Channel 0 is the prescaler (192 MHz / 192 =
 * 1 MHz); the rest count its output, wrap at their compare value and raise
 * IRQ 57 + channel. */
#define TIMER_BASE  0x98900000u
#define TIMER_CTRL(ch)  (TIMER_BASE + 4 * (ch))        /* 0x40 reset, 0x80 run */
#define TIMER_CMP(ch)   (TIMER_BASE + 0x28 + 4 * (ch))
#define TIMER_CNT(ch)   (TIMER_BASE + 0x50 + 4 * (ch))
#define TIMER_IEN       (TIMER_BASE + 0x78)            /* bit ch-1 */
#define TIMER_IST       (TIMER_BASE + 0x7C)            /* write 1 to clear */
#define TIMER_IRQ(ch)   (57 + (ch))
#define TICK_CH     1              /* the kernel tick */
#define AUX_CH      2              /* free for anything else */

/* Per-core interrupt block, one per core: +4*irq routes IRQ `irq` to that
 * core at level L as 1 << L, +0x200 + 4*L reads (irq + 1) * 4 for the
 * lowest IRQ pending at level L, and +0x310 / +0x30C set / clear the core's
 * own mailbox bits, which raise its private IRQ 120.  The stock RTOS uses
 * that mailbox for cross-core requests; here it is both the software
 * interrupt a yield needs and the way one core yields another. */
#define NCORES 3
extern const uint32_t board_cpublk[NCORES];
#define CPUBLK_ROUTE(c, irq) (board_cpublk[c] + 4 * (irq))
#define CPUBLK_PEND(c, L)    (board_cpublk[c] + 0x200 + 4 * (L))
#define CPUBLK_MBOX_CLR(c)   (board_cpublk[c] + 0x30C)
#define CPUBLK_MBOX_SET(c)   (board_cpublk[c] + 0x310)
#define CPUBLK_MBOX_PEND(c)  (board_cpublk[c] + 0x308)
#define IRQ_MBOX    120

/* Which mailbox bit a yield uses.  The camera's own IRQ 120 handler
 * (0x7D9C463C and its two per-core copies) reads this very word and owns bits
 * 0 to 5: 0 and 1 and 2 are cross-core notifications it turns into event
 * flags, and 8 / 0x10 / 0x20 are a cross-core *call* arriving from CPU0 /
 * CPU1 / CPU2 (`cpu_call` writes them through the table at 0x7D9F8114).  So a
 * yield takes a bit above all of them and clears nothing else — this kernel
 * raised bit 0 at first, which both ate the camera's own notification and
 * made every yield clear the whole word, and no cross-core call it was
 * handed ever ran. */
#define MBOX_YIELD  0x40u

/* The core's own number, which every core reads at the same address. */
#define CORE_ID_REG 0x8050u
#define board_core_id() (*(volatile uint32_t *)CORE_ID_REG)

/* The hardware test-and-set word.  `bset Dm,(An)` sets bits and reports
 * through Z whether they were already set, and `bclr` clears them; that is
 * what the stock kernel's own cross-core lock is built from (0x47001B6D,
 * reached from set_flg through 0x7D9A7730), using bit 0 of this address.
 * Bits 1 and 2 are this kernel's task and ISR locks, so the two never
 * collide. */
#define HWLOCK      0x8FE00000u
#define LOCK_TASK   0x02u
#define LOCK_ISR    0x04u

/* Releasing the other two cores: their reset vector goes in the NAND
 * controller's register window and bits 24 and 25 of the system
 * controller's 0xD8 let them run. */
#define CPU1_START_PC 0x98D00140u
#define CPU2_START_PC 0x98D00144u
#define SYSCTL_CPUREL 0x988000D8u

/* CPU registers in the core's own 0x8000 page: IVARn at 0x8000 + 4n holds the
 * low half of the level-n vector, 0x801C its base, and GxICR at 0x8900 + 4g
 * is LV[14:12] IE[11:8] IR[7:4] ID[3:0], where a write's ID nibble is the
 * mask of IR bits that take the written value.  A peripheral IRQ routed at
 * level L arrives as IR[0] of group 16 + L. */
#define IVAR(n)     (0x8000u + 4 * (n))
#define IVAR_BASE   0x801Cu
#define GICR(g)     (0x8900u + 4 * (g))
#define NLEVEL      7              /* interrupt levels 0 (highest) .. 6 */
#define NIRQ        122            /* what the firmware's own irq_register takes */
extern char vectors_base[];        /* `_vectors_base` in board/kernel.ld */
#define VECT_BASE   ((uint32_t)vectors_base)
#define KERNEL_LEVEL 4             /* tick and yield both arrive at level 4 */
#define KERNEL_GROUP (16 + KERNEL_LEVEL)

void board_core_init(void);     /* run on each core, by that core */
void board_tick_start(unsigned hz);
void board_timer_start(unsigned ch, unsigned period_us);
void board_timer_stop(unsigned ch);
void board_start_cores(void *entry);

/* Interrupt registration, the facility the firmware installs about a hundred
 * handlers through (its own is `irq_register`, 0x7D9C5AB8, taking the IRQ in
 * d0, the core in d1 and a descriptor in a0).  Any core may register an IRQ
 * for any core: the route lives in the target core's own block, and every
 * core unmasks all seven level groups for itself at init, so nothing has to
 * reach into another core's registers. */
typedef void (*irq_fn)(unsigned irq, void *arg);
void vPortTick(void);                      /* port/port.c */
void board_irq_register(unsigned irq, unsigned core, unsigned level,
                        irq_fn fn, void *arg);
void board_irq_unregister(unsigned irq, unsigned core);
uint32_t board_irq_count(unsigned irq);

/* Call the handler the camera registered for `irq` on this core, if it has
 * one, for an IRQ this kernel claimed for itself: the tick and the mailbox
 * are both lines the camera's own drivers also want.  Nothing outside the
 * splice has a camera to chain to, where it does nothing.  Answers whether
 * there was one to call. */
int board_fw_chain(unsigned irq);
void kputc(char c);
void kputs(const char *s);
void kputu(uint32_t v);
void kputx(uint32_t v);

#endif
