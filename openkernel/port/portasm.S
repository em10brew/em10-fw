/* Context switching for MN103S (AM32), three cores.
 *
 * A context is the frame the hardware and `movm` build between them.  On an
 * interrupt the core pushes PSW then PC (SP then points at the PSW word), and
 * `movm [other,d2,d3,a2,a3],(sp)` pushes, from the top down, d2 d3 a2 a3 d0
 * d1 a0 a1 mdr lir lar and one word it skips on the way back.  So the whole
 * frame is 14 words and `movm (sp),[...]` followed by `rti` restores it:
 *
 *   +0x00 (skipped)  +0x04 lar  +0x08 lir  +0x0c mdr  +0x10 a1  +0x14 a0
 *   +0x18 d1  +0x1c d0  +0x20 a3  +0x24 a2  +0x28 d3  +0x2c d2
 *   +0x30 PSW  +0x34 PC
 *
 * pxCurrentTCBs[core]'s first member is pxTopOfStack, so a switch is a couple
 * of loads and a store.  Every core runs this same vector and finds itself
 * through its own core number at 0x8050.  The C half of the handler runs on
 * the interrupted task's own stack, as it does on most FreeRTOS ports. */

	.section .vectors,"ax"

/* One entry point per interrupt level.  Each saves the context, notes which
 * level it is and joins the common path.  A handler runs with PSW.IE clear,
 * so interrupts of *every* level wait for it to return: nothing nests, and
 * the depth the common path counts is never more than one.  The counting and
 * the outermost-only context park are kept anyway, because they are what
 * turning nesting on would need (notes/openkernel.md says why it is off). */

	.global _vKernelIrqVector0
_vKernelIrqVector0:
	movm [other,d2,d3,a2,a3],(sp)
	mov 0,d2
	bra kvec_common

	.global _vKernelIrqVector1
_vKernelIrqVector1:
	movm [other,d2,d3,a2,a3],(sp)
	mov 1,d2
	bra kvec_common

	.global _vKernelIrqVector2
_vKernelIrqVector2:
	movm [other,d2,d3,a2,a3],(sp)
	mov 2,d2
	bra kvec_common

	.global _vKernelIrqVector3
_vKernelIrqVector3:
	movm [other,d2,d3,a2,a3],(sp)
	mov 3,d2
	bra kvec_common

	.global _vKernelIrqVector4
_vKernelIrqVector4:
	movm [other,d2,d3,a2,a3],(sp)
	mov 4,d2
	bra kvec_common

	.global _vKernelIrqVector5
_vKernelIrqVector5:
	movm [other,d2,d3,a2,a3],(sp)
	mov 5,d2
	bra kvec_common

	.global _vKernelIrqVector6
_vKernelIrqVector6:
	movm [other,d2,d3,a2,a3],(sp)
	mov 6,d2
	bra kvec_common

/* d2 = the level this came in at; everything else is in the frame. */
kvec_common:
	mov (0x8050),d0			/* this core's number */
	asl2 d0
	mov _ulIsrNest,a3
	add d0,a3
	mov (a3),d3
	add 1,d3
	mov d3,(a3)
	cmp 1,d3			/* outermost? */
	bne 1f
	mov _pxCurrentTCBs,a0
	add d0,a0
	mov (a0),a0			/* pxCurrentTCBs[core] */
	mov sp,a1			/* a1 is already in the frame */
	mov a1,(a0)
1:
	add -12,sp			/* GCC's outgoing-argument area */
	mov d2,d0			/* the level, as the first argument */
	call _vKernelIrqHandler,[],0
	add 12,sp
	mov (0x8050),d0
	asl2 d0
	mov _ulIsrNest,a3
	add d0,a3
	mov (a3),d3
	add -1,d3
	mov d3,(a3)
	cmp 0,d3			/* leaving the outermost? */
	bne 2f
	mov _pxCurrentTCBs,a0		/* the handler may have switched it */
	add d0,a0
	mov (a0),a0
	mov (a0),a1
	mov a1,sp
2:
	movm (sp),[other,d2,d3,a2,a3]
	rti

	.text
/* Start this core's first task: load its context and `rti` into it.  Never
 * returns. */
	.global _vPortStartFirstTask
_vPortStartFirstTask:
	mov (0x8050),d0
	asl2 d0
	mov _pxCurrentTCBs,a0
	add d0,a0
	mov (a0),a0
	mov (a0),a1
	mov a1,sp
	movm (sp),[other,d2,d3,a2,a3]
	rti
