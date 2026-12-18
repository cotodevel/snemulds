/***********************************************************/
/* This source is part of SNEmulDS                         */
/* ------------------------------------------------------- */
/* Glue between the SNES core and the GSU (Super FX) core. */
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

#ifndef SUPERFX_GLUE_H_
#define SUPERFX_GLUE_H_

#include <stdio.h>
#include "common.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Cartridge RAM of the GSU. TWL mode only: lives in the upper part of the
   16 MiB main RAM, which SnemulDS does not use for LoROM games. */
#define SUPERFX_RAM_ADDRESS  ((uint8 *)(0x02D00000))
#define SUPERFX_RAM_SIZE     (128 * 1024)

/* Scratch area right after the GSU RAM, same memory: used instead of the
   heap for large temporary buffers (save states), as the heap can reach
   the ROM (see todo/T002). */
#define SUPERFX_SCRATCH_ADDRESS ((uint8 *)(0x02D20000))
#define SUPERFX_SCRATCH_SIZE    (128 * 1024)

/* GSU opcodes executed per SNES scan line. The real chip does about 650
   (10.7 MHz) or 1330 (21.4 MHz); fewer means a lower 3D frame rate. */
extern int SuperFX_steps_per_line;

extern int  SuperFX_detect(void);      /* cartridge header says GSU     */
extern int  SuperFX_fixInterleave(void); /* reorder odd GSU dumps     */
extern void SuperFX_reset(void);       /* after the ROM is in memory    */
extern void SuperFX_map(void);         /* from InitLoROMMap, pre-FixMap */
extern void SuperFX_setupSRAM(void);   /* battery RAM = GSU RAM         */
extern uint8 SuperFX_read(uint32 address);              /* 3000..32FF  */
extern void SuperFX_write(uint32 address, uint8 value); /* 3000..32FF  */
extern void SuperFX_line(void);        /* once per scan line            */
/* Save states: a block at the end of the snapshot file. 0 if all went well. */
extern int  SuperFX_saveState(FILE *f);
extern int  SuperFX_loadState(FILE *f);

#define SUPERFX_IO(a) (CFG.SuperFX && (uint32)(((a) & 0xFFFF) - 0x3000) < 0x300)

#ifdef __cplusplus
}
#endif

#endif /* SUPERFX_GLUE_H_ */
