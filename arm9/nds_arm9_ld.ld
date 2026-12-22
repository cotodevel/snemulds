/*
			Copyright (C) 2017  Coto
This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301
USA
*/

/* TGDS Linker file changelog:
0.3 (Date 08 May 2022): Rewritten so data is mapped manually across ARM payload. Better relocation handling.
0.2 (Somewhere 2020): Ported to TWL, broken when relocating stuff sometimes.
0.1 (Somewhere 2017): Base, broken when relocating stuff sometimes. 
*/
OUTPUT_FORMAT("elf32-littlearm", "elf32-bigarm", "elf32-littlearm")
OUTPUT_ARCH(arm)
_ewram_start =	0x02000800;
_ewram_end = _ewram_start + 4M;
__text_start = _ewram_start + 0x1000;  
_itcm_start = 0x01FF8000;
_itcm_end = _itcm_start + 32K;
_dtcm_start = 0x0b000000;
_dtcm_end = _dtcm_start + 16K;
_arm9sharedwram_start = 0x03000000;
_arm9sharedwram_end = _arm9sharedwram_start + 32K;
/* ARM ABI says stacks are full decreasing */
sp_SVC	= _dtcm_end  - 0x200;	/* reset, swi exception*/
sp_IRQ	= sp_SVC - 0x200;	/*irq exception*/
sp_FIQ	= sp_IRQ - 0x200;	/* fiq, aborts and undefined exceptions: one stack, they end the program */
sp_ABT	= sp_FIQ;
sp_UND	= sp_FIQ;
sp_USR	= sp_FIQ - 0x200;	/* usr / sys stacks */
sp_SYS = sp_USR;
/* ARM9 Specific */
_arm9_irqcheckbits = _dtcm_start + 0x3FF8;	/* __irq_flags */
_arm9_irqhandler = _dtcm_start + 0x3FFC;	/* __irq_vector */

SECTIONS
{
	. = _ewram_start; /* crt0 bootstub */
	.init :
    {
        KEEP(*(.init.boot))
        KEEP(*(.init))
		. = ALIGN(4);
    }
	. = ALIGN(4);
    . = __text_start;
    .text :
    {
		KEEP(*(.initDldiSection))
		KEEP(*(.dldiSection))
		. = ALIGN(4);
        KEEP(*(.text.boot))
        KEEP(*(.text))
		/* TGDS places these in ITCM (about 3.7 KB): SD card access, threads,
		   timers, display lists. Nothing there runs often while a game is
		   emulated. The 32 KB of ITCM are for the CPU cores. */
		. = ALIGN(4);
		KEEP(*dldi_utils.o(.itcm))
		KEEP(*sd.twl.o(.itcm))
		KEEP(*TGDS_threads.o(.itcm))
		KEEP(*timerTGDS.o(.itcm))
		KEEP(*ndsDisplayListUtils.o(.itcm))
		. = ALIGN(4);
    }
    __text_end = .;
	. = ALIGN(4);
    __rodata_start = .;
    .rodata :
    {
        KEEP(*(.rodata))
		. = ALIGN(4);
    }
    __rodata_end = .;
	. = ALIGN(4);
    __data_start = .;
    .data :
    {
        KEEP(*(.data))
        /* Parts of TGDS that are not used here or not often: their 1524 bytes of DTCM go to the stack */
        *videoGL.o(.dtcm)
        *soundTGDS.o(.dtcm)
        *TGDS_threads.o(.dtcm)
		. = ALIGN(4);
    }
    __data_end = .;
	. = ALIGN(4);
    __bss_start = .;
    .bss :
    {
        bss = .;
        KEEP(*(.bss))
		. = ALIGN(4);
    }
    __bss_end = .;
	. = ALIGN(4);
	__exidx_start = .;
    .ARM.exidx :
    {
        ARM.exidx = .;
        *(.ARM.exidx)
		. = ALIGN(4);
    }
    __exidx_end = .;
	. = ALIGN(4);
	/* Stub to hook ITCM + other independent sections*/
	.arm9stub :
    {
        arm9stub = .;
        *(.arm9stub)
		. = ALIGN(4);
    }
    . = ADDR (.arm9stub) + SIZEOF (.arm9stub);
    . = ALIGN(4);
	/* ITCM */
	__itcm_vma_start = .;
	.itcm _itcm_start : AT ( ADDR (.arm9stub) + SIZEOF (.arm9stub) )
    {
        KEEP(*(.itcm))
		. = ALIGN(4);
    } 
	ASSERT(SIZEOF(.itcm) <= 32K, "ITCM overflow: the .itcm sections are larger than 32 KB")
    . = ADDR (.arm9stub) + SIZEOF (.arm9stub) + SIZEOF (.itcm);
    __itcm_vma_end__ = .;
	. = ALIGN(4);
	/* DTCM */
	__dtcm_vma_start = .;
    .dtcm _dtcm_start : AT ( ADDR (.arm9stub) + SIZEOF (.arm9stub) + SIZEOF (.itcm) )
    {
        KEEP(*(.dtcm))
		. = ALIGN(4);
    } 
	/* 2028 bytes used in the tests; the list of ROMs is sorted by recursion */
	ASSERT(_dtcm_start + SIZEOF(.dtcm) + 0x1000 <= sp_SYS, "DTCM: less than 4 KB left for the stack")
    . = ADDR (.arm9stub) + SIZEOF (.arm9stub) + SIZEOF (.itcm) + SIZEOF (.dtcm);
	__dtcm_vma_end__ = .;
	. = ALIGN(4);
	___arm9sharedwram_vma_start = .;
    .arm9sharedwram _arm9sharedwram_start : AT ( ADDR (.arm9stub) + SIZEOF (.arm9stub) + SIZEOF (.itcm) + SIZEOF (.dtcm) )
    {
        KEEP(*(.arm9sharedwram))
		*(.arm9sharedwram)
		. = ALIGN(4);
    } 
    . = ADDR (.arm9stub) + SIZEOF (.arm9stub) + SIZEOF (.itcm) + SIZEOF (.dtcm) + SIZEOF (.arm9sharedwram);
	___arm9sharedwram_vma_end__ = .;
	. = ALIGN(4);
	__vma_stub_end__ = .;
    __end = __vma_stub_end__ + 0x100;
	. = ALIGN(4);
	.pad ALIGN(4) : AT (__end)
	{
		LONG(0x70C070C0)
		LONG(0xEEEEFFC0)
		. = ALIGN(4); 
	} = 0xff
}