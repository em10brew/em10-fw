/* The stock kernel's entry points, as thunks into this one.
 *
 * Each THUNK is a service call the camera's compiled code reaches by its
 * address.  A thunk is entered by `call <addr>,[regs],imm`, which has already
 * pushed the return address at the caller's own sp and saved `regs` at the
 * top of the imm-byte frame it allocated (the ISA manual's CALL/RET), so a
 * thunk must return with exactly the `ret [regs],imm` that address's call
 * sites specify, and may freely use d0, d1, a0, a1 and anything below sp.
 *
 * It packs the stock convention — d0, d1, a0, a1, then the caller's first
 * stack word at imm+4 — into a struct abi_args below its own frame and hands
 * the shim a pointer to it, which is a call GCC's own convention can express
 * in one register.  The 12 bytes under the block are the outgoing-argument
 * area GCC reserves at every call (return address, then two scratch words).
 *
 * See abi/abi.h for the convention and ../notes/openkernel.md for where the
 * addresses and frames come from. */

	.macro BODY name, regs, imm, nstack
	.text
	.global _abi_body_\name
_abi_body_\name:
	add -32,sp
	mov d0,(12,sp)
	mov d1,(16,sp)
	mov a0,(20,sp)
	mov a1,(24,sp)
	.if \nstack
	mov (\imm+36,sp),d0		/* the caller's stack word: imm+4, past our 32 */
	mov d0,(28,sp)
	.endif
	mov sp,a1
	add 12,a1
	mov a1,d0			/* &args, as the shim's first argument */
	call _abi_\name,[],0
	add 32,sp
	ret [\regs],\imm
	.endm

/* A thunk is the five-byte `jmp` at the address the camera's code calls, and
 * the body above somewhere in this kernel's own text.  It is a jump rather
 * than the body itself because the entry points are as little as eight bytes
 * apart (0x7D9A19CA and 0x7D9A19D2), so a body at one of them would bury the
 * next; and because the splice has to put a stub at all 90 of them, answered
 * or trapped (abi/traps.S), inside the same spacing. */
	.macro THUNK name, regs, imm, nstack
	.section .abi.\name,"ax"
	.global _abi_entry_\name
_abi_entry_\name:
	jmp _abi_body_\name
	BODY \name, "\regs", \imm, \nstack
	.endm

/* The three entry points the kernel keeps in on-chip SRAM have no stub in the
 * image: abi_init() writes their `jmp` into SRAM at run time, since on the
 * camera the firmware's own copy of that page lands there first. */
	.macro SRAM_THUNK name, regs, imm, nstack
	BODY \name, "\regs", \imm, \nstack
	.endm

	THUNK acre_dtq,     "d2,a2,a3",    0x14, 0
	THUNK acre_flg,    "d2,a2",        0x10,    0
	THUNK acre_sem,    "d2,a2",        0x10,    0
	THUNK acre_mbf,    "d2,a2,a3",     0x14,    0
	THUNK del_mbf,     "d2,d3,a2,a3",  0x18,    0
	THUNK del_sem,     "d2,d3,a2,a3",  0x14,    0
	THUNK del_tsk,     "",             0x4,    0
	THUNK get_tim,     "a2,a3",        0xc,    0
	THUNK iwup_tsk,    "d2,d3,a2",     0x10,    0
	THUNK isig_sem,    "d2,d3,a2",     0x10,    0
	THUNK isig_sem2,   "d2,d3",        0xc,     0
	THUNK sus_tsk,     "d2,d3,a2,a3",  0x14,    0
	THUNK wup_tsk,     "d2,d3,a2",     0x10,    0
	THUNK acre_tsk,     "d2,a2,a3",    0x14, 0
	THUNK act_tsk,      "d2,d3,a2",    0x10, 0
	THUNK chg_pri,      "d2,d3,a2,a3", 0x18, 0
	THUNK isig_tim,     "a2",          8,    0
	THUNK dis_dsp,      "a2",          0xc,  0
	THUNK ena_dsp,      "a2",          0xc,  0
	THUNK sns_dsp,      "",            0,    0
	THUNK clr_flg,      "d2,d3,a2,a3", 0x14, 0
	THUNK dly_tsk,      "d2,a2,a3",    0x10, 0
	THUNK exd_tsk,      "",            4,    0
	THUNK ext_tsk,      "a2",          8,    0
	THUNK get_tid,      "a2",          4,    0
	THUNK set_flg,      "d2,d3,a2,a3", 0x14, 0
	THUNK wai_flg,      "d2,d3,a2,a3", 0x20, 0
	THUNK wai_sem,      "d2,d3,a2,a3", 0x14, 0
	THUNK sig_sem,      "d2,d3,a2",    0x10, 0
	THUNK trcv_dtq,     "d2,d3,a2,a3", 0x28, 0
	THUNK trcv_mbf,     "d2,d3,a2,a3", 0x20, 0
	THUNK tsnd_mbf,     "d2,d3,a2,a3", 0x28, 0
	THUNK twai_sem,     "d2,d3,a2,a3", 0x18, 0
	THUNK irq_register, "d2,d3,a2,a3", 0x18, 0
	THUNK ipsnd_dtq,  "d2,d3,a2,a3",    0x18,  0
	SRAM_THUNK twai_flg, "d2,d3,a2,a3", 0x28, 1
	SRAM_THUNK iset_flg, "d2,d3,a2,a3", 0x14, 0
	SRAM_THUNK sns_ctx,  "",            0,    0

