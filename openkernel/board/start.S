/* Reset entry.  em10emu starts CPU0 here with the boot loader's stack, the
 * same way the stock firmware's own entry at this address is reached (the
 * SoC's first-stage loader having put the image in DRAM).  Nothing of the
 * camera's firmware is running: this is the whole system. */

	.section .start,"ax"
	.global _start
_start:
	and 0xf0ff,psw			/* interrupts off, level mask 0 */
	mov _boot_stack_top,a0
	mov a0,sp

	mov _bss_start,a0		/* the image holds no .bss */
	mov _bss_end,a1
	clr d0
1:	cmp a1,a0
	beq 2f
	mov d0,(a0)
	inc4 a0
	bra 1b

2:	add -12,sp
	call _kmain,[],0
3:	bra 3b

/* Where CPU1 and CPU2 come out of reset, once core 0 has put this address in
 * the NAND controller's window and set their release bits (board.c).  Each
 * takes its own 2 KiB stack out of _sec_stacks by its core number; core 0's
 * slot is never used, which keeps the indexing plain. */
	.global _vPortSecondaryEntry
_vPortSecondaryEntry:
	and 0xf0ff,psw
	mov (0x8050),d0
	asl 11,d0			/* core * 0x800 */
	mov _sec_stacks,a0
	add d0,a0
	add 0x800,a0
	mov a0,sp
	add -12,sp
	call _vPortSecondaryStart,[],0
4:	bra 4b
