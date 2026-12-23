/*
 * New shared WRAM of the DSi (NWRAM), for the data the emulation reads most.
 *
 * The main RAM of the console is slow to answer: each line that the data
 * cache has to fetch from it stops the ARM9 for a long time. The DSi has
 * 768 KB of faster memory inside its main chip, in three blocks (A, B, C)
 * that go to the ARM7, the ARM9 or the sound DSP through the MBK registers.
 * SnemulDS takes B and C, 512 KB at 0x03700000, puts them in the data cache
 * and keeps there:
 *
 *   0x03700000  128 KB  work RAM of the SNES
 *   0x03720000  128 KB  cartridge RAM of a SuperFX game
 *   0x03740000  256 KB  copy of the first 256 KB of the ROM of a SuperFX game
 *
 * TWL mode only, and in three steps:
 *   - TGDS closes the NWRAM at boot (SCFG_EXT7 bit 25) and only the ARM7 can
 *     open it: it does when the ARM9 sets it up for the first ROM
 *     (SNEMULDS_SETUP_ARM7, common/ipcfifoTGDSUser.c);
 *   - NWRAM_init() then takes the slots of B and C and checks that the
 *     memory answers: a launcher may have given them to the ARM7 and locked
 *     them (MBK9). If not, NWRAM_on stays 0 and everything is in main RAM as
 *     before;
 *   - the 65816 core has the address of the SNES RAM in its code (stack
 *     pushes and pops): NWRAM_init() changes those instructions.
 *
 * The SD card driver runs on the ARM7, which does not see this memory: files
 * are read and written through a small buffer in main RAM (NWRAM_fread(),
 * NWRAM_fwrite(), and the chunk buffer for the FatFS calls of fs.c).
 */
#ifndef NWRAM_H
#define NWRAM_H

#include <stdio.h>
#include "typedefsTGDS.h"

#define NWRAM_BASE		0x03700000
#define NWRAM_SIZE		0x00080000
#define NWRAM_SNES_RAM	((uint8 *)0x03700000)
#define NWRAM_GSU_RAM	((uint8 *)0x03720000)
#define NWRAM_ROM		((uint8 *)0x03740000)
#define NWRAM_ROM_SIZE	0x00040000

#define NWRAM_CHUNK		4096

#ifdef __cplusplus
extern "C" {
#endif

extern int		NWRAM_on;
extern uint8	NWRAM_chunk[NWRAM_CHUNK];	/* in main RAM */

/* Called once, data cache off (see special_mpu_settings.c). */
extern void		NWRAM_init(void);

static inline int NWRAM_has(const void *p)
{
	return NWRAM_on && (uint32)p - NWRAM_BASE < NWRAM_SIZE;
}

/* fread(buf, 1, n, f) and fwrite(buf, 1, n, f) for a buffer that may be in NWRAM */
extern size_t	NWRAM_fread(void *buf, size_t n, FILE *f);
extern size_t	NWRAM_fwrite(const void *buf, size_t n, FILE *f);

#ifdef __cplusplus
}
#endif

#endif
