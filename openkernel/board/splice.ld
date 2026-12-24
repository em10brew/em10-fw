/* The spliced image: this kernel inside the camera's own block 00.
 *
 * Nothing here is at the address the standalone build uses, because the
 * camera's code is still in the image and still runs — all that is replaced
 * is the kernel.  So:
 *
 *   - the code goes in a run of the 0xFF padding c_start can be made to load
 *     (0x7DC9D803-0x7DD00000, which `patch.py load-padding` already covers
 *     for the plugin loader);
 *   - the stubs go at the addresses the camera's compiled code calls its
 *     kernel at, over the stock kernel's own code: a thunk where this kernel
 *     answers (abi/abi.S) and a trap where it does not yet (abi/traps.S,
 *     generated);
 *   - .bss — the heap, the task stacks, the ready lists, the locks — goes at
 *     the **uncached alias** of the largest padding run, 0x7E9DB800 onwards,
 *     which is 1.75 MB that c_start never loads and nothing else refers to.
 *     Uncached because three cores share it and no data cache here is
 *     coherent; it needs no clearing by anything but this kernel's entry.
 *
 * tools/splice.py writes the sections into block 00 and checks each stub
 * landed on the address in its own name. */

stock_acre_dtq     = 0x7D9A0127;
stock_acre_flg     = 0x7D9A01E1;
stock_acre_sem     = 0x7D9A0635;
stock_acre_mbf     = 0x7D9A0259;
stock_del_mbf      = 0x7D9A12F3;
stock_del_sem      = 0x7D9A1447;
stock_del_tsk      = 0x7D9A16CE;
stock_get_tim      = 0x7D9A1C58;
stock_iwup_tsk     = 0x7D9A24D4;
stock_isig_sem     = 0x7D9A228E;
stock_isig_sem2    = 0x7D9A2226;
stock_sus_tsk      = 0x7D9A77BB;
stock_wup_tsk      = 0x7D9A8540;

stock_acre_tsk     = 0x7D9A06D3;
stock_act_tsk      = 0x7D9A07DD;
stock_chg_pri      = 0x7D9A0A18;
stock_isig_tim     = 0x7D9A236F;
stock_dis_dsp      = 0x7D9A16D7;
stock_ena_dsp      = 0x7D9A17C7;
stock_sns_dsp      = 0x7D9A6CAE;
stock_clr_flg      = 0x7D9A0C1D;
stock_dly_tsk      = 0x7D9A173B;
stock_exd_tsk      = 0x7D9A19CA;
stock_ext_tsk      = 0x7D9A19D2;
stock_get_tid      = 0x7D9A1C14;
stock_set_flg      = 0x7D9A682B;
stock_wai_flg      = 0x7D9A8314;
stock_wai_sem      = 0x7D9A8454;
stock_sig_sem      = 0x7D9A6935;
stock_trcv_dtq     = 0x7D9A79D4;
stock_trcv_mbf     = 0x7D9A7BA0;
stock_tsnd_mbf     = 0x7D9A7F81;
stock_twai_sem     = 0x7D9A8156;
stock_ipsnd_dtq    = 0x7D9A2122;
stock_irq_register = 0x7D9C5AB8;      /* the camera's own, left in place */
stock_twai_flg     = 0x47001E45;      /* these three in on-chip SRAM, where */
stock_iset_flg     = 0x47001A05;      /* abi_init() writes a jmp at run time */
stock_sns_ctx      = 0x47001B0A;

/* The hand-off points, which are the whole splice: one instruction each. */
splice_cpu0        = 0x7D9A008C;      /* c_start's last call lands here */
splice_cpu1        = 0x7D999448;      /* and CPU1/CPU2's boot paths end here */
splice_cpu2        = 0x7D999844;

PAD_LO  = 0x7DC9E000;                 /* inside the padding run c_start loads */
PAD_HI  = 0x7DD00000;
BSS_LMA = 0x7E9DB800;                 /* the big run: 1.75 MB, never loaded */
BSS_HI  = 0x7EB90FE0;                 /* where block 00 ends */

ENTRY(_splice_start)

