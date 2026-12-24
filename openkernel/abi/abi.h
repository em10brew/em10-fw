/* The stock kernel's ABI, so the camera's own code can call this kernel.
 *
 * Nothing in the camera calls its kernel by name: the callers are compiled
 * with the service call's address in them (notes/rtos.md lists the ones
 * found).  So the open kernel puts a thunk at each of those addresses, in the
 * register convention the camera's compiler used, and the thunk calls the
 * µITRON layer.  `abi/abi.S` has the thunks and the linker script places
 * them; this is the C half.
 *
 * The convention, read off the firmware's own call sites and confirmed
 * against the ISA manual's CALL/RET: arguments go in d0, d1, a0, a1 and then
 * on the stack from the caller's sp+4 (sp+0 is where CALL puts the return
 * address), and a callee entered by `call f,[regs],imm` must return with
 * `ret [regs],imm` because the call instruction did the saving.  So each
 * thunk's frame is the one the call sites specify, and its caller's first
 * stack word is at imm+4 from the thunk's own sp. */
#ifndef ABI_H
#define ABI_H

#include <stdint.h>

/* What a thunk hands the shim: the four argument registers and the first
 * stack word, in the stock convention's order. */
struct abi_args {
	uint32_t d0, d1, a0, a1, s0;
};

/* The shims, one per entry point, each returning what the stock call returns
 * in d0. */
uint32_t abi_set_flg(struct abi_args *a);
uint32_t abi_wai_flg(struct abi_args *a);
uint32_t abi_wai_sem(struct abi_args *a);
uint32_t abi_get_tid(struct abi_args *a);
uint32_t abi_iset_flg(struct abi_args *a);
uint32_t abi_sns_ctx(struct abi_args *a);
uint32_t abi_clr_flg(struct abi_args *a);
uint32_t abi_twai_flg(struct abi_args *a);
uint32_t abi_sig_sem(struct abi_args *a);
uint32_t abi_twai_sem(struct abi_args *a);
uint32_t abi_tsnd_mbf(struct abi_args *a);
uint32_t abi_trcv_mbf(struct abi_args *a);
uint32_t abi_acre_flg(struct abi_args *a);
uint32_t abi_acre_sem(struct abi_args *a);
uint32_t abi_acre_mbf(struct abi_args *a);
uint32_t abi_del_mbf(struct abi_args *a);
uint32_t abi_del_sem(struct abi_args *a);
uint32_t abi_del_tsk(struct abi_args *a);
uint32_t abi_get_tim(struct abi_args *a);
uint32_t abi_iwup_tsk(struct abi_args *a);
uint32_t abi_isig_sem(struct abi_args *a);
uint32_t abi_isig_sem2(struct abi_args *a);
uint32_t abi_sus_tsk(struct abi_args *a);
uint32_t abi_wup_tsk(struct abi_args *a);
uint32_t abi_acre_dtq(struct abi_args *a);
uint32_t abi_trcv_dtq(struct abi_args *a);
uint32_t abi_ipsnd_dtq(struct abi_args *a);
uint32_t abi_acre_tsk(struct abi_args *a);
uint32_t abi_act_tsk(struct abi_args *a);
uint32_t abi_chg_pri(struct abi_args *a);
uint32_t abi_isig_tim(struct abi_args *a);
uint32_t abi_dis_dsp(struct abi_args *a);
uint32_t abi_ena_dsp(struct abi_args *a);
uint32_t abi_sns_dsp(struct abi_args *a);
uint32_t abi_dly_tsk(struct abi_args *a);
uint32_t abi_exd_tsk(struct abi_args *a);
uint32_t abi_ext_tsk(struct abi_args *a);
uint32_t abi_irq_register(struct abi_args *a);

/* The descriptor the firmware's own irq_register takes in a0. */
struct abi_irq_desc {
	uint32_t level;             /* clamped to 6, as the firmware clamps it */
	void (*fn)(void);           /* handlers take no arguments */
};

/* Writes the `jmp` into on-chip SRAM at each of the three entry points the
 * stock kernel keeps there; call it before anything can reach them. */
void abi_init(void);

/* The stock-convention callers in abi/abi.S, which is how the self-test
 * reaches a thunk the way the camera's code would: each sets the registers
 * and the stack word from the block and calls the entry point's literal
 * address with the frame that address's call sites use. */
uint32_t abi_stock_set_flg(struct abi_args *a);
uint32_t abi_stock_wai_flg(struct abi_args *a);
uint32_t abi_stock_wai_sem(struct abi_args *a);
uint32_t abi_stock_get_tid(struct abi_args *a);
uint32_t abi_stock_iset_flg(struct abi_args *a);
uint32_t abi_stock_sns_ctx(struct abi_args *a);
uint32_t abi_stock_clr_flg(struct abi_args *a);
uint32_t abi_stock_twai_flg(struct abi_args *a);
uint32_t abi_stock_sig_sem(struct abi_args *a);
uint32_t abi_stock_twai_sem(struct abi_args *a);
uint32_t abi_stock_tsnd_mbf(struct abi_args *a);
uint32_t abi_stock_trcv_mbf(struct abi_args *a);
uint32_t abi_stock_acre_flg(struct abi_args *a);
uint32_t abi_stock_acre_sem(struct abi_args *a);
uint32_t abi_stock_acre_mbf(struct abi_args *a);
uint32_t abi_stock_del_mbf(struct abi_args *a);
uint32_t abi_stock_del_sem(struct abi_args *a);
uint32_t abi_stock_del_tsk(struct abi_args *a);
uint32_t abi_stock_get_tim(struct abi_args *a);
uint32_t abi_stock_iwup_tsk(struct abi_args *a);
uint32_t abi_stock_isig_sem(struct abi_args *a);
uint32_t abi_stock_isig_sem2(struct abi_args *a);
uint32_t abi_stock_sus_tsk(struct abi_args *a);
uint32_t abi_stock_wup_tsk(struct abi_args *a);
uint32_t abi_stock_acre_dtq(struct abi_args *a);
uint32_t abi_stock_trcv_dtq(struct abi_args *a);
uint32_t abi_stock_ipsnd_dtq(struct abi_args *a);
uint32_t abi_stock_acre_tsk(struct abi_args *a);
uint32_t abi_stock_act_tsk(struct abi_args *a);
uint32_t abi_stock_chg_pri(struct abi_args *a);
uint32_t abi_stock_isig_tim(struct abi_args *a);
uint32_t abi_stock_dis_dsp(struct abi_args *a);
uint32_t abi_stock_ena_dsp(struct abi_args *a);
uint32_t abi_stock_sns_dsp(struct abi_args *a);
uint32_t abi_stock_dly_tsk(struct abi_args *a);
uint32_t abi_stock_exd_tsk(struct abi_args *a);
uint32_t abi_stock_ext_tsk(struct abi_args *a);
uint32_t abi_stock_irq_register(struct abi_args *a);

void abi_selftest(void);

/* What a trap stub reports (abi/traps.S, generated by tools/ksurface.py):
 * the entry point the camera's code called, its arguments in the stock
 * convention and the call site.  Logged once per address, after which the
 * call answers E_OK so the boot carries on and names the next one. */
struct abi_trap_args {
	uint32_t d0, d1, a0, a1, s0, ret;
};

uint32_t abi_trap(uint32_t addr, struct abi_trap_args *a);
void abi_trap_summary(void);
void abi_trap_tick(void);

#endif
