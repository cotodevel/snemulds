/***********************************************************/
/* This source is part of SNEmulDS                         */
/* ------------------------------------------------------- */
/* GSU ("Super FX") coprocessor core - portable C version. */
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
 * Written from the hardware description in SPEC.md. This file and gsu.c
 * have no dependency on the rest of the emulator: the host hands over
 * three memory areas (register image, cartridge ROM, cartridge RAM) and
 * calls gsu_run() whenever the GSU is allowed to make progress.
 *
 * Register image
 * --------------
 * The 0x300 bytes at $3000-$32FF, exactly as the SNES CPU sees them.
 * The SNES side of the emulator reads and writes that buffer directly.
 * gsu_run() reads the registers from it on entry and writes them back
 * on exit, so the image is only stale while gsu_run() is executing.
 */

#ifndef GSU_H_
#define GSU_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Offsets into the register image (SNES address minus 0x3000). */
#define GSU_IO_R(n)     ((n) * 2)   /* R0..R15, 16 bit little endian   */
#define GSU_IO_SFR      0x30        /* status/flags, 16 bit            */
#define GSU_IO_BRAMR    0x33        /* backup RAM write enable         */
#define GSU_IO_PBR      0x34        /* program bank                    */
#define GSU_IO_ROMBR    0x36        /* ROM data bank                   */
#define GSU_IO_CFGR     0x37        /* config: IRQ mask, fast multiply */
#define GSU_IO_SCBR     0x38        /* screen base, in 1 KiB units     */
#define GSU_IO_CLSR     0x39        /* clock select                    */
#define GSU_IO_SCMR     0x3A        /* screen mode, bus ownership      */
#define GSU_IO_VCR      0x3B        /* chip version (read only)        */
#define GSU_IO_RAMBR    0x3C        /* RAM data bank                   */
#define GSU_IO_CBR      0x3E        /* cache base, 16 bit              */
#define GSU_IO_CACHE    0x100       /* 512 bytes of cache RAM          */
#define GSU_IO_SIZE     0x300

/* SFR bits. */
#define GSU_SFR_Z       0x0002      /* zero                            */
#define GSU_SFR_CY      0x0004      /* carry                           */
#define GSU_SFR_S       0x0008      /* sign                            */
#define GSU_SFR_OV      0x0010      /* overflow                        */
#define GSU_SFR_G       0x0020      /* go: the GSU is running          */
#define GSU_SFR_R       0x0040      /* ROM read through R14 pending    */
#define GSU_SFR_ALT1    0x0100      /* prefix state                    */
#define GSU_SFR_ALT2    0x0200      /* prefix state                    */
#define GSU_SFR_IL      0x0400
#define GSU_SFR_IH      0x0800
#define GSU_SFR_B       0x1000      /* WITH prefix state               */
#define GSU_SFR_IRQ     0x8000      /* interrupt raised by STOP        */

/* SCMR bits. */
#define GSU_SCMR_MD     0x03        /* colour depth                    */
#define GSU_SCMR_HT0    0x04        /* screen height, bit 0            */
#define GSU_SCMR_RAN    0x08        /* GSU owns the cartridge RAM      */
#define GSU_SCMR_RON    0x10        /* GSU owns the cartridge ROM      */
#define GSU_SCMR_HT1    0x20        /* screen height, bit 1            */

/* CFGR bits. */
#define GSU_CFGR_IRQ    0x80        /* 1 = STOP does not raise an IRQ  */
#define GSU_CFGR_MS0    0x20        /* fast multiplier                 */

typedef struct gsu_config
{
    uint8_t        *io;         /* register image, GSU_IO_SIZE bytes            */
    const uint8_t  *rom;        /* cartridge ROM, headerless                    */
    uint32_t        rom_size;   /* in bytes, at least 32 KiB                    */
    uint8_t        *ram;        /* cartridge RAM (the area seen at $70:0000)    */
    uint32_t        ram_size;   /* in bytes, a power of two, 32 KiB to 256 KiB  */
} gsu_config;

/*
 * After gsu_reset(): the first 'size' bytes of the ROM (a multiple of
 * 32 KiB) are also at 'copy', in memory that is faster to read; the GSU
 * reads them there.
 */
void gsu_fast_rom(const uint8_t *rom, const uint8_t *copy, uint32_t size);

/*
 * Power-on / reset. Clears the register image and the internal state.
 * Returns 0, or -1 when the configuration cannot be used (in which case
 * the previous configuration, if any, is left untouched).
 */
int gsu_reset(const gsu_config *cfg);

/*
 * Runs the GSU for at most max_steps opcode bytes (a prefix counts as one
 * step, an immediate operand does not). Does nothing unless the image has
 * GO set and R15/PBR point somewhere the GSU is allowed to execute from.
 * Returns the number of steps actually executed.
 *
 * After the call, (SFR & (G | IRQ)) == IRQ means that the program reached
 * a STOP with interrupts enabled: the host raises the SNES IRQ line.
 */
uint32_t gsu_run(uint32_t max_steps);

/*
 * The SNES CPU cleared GO by writing SFR: the code cache is invalidated
 * and CBR goes back to 0. Call it after storing the new SFR value.
 */
void gsu_cache_flush(void);

/*
 * The SNES CPU wrote a byte of the cache RAM ($3100-$32FF). The byte is
 * already in the image; this only keeps the bookkeeping. See SPEC.md,
 * "Code cache", for what is and is not modelled.
 */
void gsu_cache_write(uint32_t snes_address);

/* State that is not visible through the register image (debugger, tests). */
typedef struct gsu_debug
{
    uint8_t  pipe;          /* prefetched opcode byte                      */
    uint8_t  sreg, dreg;    /* register selected by FROM / TO / WITH       */
    uint8_t  colr;          /* current colour                              */
    uint8_t  por;           /* plot options (CMODE)                        */
    uint8_t  rom_buffer;    /* last byte read through R14                  */
    uint8_t  cache_on;      /* a CACHE or LJMP happened since the last flush */
    uint16_t last_ram_addr; /* address used by SBK                         */
} gsu_debug;

/* Writes the register image and the hidden state of a running program, kept
   in the core between slices: to call before reading or writing them. */
void gsu_sync(void);
/* The same for SFR only. */
void gsu_sync_sfr(void);

void gsu_get_debug(gsu_debug *out);

/*
 * Save states: the complete state of the GSU is the register image, the
 * cartridge RAM and this structure. To restore, call gsu_reset(), copy the
 * image and the RAM back, then hand the structure to gsu_set_debug().
 */
void gsu_set_debug(const gsu_debug *in);

#ifdef GSU_COVERAGE
/* Execution counters, indexed by [ALT mode 0..3][opcode byte]. */
extern uint32_t gsu_coverage[4][256];
#endif

#ifdef __cplusplus
}
#endif

#endif /* GSU_H_ */