SECTIONS
{
	/* The one instruction that hands this kernel the machine, per core. */
	.splice.cpu0 splice_cpu0 : { KEEP(*(.splice.cpu0)) }
	.splice.cpu1 splice_cpu1 : { KEEP(*(.splice.cpu1)) }
	.splice.cpu2 splice_cpu2 : { KEEP(*(.splice.cpu2)) }

	/* Where CPU1 and CPU2 wait: in the stock kernel's own code, between
	 * the hand-off and its lowest entry point (0x7D9A0127), because that
	 * is loaded by the time those cores are released and .text is not. */
	.splice.wait 0x7D9A0094 : { KEEP(*(.splice.wait)) }
	ASSERT(. <= 0x7D9A0127, "the secondary cores' wait overruns into a thunk")

	/* A five-byte `jmp` at every entry point of the stock kernel that the
	 * camera's code calls: the ones this kernel answers, then the traps.
	 * They are jumps because the entry points are as little as eight
	 * bytes apart. */
	.abi.acre_dtq  stock_acre_dtq  : { KEEP(*(.abi.acre_dtq)) }
	.abi.acre_flg  stock_acre_flg  : { KEEP(*(.abi.acre_flg)) }
	.abi.acre_sem  stock_acre_sem  : { KEEP(*(.abi.acre_sem)) }
	.abi.acre_mbf  stock_acre_mbf  : { KEEP(*(.abi.acre_mbf)) }
	.abi.del_mbf   stock_del_mbf   : { KEEP(*(.abi.del_mbf)) }
	.abi.del_sem   stock_del_sem   : { KEEP(*(.abi.del_sem)) }
	.abi.del_tsk   stock_del_tsk   : { KEEP(*(.abi.del_tsk)) }
	.abi.get_tim   stock_get_tim   : { KEEP(*(.abi.get_tim)) }
	.abi.iwup_tsk  stock_iwup_tsk  : { KEEP(*(.abi.iwup_tsk)) }
	.abi.isig_sem  stock_isig_sem  : { KEEP(*(.abi.isig_sem)) }
	.abi.isig_sem2 stock_isig_sem2 : { KEEP(*(.abi.isig_sem2)) }
	.abi.sus_tsk   stock_sus_tsk   : { KEEP(*(.abi.sus_tsk)) }
	.abi.wup_tsk   stock_wup_tsk   : { KEEP(*(.abi.wup_tsk)) }
	.abi.acre_tsk  stock_acre_tsk  : { KEEP(*(.abi.acre_tsk)) }
	.abi.act_tsk   stock_act_tsk   : { KEEP(*(.abi.act_tsk)) }
	.abi.chg_pri   stock_chg_pri   : { KEEP(*(.abi.chg_pri)) }
	.abi.isig_tim  stock_isig_tim  : { KEEP(*(.abi.isig_tim)) }
	.abi.dis_dsp   stock_dis_dsp   : { KEEP(*(.abi.dis_dsp)) }
	.abi.ena_dsp   stock_ena_dsp   : { KEEP(*(.abi.ena_dsp)) }
	.abi.sns_dsp   stock_sns_dsp   : { KEEP(*(.abi.sns_dsp)) }
	.abi.clr_flg   stock_clr_flg   : { KEEP(*(.abi.clr_flg)) }
	.abi.dly_tsk   stock_dly_tsk   : { KEEP(*(.abi.dly_tsk)) }
	.abi.exd_tsk   stock_exd_tsk   : { KEEP(*(.abi.exd_tsk)) }
	.abi.ext_tsk   stock_ext_tsk   : { KEEP(*(.abi.ext_tsk)) }
	.abi.get_tid   stock_get_tid   : { KEEP(*(.abi.get_tid)) }
	.abi.set_flg   stock_set_flg   : { KEEP(*(.abi.set_flg)) }
	.abi.wai_flg   stock_wai_flg   : { KEEP(*(.abi.wai_flg)) }
	.abi.wai_sem   stock_wai_sem   : { KEEP(*(.abi.wai_sem)) }
	.abi.sig_sem   stock_sig_sem   : { KEEP(*(.abi.sig_sem)) }
	.abi.trcv_dtq  stock_trcv_dtq  : { KEEP(*(.abi.trcv_dtq)) }
	.abi.trcv_mbf  stock_trcv_mbf  : { KEEP(*(.abi.trcv_mbf)) }
	.abi.tsnd_mbf  stock_tsnd_mbf  : { KEEP(*(.abi.tsnd_mbf)) }
	.abi.twai_sem  stock_twai_sem  : { KEEP(*(.abi.twai_sem)) }
	.abi.ipsnd_dtq stock_ipsnd_dtq : { KEEP(*(.abi.ipsnd_dtq)) }
	INCLUDE traps.ld

	. = PAD_LO;
	.text : { *(.text .text.*) . = ALIGN(4); }

	/* A core takes the top half of the vector page's address out of
	 * 0x801C, so the page has to be 64 KiB-aligned; .text has to fit
	 * under it. */
	.vectors ALIGN(0x10000) : {
		_vectors_base = .;
		KEEP(*(.vectors))
		. = ALIGN(4);
	}
	ASSERT(. - _vectors_base < 0x10000, "the vectors overrun their page")

	.rodata : { *(.rodata .rodata.*) . = ALIGN(4); }

	_data_lma = .;
	.data (_data_lma + 0x40000000) : AT(_data_lma) {
		*(.data .data.* .sdata .sdata.*)
		. = ALIGN(4);
	}
	ASSERT(_data_lma + SIZEOF(.data) <= PAD_HI,
	       "the kernel overruns the padding run it is loaded in")

	.bss (BSS_LMA + 0x40000000) (NOLOAD) : {
		_bss_start = .;
		*(.bss .bss.* .sbss .sbss.* COMMON)
		. = ALIGN(8);
		_bss_end = .;
		. += 0x1000;                   /* CPU0's boot and interrupt stack */
		_boot_stack_top = .;
		_sec_stacks = .;               /* 2 KiB per core for the others */
		. += 3 * 0x800;
	}
	ASSERT(. - 0x40000000 <= BSS_HI, "the kernel's data overruns block 00")

	/* The camera's own irq_register (0x7D9C5AB8) stays in place in the
	 * splice — 28 handlers are registered through it before the hand-off,
	 * and its tables are in the firmware's own DRAM rather than this
	 * kernel's .bss, so they survive it.  board.c reads them when nothing
	 * of this kernel's own claims the IRQ. */
	/DISCARD/ : { *(.abi.irq_register) *(.comment) *(.note*) *(.eh_frame*) }
}

