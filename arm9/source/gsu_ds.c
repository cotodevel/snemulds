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
 * here with -O2, and its state goes to DTCM. ITCM is full (65816 core).
 */
#pragma GCC optimize ("O2")

#define GSU_DATA __attribute__((section(".dtcm")))

#include "gsu.c"
