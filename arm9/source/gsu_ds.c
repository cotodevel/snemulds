/***********************************************************/
/* This source is part of SNEmulDS                         */
/* ------------------------------------------------------- */
/* DS build of the portable GSU core (superfx/gsu.c).      */
/***********************************************************/
/*
This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 2 of
the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU General Public License for more details.
*/

/*
 * The ARM9 code is built with -Os. With it, gcc turns the opcode switch of
 * gsu_run() into a tree of compares instead of a jump table, which costs
 * about eight compares and branches per GSU instruction. The core is built
 * here with -O2, its interpreter goes to ITCM and its state to DTCM.
 * ITCM is nearly full: nds_arm9_ld.ld keeps some TGDS functions out of it.
 */
#pragma GCC optimize ("O2")

#define GSU_DATA __attribute__((section(".dtcm")))

/* The loop of gsu_run() in ARM assembly (gsu_asm.S), which goes to ITCM in
   its place: gsu_run() keeps the slice entry and exit, in main RAM. */
#ifndef GSU_NO_ASM
#define GSU_ASM
#endif

#if !defined(GSU_COVERAGE) && !defined(GSU_ASM)    /* larger, does not fit */
#define GSU_CODE __attribute__((section(".itcm")))
#endif

#include "gsu.c"
