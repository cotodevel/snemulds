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
#include "nwram.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Cartridge RAM of the GSU. In the first 4 MiB of main RAM: the only part
   that goes through the data cache (MPU region 7), and the GSU reads and
   writes this RAM all the time. Free there: the ROM of a GSU game ends at
   0x02380200 at most (main.c), and the heap stays below the ROM.
   In the NWRAM of the DSi when the console gives it (nwram.h): a line of
   the data cache comes faster from there. */
#define SUPERFX_RAM_ADDRESS  (NWRAM_on ? NWRAM_GSU_RAM : (uint8 *)(0x023C0000))
#define SUPERFX_RAM_SIZE     (128 * 1024)

/* Scratch area, TWL mode only: in the upper part of the 16 MiB main RAM (not
   cached), which SnemulDS does not use for LoROM games. Used instead of the
   heap for large temporary buffers (save states), as the heap can reach
   the ROM. */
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