/* The other direction, for the self-test: call an entry point at its literal
 * address the way the camera's code does.  The target is the `stock_*` symbol
 * the linker script sets to that literal, so the linker computes the
 * displacement: a numeric operand here is read by GAS as the displacement
 * itself and aims the call megabytes away.  The call only reaches code
 * because the thunks are linked where the camera expects them, which is the
 * thing being checked.
 *
 * Each needs an outgoing area of its own, because CALL puts the return
 * address at the caller's sp+0 and our own return address is already sitting
 * there; a stack argument then goes at sp+4, where the stock callers put
 * theirs. */

	.macro STOCK name, regs, imm, nstack
	.text
	.global _abi_stock_\name
_abi_stock_\name:			/* d0 = struct abi_args * */
	mov d0,a1
	add -16,sp
	.if \nstack
	mov (16,a1),d0
	mov d0,(4,sp)
	.endif
	mov (0,a1),d0
	mov (4,a1),d1
	mov (8,a1),a0
	mov (12,a1),a1			/* a1 last: it held the block */
	call stock_\name,[\regs],\imm
	add 16,sp
	ret [],0
	.endm

	STOCK acre_dtq,     "d2,a2,a3",    0x14, 0
	STOCK acre_flg,    "d2,a2",        0x10,    0
	STOCK acre_sem,    "d2,a2",        0x10,    0
	STOCK acre_mbf,    "d2,a2,a3",     0x14,    0
	STOCK del_mbf,     "d2,d3,a2,a3",  0x18,    0
	STOCK del_sem,     "d2,d3,a2,a3",  0x14,    0
	STOCK del_tsk,     "",             0x4,    0
	STOCK get_tim,     "a2,a3",        0xc,    0
	STOCK iwup_tsk,    "d2,d3,a2",     0x10,    0
	STOCK isig_sem,    "d2,d3,a2",     0x10,    0
	STOCK isig_sem2,   "d2,d3",        0xc,     0
	STOCK sus_tsk,     "d2,d3,a2,a3",  0x14,    0
	STOCK wup_tsk,     "d2,d3,a2",     0x10,    0
	STOCK acre_tsk,     "d2,a2,a3",    0x14, 0
	STOCK act_tsk,      "d2,d3,a2",    0x10, 0
	STOCK chg_pri,      "d2,d3,a2,a3", 0x18, 0
	STOCK isig_tim,     "a2",          8,    0
	STOCK dis_dsp,      "a2",          0xc,  0
	STOCK ena_dsp,      "a2",          0xc,  0
	STOCK sns_dsp,      "",            0,    0
	STOCK clr_flg,      "d2,d3,a2,a3", 0x14, 0
	STOCK dly_tsk,      "d2,a2,a3",    0x10, 0
	STOCK exd_tsk,      "",            4,    0
	STOCK ext_tsk,      "a2",          8,    0
	STOCK get_tid,      "a2",          4,    0
	STOCK set_flg,      "d2,d3,a2,a3", 0x14, 0
	STOCK wai_flg,      "d2,d3,a2,a3", 0x20, 0
	STOCK wai_sem,      "d2,d3,a2,a3", 0x14, 0
	STOCK sig_sem,      "d2,d3,a2",    0x10, 0
	STOCK trcv_dtq,     "d2,d3,a2,a3", 0x28, 0
	STOCK trcv_mbf,     "d2,d3,a2,a3", 0x20, 0
	STOCK tsnd_mbf,     "d2,d3,a2,a3", 0x28, 0
	STOCK twai_sem,     "d2,d3,a2,a3", 0x18, 0
	STOCK irq_register, "d2,d3,a2,a3", 0x18, 0
	STOCK ipsnd_dtq,   "d2,d3,a2,a3",    0x18,  0
	STOCK twai_flg,     "d2,d3,a2,a3", 0x28, 1
	STOCK iset_flg,     "d2,d3,a2,a3", 0x14, 0
	STOCK sns_ctx,      "",            0,    0
