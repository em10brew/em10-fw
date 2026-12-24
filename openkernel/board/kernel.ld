/* The image is loaded at the address the SoC's loader puts the camera's own
 * block 00 at, which is where em10emu starts CPU0.
 *
 * The interrupt vectors go in a 64 KiB-aligned page of their own, just past
 * the code: each core takes the top half of that address from 0x801C and the
 * handler's low half from IVARn, so any 64 KiB boundary will do and the image
 * stays as small as the code makes it.  (em10emu used to hard-code a base per
 * core; it honours 0x801C now, the way the silicon does.) */
/* The addresses the camera's own compiled code calls its kernel at, as
 * symbols: the thunks are asserted to land on them, and abi/abi.S's self-test
 * callers `call` them so the *linker* works out the displacement — GAS reads
 * a numeric call operand as the displacement itself, which quietly aims the
 * call 0x7D9A0000-odd bytes past where it was meant to go. */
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
stock_irq_register = 0x7D9C5AB8;
stock_twai_flg     = 0x47001E45;      /* these three in on-chip SRAM, where */
stock_iset_flg     = 0x47001A05;      /* abi_init() writes a jmp at run time */
stock_sns_ctx      = 0x47001B0A;

ENTRY(_start)

SECTIONS
{
	. = 0x7D991020;
	.start : { KEEP(*(.start)) }

	/* The stock kernel's service calls, each thunk where the camera's own
	 * compiled code calls that call (abi/abi.S).  Those addresses are
	 * inside the span the camera's block 00 fills with code, so the
	 * kernel's own code is linked above the highest of them and the gaps
	 * between them come out as zeros in the image. */
	.abi.acre_dtq     0x7D9A0127 : { KEEP(*(.abi.acre_dtq)) }
	.abi.acre_flg      0x7D9A01E1 : { KEEP(*(.abi.acre_flg)) }
	.abi.acre_sem      0x7D9A0635 : { KEEP(*(.abi.acre_sem)) }
	.abi.acre_mbf      0x7D9A0259 : { KEEP(*(.abi.acre_mbf)) }
	.abi.del_mbf       0x7D9A12F3 : { KEEP(*(.abi.del_mbf)) }
	.abi.del_sem       0x7D9A1447 : { KEEP(*(.abi.del_sem)) }
	.abi.del_tsk       0x7D9A16CE : { KEEP(*(.abi.del_tsk)) }
	.abi.get_tim       0x7D9A1C58 : { KEEP(*(.abi.get_tim)) }
	.abi.iwup_tsk      0x7D9A24D4 : { KEEP(*(.abi.iwup_tsk)) }
	.abi.isig_sem      0x7D9A228E : { KEEP(*(.abi.isig_sem)) }
	.abi.isig_sem2     0x7D9A2226 : { KEEP(*(.abi.isig_sem2)) }
	.abi.sus_tsk       0x7D9A77BB : { KEEP(*(.abi.sus_tsk)) }
	.abi.wup_tsk       0x7D9A8540 : { KEEP(*(.abi.wup_tsk)) }
	.abi.acre_tsk     0x7D9A06D3 : { KEEP(*(.abi.acre_tsk)) }
	.abi.act_tsk      0x7D9A07DD : { KEEP(*(.abi.act_tsk)) }
	.abi.chg_pri      0x7D9A0A18 : { KEEP(*(.abi.chg_pri)) }
	.abi.isig_tim     0x7D9A236F : { KEEP(*(.abi.isig_tim)) }
	.abi.dis_dsp      0x7D9A16D7 : { KEEP(*(.abi.dis_dsp)) }
	.abi.ena_dsp      0x7D9A17C7 : { KEEP(*(.abi.ena_dsp)) }
	.abi.sns_dsp      0x7D9A6CAE : { KEEP(*(.abi.sns_dsp)) }
	.abi.clr_flg      0x7D9A0C1D : { KEEP(*(.abi.clr_flg)) }
	.abi.dly_tsk      0x7D9A173B : { KEEP(*(.abi.dly_tsk)) }
	.abi.exd_tsk      0x7D9A19CA : { KEEP(*(.abi.exd_tsk)) }
	.abi.ext_tsk      0x7D9A19D2 : { KEEP(*(.abi.ext_tsk)) }
	.abi.get_tid      0x7D9A1C14 : { KEEP(*(.abi.get_tid)) }
	.abi.set_flg      0x7D9A682B : { KEEP(*(.abi.set_flg)) }
	.abi.wai_flg      0x7D9A8314 : { KEEP(*(.abi.wai_flg)) }
	.abi.wai_sem      0x7D9A8454 : { KEEP(*(.abi.wai_sem)) }
	.abi.sig_sem      0x7D9A6935 : { KEEP(*(.abi.sig_sem)) }
	.abi.trcv_dtq     0x7D9A79D4 : { KEEP(*(.abi.trcv_dtq)) }
	.abi.trcv_mbf     0x7D9A7BA0 : { KEEP(*(.abi.trcv_mbf)) }
	.abi.tsnd_mbf     0x7D9A7F81 : { KEEP(*(.abi.tsnd_mbf)) }
	.abi.twai_sem     0x7D9A8156 : { KEEP(*(.abi.twai_sem)) }
	.abi.ipsnd_dtq     0x7D9A2122 : { KEEP(*(.abi.ipsnd_dtq)) }
	.abi.irq_register 0x7D9C5AB8 : { KEEP(*(.abi.irq_register)) }

	.text  : { *(.text .text.*) . = ALIGN(4); }

	.vectors ALIGN(0x10000) : {
		_vectors_base = .;
		KEEP(*(.vectors))
		. = ALIGN(4);
	}
	ASSERT(. - _vectors_base < 0x10000, "the vectors overrun their page")

	/* Read-only data goes in a section of its own, after the vectors, so
	 * tools/isacheck.sh does not disassemble pointer tables and take them
	 * for AM33 instructions, and so only code has to fit under the vector
	 * page. */
	.rodata : { *(.rodata .rodata.*) . = ALIGN(4); }

	/* Writable data is linked at the **uncached** view of the same bytes
	 * (+0x40000000, as notes/system.md gives the windows), because three
	 * cores share all of it: the ready lists, the TCBs, the heap, the
	 * stacks and the locks.  The data cache is not coherent between cores
	 * — the firmware carries a flush routine and its own plugin loader
	 * links .data the same way for the same reason — and em10emu models no
	 * data cache, so a coherency bug here would not show up in the
	 * emulator at all.  Load address stays in the cached window, so the
	 * image is one contiguous block; the two views are the same DRAM. */
	_data_lma = .;
	.data (_data_lma + 0x40000000) : AT(_data_lma) {
		*(.data .data.* .sdata .sdata.*)
		. = ALIGN(4);
	}

	/* .bss is the uncached alias of the load addresses, so it starts past
	 * the end of the image: anything the image still carried there would
	 * be wiped by the boot code's clear. */
	.bss (ALIGN(_data_lma + SIZEOF(.data), 4) + 0x40000000) (NOLOAD) : {
		_bss_start = .;
		*(.bss .bss.* .sbss .sbss.* COMMON)
		. = ALIGN(4);
		_bss_end = .;
	}
	/* Core 0's boot and interrupt stack, used until its first task runs. */
	.stack (NOLOAD) : ALIGN(8) {
		. += 0x1000;
		_boot_stack_top = .;
		/* and 2 KiB per core for the secondary cores' own boot paths */
		_sec_stacks = .;
		. += 3 * 0x800;
	}
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

/* Each entry point has to be exactly where the camera's code calls it. */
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
ASSERT(_abi_entry_irq_register == stock_irq_register, "irq_register thunk moved")
