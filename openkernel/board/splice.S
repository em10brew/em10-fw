/* The splice: where the camera's own boot hands this kernel the machine.
 *
 * `c_start` ends with `call 0x7D9A008C,[],0`, and 0x7D9A008C is a bare `jmp`
 * into the stock kernel's per-core start.  Changing that one instruction
 * hands the machine over with everything c_start did — clocks, the MMU
 * windows, the caches, the section copy out of flash, the on-chip SRAM page,
 * the first 28 interrupt registrations — already done.  CPU1 and CPU2 reach
 * the stock kernel the same way, through a `jmp` of their own at the end of
 * their boot paths, and those are patched too: they are released by c_start
 * long before the hand-off (CPU1 gets there at t=0.4 ms, CPU0 at 2.8 ms), so
 * this kernel inherits them mid-boot rather than starting them.
 *
 * The three `jmp`s are sections placed at those addresses, so tools/splice.py
 * writes them with the rest of the image and the linker works out each
 * displacement.  See notes/openkernel.md. */
#include "splice.h"

	.section .splice.cpu0,"ax"
	.global _splice_jmp_cpu0
_splice_jmp_cpu0:				/* 0x7D9A008C, from c_start */
	jmp _splice_start

	.section .splice.cpu1,"ax"
	.global _splice_jmp_cpu1
_splice_jmp_cpu1:				/* 0x7D999448, CPU1's boot path */
	jmp _splice_wait

	.section .splice.cpu2,"ax"
	.global _splice_jmp_cpu2
_splice_jmp_cpu2:				/* 0x7D999844, CPU2's boot path */
	jmp _splice_wait

/* CPU0, with c_start's stack.  Nothing of what the standalone entry does
 * (board/start.S) is needed except this kernel's own stack and the .bss
 * clear: .bss is the uncached alias of block 00 padding, which the camera's
 * boot neither loads nor touches. */
	.text
	.global _splice_start
_splice_start:
	and 0xf0ff,psw			/* interrupts off, level mask 0 */
	mov _boot_stack_top,a0
	mov a0,sp

	mov _bss_start,a0
	mov _bss_end,a1
	clr d0
1:	cmp a1,a0
	beq 2f
	mov d0,(a0)
	inc4 a0
	bra 1b

2:	add -12,sp
	call _ksplice_main,[],0
3:	bra 3b

/* CPU1 and CPU2, each already running when it gets here — and that is early:
 * CPU1 reaches this at t=0.4 ms, CPU0 hands over at 2.8 ms.  So the wait
 * cannot be in .text, which c_start has not loaded out of flash yet at that
 * point (the first run of this splice ran four instructions of unloaded
 * padding on CPU1 and died on a misaligned write).  It goes in the stock
 * kernel's own code instead, in the gap between the hand-off at 0x7D9A008C
 * and the lowest entry point, which the camera's boot loads before it
 * releases these two cores.
 *
 * Its own stack comes after the wait, because the one it arrives on belongs
 * to the camera's boot path and is only safe to leave behind once CPU0 is
 * done with its own boot. */
	.section .splice.wait,"ax"
	.global _splice_wait
_splice_wait:
	and 0xf0ff,psw
	mov _ulSpliceGo,a0
	mov SPLICE_GO,d1
4:	mov (a0),d0
	cmp d1,d0
	bne 4b

	mov (0x8050),d0
	asl 11,d0			/* core * 0x800 */
	mov _sec_stacks,a0
	add d0,a0
	add 0x800,a0
	mov a0,sp
	add -12,sp
	call _vPortSecondaryStart,[],0
5:	bra 5b
