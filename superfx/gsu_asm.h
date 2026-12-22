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
 * State of the interpreter loop of gsu_run() while the ARM assembly loop
 * (arm9/source/gsu_asm.S) runs it: the locals of gsu_run(), in memory. Read
 * by the assembly (offsets below) and by gsu_asm_exec(), the C fallback that
 * executes one opcode. Every field is a 32 bit word.
 */
#ifndef GSU_ASM_H_
#define GSU_ASM_H_

#define GSU_ST_R        0       /* r[16], 16 bit values             */
#define GSU_ST_CODE     64      /* code[pc] is the next byte         */
#define GSU_ST_PC       68
#define GSU_ST_PIPE     72
#define GSU_ST_LEFT     76      /* steps left in the slice           */
#define GSU_ST_ZS       80
#define GSU_ST_SREG     84      /* register numbers, 0..15           */
#define GSU_ST_DREG     88
#define GSU_ST_MODE     92      /* ALT1 1, ALT2 2, B 0x10            */
#define GSU_ST_CY       96      /* 0 or 1                            */
#define GSU_ST_OV       100     /* set when not 0                    */
#define GSU_ST_COLR     104
#define GSU_ST_POR      108
#define GSU_ST_ROMBUF   112
#define GSU_ST_LASTRAM  116
#define GSU_ST_RAMBASE  120
#define GSU_ST_PRG      124     /* program bank windows              */
#define GSU_ST_ROMB     128     /* ROM data bank windows             */
#define GSU_ST_RAM      132
#define GSU_ST_RAMMASK  136
#define GSU_ST_SFR      140
#define GSU_ST_PBR      144
#define GSU_ST_ROMBR    148
#define GSU_ST_CBR      152
#define GSU_ST_CACHE_ON 156
#define GSU_ST_SCBASE   160
#define GSU_ST_TSHIFT   164
#define GSU_ST_NPLANES  168
#define GSU_ST_HMODE    172
#define GSU_ST_IRQMASK  176
#define GSU_ST_SIZE     180

#ifndef __ASSEMBLER__
#include <stdint.h>

typedef struct gsu_asm_state
{
    uint32_t r[16];
    const uint8_t *code;
    uint32_t pc, pipe, left, zs, sreg, dreg, mode, cy, ov;
    uint32_t colr, por, rombuf, lastram, rambase;
    const uint8_t *const *prg;
    const uint8_t *const *romb;
    uint8_t *ram;
    uint32_t rammask;
    uint32_t sfr, pbr, rombr, cbr, cache_on;
    uint32_t scbase, tile_shift, nplanes, height_mode, irq_masked;
} gsu_asm_state;

/* Runs st->left opcodes, or up to STOP (assembly). */
void gsu_asm_loop(gsu_asm_state *st);
/* Executes the opcode op, whose prefetch is already done: 0 to go on (the
   caller counts the step), 1 after STOP (the step is counted). */
uint32_t gsu_asm_exec(gsu_asm_state *st, uint32_t op);

/* 1: gsu_run() uses the assembly loop. */
extern int gsu_use_asm;
extern int gsu_keep_state;     /* see gsu_sync() */
#endif

#endif