ASSERT(_abi_entry_acre_dtq == stock_acre_dtq, "acre_dtq thunk moved")
ASSERT(_abi_entry_acre_flg == stock_acre_flg, "acre_flg thunk moved")
ASSERT(_abi_entry_acre_sem == stock_acre_sem, "acre_sem thunk moved")
ASSERT(_abi_entry_acre_mbf == stock_acre_mbf, "acre_mbf thunk moved")
ASSERT(_abi_entry_del_mbf == stock_del_mbf, "del_mbf thunk moved")
ASSERT(_abi_entry_del_sem == stock_del_sem, "del_sem thunk moved")
ASSERT(_abi_entry_del_tsk == stock_del_tsk, "del_tsk thunk moved")
ASSERT(_abi_entry_get_tim == stock_get_tim, "get_tim thunk moved")
ASSERT(_abi_entry_iwup_tsk == stock_iwup_tsk, "iwup_tsk thunk moved")
ASSERT(_abi_entry_isig_sem == stock_isig_sem, "isig_sem thunk moved")
ASSERT(_abi_entry_isig_sem2 == stock_isig_sem2, "isig_sem2 thunk moved")
ASSERT(_abi_entry_sus_tsk == stock_sus_tsk, "sus_tsk thunk moved")
ASSERT(_abi_entry_wup_tsk == stock_wup_tsk, "wup_tsk thunk moved")
ASSERT(_abi_entry_acre_tsk == stock_acre_tsk, "acre_tsk thunk moved")
ASSERT(_abi_entry_act_tsk == stock_act_tsk, "act_tsk thunk moved")
ASSERT(_abi_entry_chg_pri == stock_chg_pri, "chg_pri thunk moved")
ASSERT(_abi_entry_isig_tim == stock_isig_tim, "isig_tim thunk moved")
ASSERT(_abi_entry_dis_dsp == stock_dis_dsp, "dis_dsp thunk moved")
ASSERT(_abi_entry_ena_dsp == stock_ena_dsp, "ena_dsp thunk moved")
ASSERT(_abi_entry_sns_dsp == stock_sns_dsp, "sns_dsp thunk moved")
ASSERT(_abi_entry_clr_flg == stock_clr_flg, "clr_flg thunk moved")
ASSERT(_abi_entry_dly_tsk == stock_dly_tsk, "dly_tsk thunk moved")
ASSERT(_abi_entry_exd_tsk == stock_exd_tsk, "exd_tsk thunk moved")
ASSERT(_abi_entry_ext_tsk == stock_ext_tsk, "ext_tsk thunk moved")
ASSERT(_abi_entry_get_tid == stock_get_tid, "get_tid thunk moved")
ASSERT(_abi_entry_set_flg == stock_set_flg, "set_flg thunk moved")
ASSERT(_abi_entry_wai_flg == stock_wai_flg, "wai_flg thunk moved")
ASSERT(_abi_entry_wai_sem == stock_wai_sem, "wai_sem thunk moved")
ASSERT(_abi_entry_sig_sem == stock_sig_sem, "sig_sem thunk moved")
ASSERT(_abi_entry_trcv_dtq == stock_trcv_dtq, "trcv_dtq thunk moved")
ASSERT(_abi_entry_trcv_mbf == stock_trcv_mbf, "trcv_mbf thunk moved")
ASSERT(_abi_entry_tsnd_mbf == stock_tsnd_mbf, "tsnd_mbf thunk moved")
ASSERT(_abi_entry_ipsnd_dtq == stock_ipsnd_dtq, "ipsnd_dtq thunk moved")
ASSERT(_abi_entry_twai_sem == stock_twai_sem, "twai_sem thunk moved")
ASSERT(_splice_jmp_cpu0 == splice_cpu0, "the CPU0 hand-off moved")
ASSERT(_splice_jmp_cpu1 == splice_cpu1, "the CPU1 hand-off moved")
ASSERT(_splice_jmp_cpu2 == splice_cpu2, "the CPU2 hand-off moved")
