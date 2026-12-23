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
 * Organisation
 * ------------
 * One interpreter loop, one switch on the opcode byte. The registers and
 * flags are copied into locals for the duration of gsu_run(), so that the
 * compiler can keep the hot ones in machine registers, and are written
 * back to the register image when the time slice ends.
 *
 * Program counter
 *   'pc' is the address of the next byte to prefetch. While an opcode
 *   executes, r[15] holds the value the program can observe (the address
 *   of the byte that follows the opcode) and 'pc' is already one further.
 *   Anything that writes R15 simply replaces 'pc': the byte sitting in
 *   'pipe' still executes, which is the delay slot.
 *
 * Flags
 *   Z and S are derived from 'zs': Z is set when its low 16 bits are all
 *   zero, S when bit 15 or bit 16 is set. Bit 16 only exists so that the
 *   two flags can be loaded independently (SFR written by the SNES side,
 *   MERGE). 'cy' is 0 or 1; 'ov' is set when non-zero.
 *
 * Prefixes
 *   'mode' holds ALT1 (bit 0), ALT2 (bit 1) and B (bit 4), i.e. bits 8, 9
 *   and 12 of SFR. A prefix opcode leaves the loop iteration through
 *   'continue', every other opcode falls out of the switch into the code
 *   that clears the prefix state.
 *
 * Memory
 *   ROM and code are reached through 'blk', a table of 32 KiB windows
 *   indexed by (bank * 2 + address bit 15). Data RAM is reached through
 *   an offset and a mask, so no access can leave the host buffers.
 */

#include <string.h>
#include "gsu.h"

/*
 * GSU_LEGACY_COMPAT
 *   When defined, the core reproduces the known defects of the SuperFX
 *   module of SNEmul for DOS (listed in SPEC.md) instead of the documented
 *   hardware behaviour. Only meant for the differential test, which uses
 *   that module as a reference.
 */

/* The host can place the core in fast memory (ITCM / DTCM on the DS). */
#ifndef GSU_CODE
#define GSU_CODE
#endif
#ifndef GSU_DATA
#define GSU_DATA
#endif
/* Functions kept out of gsu_run(), hence out of the fast memory. */
#ifdef __GNUC__
#define GSU_SEPARATE __attribute__((noinline))
#else
#define GSU_SEPARATE
#endif

#define MODE_ALT1   0x01
#define MODE_ALT2   0x02
#define MODE_B      0x10
#define MODE_MASK   (MODE_ALT1 | MODE_ALT2 | MODE_B)

#define POR_TRANSPARENT 0x01    /* 1 = colour 0 is plotted too          */
#define POR_DITHER      0x02
#define POR_HIGH_NIBBLE 0x04
#define POR_FREEZE_HIGH 0x08
#define POR_OBJ         0x10

typedef struct gsu_core
{
    /* host memory */
    uint8_t        *io;
    uint8_t        *ram;
    uint32_t        ram_mask;
    const uint8_t  *blk[256];      /* 32 KiB windows, [bank * 2 + half]   */

    /* state that never appears in the register image */
    uint8_t         pipe;
    uint8_t         sreg, dreg;
    uint8_t         colr;
    uint8_t         por;
    uint8_t         rom_buffer;
    uint8_t         cache_on;
    uint16_t        last_ram_addr;

    /* a program was cut by the end of a slice, with this R14 */
    uint8_t         paused;
    uint16_t        paused_r14;
} gsu_core;

static gsu_core gsu GSU_DATA;
static const uint8_t *poly_found GSU_DATA;     /* see poly_scanlines() */
static const uint8_t *vtx_rot_found GSU_DATA, *vtx_proj_found GSU_DATA;  /* see vtx_rotate(), vtx_project() */
static const uint8_t *tex_found;     /* see tex_span() */

#ifdef GSU_ASM
#include <stddef.h>
#include "gsu_asm.h"

/* The offsets used by the assembly loop. */
#define GSU_ST_CHECK(field, off) \
    typedef char gsu_st_check_##field[(offsetof(gsu_asm_state, field) == (off)) ? 1 : -1];
GSU_ST_CHECK(r, GSU_ST_R)
GSU_ST_CHECK(code, GSU_ST_CODE)
GSU_ST_CHECK(pc, GSU_ST_PC)
GSU_ST_CHECK(pipe, GSU_ST_PIPE)
GSU_ST_CHECK(left, GSU_ST_LEFT)
GSU_ST_CHECK(zs, GSU_ST_ZS)
GSU_ST_CHECK(sreg, GSU_ST_SREG)
GSU_ST_CHECK(dreg, GSU_ST_DREG)
GSU_ST_CHECK(mode, GSU_ST_MODE)
GSU_ST_CHECK(cy, GSU_ST_CY)
GSU_ST_CHECK(ov, GSU_ST_OV)
GSU_ST_CHECK(colr, GSU_ST_COLR)
GSU_ST_CHECK(por, GSU_ST_POR)
GSU_ST_CHECK(rombuf, GSU_ST_ROMBUF)
GSU_ST_CHECK(lastram, GSU_ST_LASTRAM)
GSU_ST_CHECK(rambase, GSU_ST_RAMBASE)
GSU_ST_CHECK(prg, GSU_ST_PRG)
GSU_ST_CHECK(romb, GSU_ST_ROMB)
GSU_ST_CHECK(ram, GSU_ST_RAM)
GSU_ST_CHECK(rammask, GSU_ST_RAMMASK)
GSU_ST_CHECK(sfr, GSU_ST_SFR)
GSU_ST_CHECK(pbr, GSU_ST_PBR)
GSU_ST_CHECK(rombr, GSU_ST_ROMBR)
GSU_ST_CHECK(cbr, GSU_ST_CBR)
GSU_ST_CHECK(cache_on, GSU_ST_CACHE_ON)
GSU_ST_CHECK(scbase, GSU_ST_SCBASE)
GSU_ST_CHECK(tile_shift, GSU_ST_TSHIFT)
GSU_ST_CHECK(nplanes, GSU_ST_NPLANES)
GSU_ST_CHECK(height_mode, GSU_ST_HMODE)
GSU_ST_CHECK(irq_masked, GSU_ST_IRQMASK)
typedef char gsu_st_check_size[(sizeof(gsu_asm_state) == GSU_ST_SIZE) ? 1 : -1];

/* The locals of gsu_run() that the loop changes or reads, see gsu_asm_state. */
#define GSU_ST_LOCALS(X) \
    X(code) X(pc) X(pipe) X(left) X(zs) X(sreg) X(dreg) X(mode) X(cy) X(ov) \
    X(colr) X(por) X(rombuf) X(lastram) X(rambase) X(prg) X(romb) \
    X(sfr) X(pbr) X(rombr) X(cbr) X(cache_on) \
    X(scbase) X(tile_shift) X(nplanes) X(height_mode) X(irq_masked)
#define GSU_ST_TO(f)    st->f = f;
#define GSU_ST_FROM(f)  f = st->f;

static gsu_asm_state gsu_st GSU_DATA;
int gsu_use_asm GSU_DATA = 1;

/* gsu_st holds the state of a running program between two slices: the
   register image is not up to date, see gsu_sync(). 0 in the lockstep test. */
static int gsu_live GSU_DATA;
int gsu_keep_state GSU_DATA = 1;

/* For the lockstep test (superfx_glue.c): the whole hidden state. */
uint32_t gsu_core_size(void) { return sizeof(gsu); }
void gsu_core_save(void *dst) { memcpy(dst, &gsu, sizeof(gsu)); }
void gsu_core_load(const void *src) { memcpy(&gsu, src, sizeof(gsu)); }
#endif

#ifdef GSU_COVERAGE
uint32_t gsu_coverage[4][256];
#define COVER(alt, op)  (gsu_coverage[(alt)][(op)]++)
#else
#define COVER(alt, op)  ((void)0)
#endif

/* ------------------------------------------------------------------ */
/* Reset and memory map                                                */
/* ------------------------------------------------------------------ */

static int is_pow2(uint32_t v)
{
    return v != 0 && (v & (v - 1)) == 0;
}

int gsu_reset(const gsu_config *cfg)
{
    uint32_t nblocks, bank, half;

    if (cfg == NULL || cfg->io == NULL || cfg->rom == NULL || cfg->ram == NULL)
        return -1;
    if (cfg->rom_size < 0x8000)
        return -1;
    if (!is_pow2(cfg->ram_size) || cfg->ram_size < 0x8000 || cfg->ram_size > 0x40000)
        return -1;

    memset(&gsu, 0, sizeof(gsu));
#ifdef GSU_ASM
    gsu_live = 0;
#endif
    poly_found = NULL;
    vtx_rot_found = vtx_proj_found = NULL;
    tex_found = NULL;
    gsu.io = cfg->io;
    gsu.ram = cfg->ram;
    gsu.ram_mask = cfg->ram_size - 1;

    /* The GSU address bus reaches 2 MiB of ROM at most. */
    nblocks = cfg->rom_size >> 15;
    if (nblocks > 0x40)
        nblocks = 0x40;

    for (bank = 0; bank < 0x80; bank++)
    {
        for (half = 0; half < 2; half++)
        {
            const uint8_t *p;

            if (bank >= 0x70 && bank <= 0x73)
            {
                /* cartridge RAM, mirrored when smaller than 256 KiB */
                p = cfg->ram + ((((bank - 0x70) << 16) | (half << 15)) & gsu.ram_mask);
            }
            else if (bank < 0x40)
            {
                /* 32 KiB per bank; the lower half mirrors the upper one */
                p = cfg->rom + ((bank % nblocks) << 15);
            }
            else if (nblocks >= 2)
            {
                /* 64 KiB per bank */
                p = cfg->rom + (((bank % (nblocks >> 1)) * 2 + half) << 15);
            }
            else
            {
                p = cfg->rom;
            }
            gsu.blk[bank * 2 + half] = p;
        }
    }

    memset(cfg->io, 0, GSU_IO_SIZE);
    gsu.pipe = 0x01;    /* NOP */
    return 0;
}

void gsu_fast_rom(const uint8_t *rom, const uint8_t *copy, uint32_t size)
{
    uint32_t i;

    for (i = 0; i < 0x100; i++)
    {
        uint32_t off = (uint32_t)(gsu.blk[i] - rom);

        if (off < size && size - off >= 0x8000)
            gsu.blk[i] = copy + off;
    }
}

void gsu_cache_flush(void)
{
    gsu.cache_on = 0;
    gsu.paused = 0;
#ifndef GSU_LEGACY_COMPAT
    if (gsu.io != NULL)
    {
        gsu.io[GSU_IO_CBR] = 0;
        gsu.io[GSU_IO_CBR + 1] = 0;
    }
#endif
}

/*
 * A running program is kept in the state of the assembly loop from one slice
 * to the next, and the register image is written at its STOP only: the host
 * calls gsu_sync() before it reads or writes the image (or the hidden state).
 */
void gsu_sync(void)
{
#ifdef GSU_ASM
    if (gsu_live)
        gsu_run(0);
#endif
}

void gsu_cache_write(uint32_t snes_address)
{
    /* Nothing to track: code is always fetched from ROM/RAM (SPEC.md). */
    (void)snes_address;
}

void gsu_get_debug(gsu_debug *out)
{
    out->pipe = gsu.pipe;
    out->sreg = gsu.sreg;
    out->dreg = gsu.dreg;
    out->colr = gsu.colr;
    out->por = gsu.por;
    out->rom_buffer = gsu.rom_buffer;
    out->cache_on = gsu.cache_on;
    out->last_ram_addr = gsu.last_ram_addr;
}

void gsu_set_debug(const gsu_debug *in)
{
    gsu.pipe = in->pipe;
    gsu.sreg = in->sreg & 15;
    gsu.dreg = in->dreg & 15;
    gsu.colr = in->colr;
    gsu.por = in->por;
    gsu.rom_buffer = in->rom_buffer;
    gsu.cache_on = in->cache_on != 0;
    gsu.last_ram_addr = in->last_ram_addr;
    if (gsu.io != NULL)
    {
        gsu.paused = (gsu.io[GSU_IO_SFR] & GSU_SFR_G) != 0;
        gsu.paused_r14 = (uint16_t)(gsu.io[GSU_IO_R(14)] | (gsu.io[GSU_IO_R(14) + 1] << 8));
    }
}

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

/* May the GSU start executing at pbr:pc? */
static int can_execute(uint32_t pbr, uint32_t pc, uint32_t cbr, uint32_t scmr, uint32_t cache_on)
{
    if (cache_on && pc >= cbr && pc < cbr + 512)
        return 1;                           /* inside the cache window  */
    if (!(scmr & GSU_SCMR_RON))
        return 0;                           /* the SNES owns the ROM    */
    if (pbr >= 0x70 && pbr <= 0x73)
        return (scmr & GSU_SCMR_RAN) != 0;  /* RAM, if the GSU owns it  */
    if (pbr < 0x40)
    {
#ifndef GSU_LEGACY_COMPAT
        /* $0000-$7FFF mirrors $8000-$FFFF. A program is not started there, but
           a slice may end there (Star Fox runs code in the mirror). */
        if (gsu.paused)
            return 1;
#endif
        return pc >= 0x8000;
    }
    return pbr < 0x60;
}

/*
 * Offset, from the screen base, of the byte holding bitplane 0 of pixel
 * (x, y). The frame buffer is made of 8x8 tiles in SNES bitplane format,
 * stored column after column. 'layout' is the height mode (0: 128 lines,
 * 1: 160, 2: 192, 3: OBJ, four 128x128 quadrants). 'tile_shift' is log2
 * of the size of a tile in bytes.
 */
static uint32_t pixel_offset(uint32_t x, uint32_t y, uint32_t layout, uint32_t tile_shift)
{
    uint32_t tile;

    if (layout == 3)
        tile = ((y & 0x80) << 2) + ((x & 0x80) << 1) + ((y & 0x78) << 1) + ((x & 0x78) >> 3);
    else
        tile = (x >> 3) * (16 + 4 * layout) + (y >> 3);

    return (tile << tile_shift) + ((y & 7) << 1);
}

#define RD16(p)         ((uint32_t)(p)[0] | ((uint32_t)(p)[1] << 8))
#define WR16(p, v)      ((p)[0] = (uint8_t)(v), (p)[1] = (uint8_t)((v) >> 8))
#define SEXT8(v)        ((uint32_t)(int32_t)(int8_t)(v))
#define SEXT16(v)       ((int32_t)(int16_t)(v))

/* ------------------------------------------------------------------ */
/* Interpreter                                                         */
/* ------------------------------------------------------------------ */

/*
 * Code is read through 'code', a pointer to the current 32 KiB window such
 * that code[pc] is the next byte. CODE_WINDOW() follows a jump or a crossing
 * into the other window of the bank.
 */
#define CODE_WINDOW() \
    do { code = prg[pc >> 15] - (pc & 0x8000); } while (0)
#define FETCH() \
    do { \
        pipe = code[pc]; \
        pc++; \
        if ((pc & 0x7FFF) == 0) { pc &= 0xFFFF; CODE_WINDOW(); } \
    } while (0)
#define JUMP(a) \
    do { pc = (a); CODE_WINDOW(); } while (0)

/* ROM data, 'a' being a 16 bit address. */
#define ROM_BYTE(a)     (romb[(a) >> 15][(a) & 0x7FFF])

/* Data RAM in the bank selected by RAMBR, 'a' being a 16 bit address. */
#define RAM(a)          (ram[(rambase | (a)) & rammask])

/* Screen RAM, 'a' being an offset from the start of the cartridge RAM. */
#define VRAM(a)         (ram[(a) & rammask])

/* Next byte of the instruction stream (immediate operands). */
#define OPERAND(dst) \
    do { (dst) = pipe; FETCH(); } while (0)

/* Register write, of a 16 bit value: R14 refills the ROM buffer, R15 is a
   jump. This ends the instruction: nothing after it is executed. */
#define SET_REG(idx, val) \
    do { \
        i = (idx); \
        r[i] = (val); \
        if (i >= 14) goto r14_r15_written; \
        goto end_of_instruction; \
    } while (0)

#define CASE_16(b) \
    case (b)+0x0: case (b)+0x1: case (b)+0x2: case (b)+0x3: \
    case (b)+0x4: case (b)+0x5: case (b)+0x6: case (b)+0x7: \
    case (b)+0x8: case (b)+0x9: case (b)+0xA: case (b)+0xB: \
    case (b)+0xC: case (b)+0xD: case (b)+0xE: case (b)+0xF

#define CASE_1_TO_15(b) \
                  case (b)+0x1: case (b)+0x2: case (b)+0x3: \
    case (b)+0x4: case (b)+0x5: case (b)+0x6: case (b)+0x7: \
    case (b)+0x8: case (b)+0x9: case (b)+0xA: case (b)+0xB: \
    case (b)+0xC: case (b)+0xD: case (b)+0xE: case (b)+0xF

#define CASE_0_TO_14(b) \
    case (b)+0x0: case (b)+0x1: case (b)+0x2: case (b)+0x3: \
    case (b)+0x4: case (b)+0x5: case (b)+0x6: case (b)+0x7: \
    case (b)+0x8: case (b)+0x9: case (b)+0xA: case (b)+0xB: \
    case (b)+0xC: case (b)+0xD: case (b)+0xE

#define CASE_0_TO_11(b) \
    case (b)+0x0: case (b)+0x1: case (b)+0x2: case (b)+0x3: \
    case (b)+0x4: case (b)+0x5: case (b)+0x6: case (b)+0x7: \
    case (b)+0x8: case (b)+0x9: case (b)+0xA: case (b)+0xB

#define FLAG_Z  ((zs & 0xFFFF) == 0)
#define FLAG_S  ((zs & 0x18000) != 0)

/*
 * Loops run as a block. Both functions are called when a LOOP was just taken
 * and its delay slot waits in the pipe; 'loop' points to the start of the
 * loop, in the program. They run whole passes, up to the same point of a later
 * pass, and return how many: never the last one (the LOOP that is not taken),
 * nor more than 'left' instructions. The result is the one of the instructions
 * executed one by one.
 */

/* Are the n bytes of the loop in one window, and not in the RAM that the loop
   itself may write to? */
static int loop_is_fixed(const uint8_t *loop, uint32_t pc, uint32_t n)
{
    return (pc & 0x7FFF) + n <= 0x8000
        && !(loop >= gsu.ram && loop <= gsu.ram + gsu.ram_mask);
}

/*
 * 'total' PLOTs on row y from column x, R1 counting up: a horizontal line of
 * one colour. 'screen' holds the number of bitplanes, the height mode and the
 * tile size, see pixel_offset().
 */
static void plot_run(uint32_t x, uint32_t y, uint32_t total, uint32_t colr,
                     uint32_t por, uint32_t scbase, uint32_t screen)
{
    const uint32_t nplanes = screen >> 8, tile_shift = screen & 15;
    const uint32_t layout = (por & POR_OBJ) ? 3 : (screen >> 4) & 15;
    uint32_t drawn = 0xFF;          /* pixels of a byte that are not transparent */
    uint32_t c0 = colr, c1 = colr;  /* colours of the even and the odd columns   */
    uint32_t n, p;
    uint8_t  fill[8];

    if (nplanes != 8)
    {
        if (por & POR_DITHER)
        {
            if (y & 1) c0 >>= 4;
            else       c1 >>= 4;
        }
        if (!(por & POR_TRANSPARENT))
            drawn = ((c0 & 0x0F) ? 0xAA : 0) | ((c1 & 0x0F) ? 0x55 : 0);
    }
    else if (!(por & POR_TRANSPARENT)
             && !(colr & ((por & POR_FREEZE_HIGH) ? 0x0F : 0xFF)))
    {
        drawn = 0;
    }

    if (drawn != 0)
    {
        /* Planes go by pairs: 2p and 2p + 1 are the two bytes of a halfword
           (the address is even), the pairs are 16 bytes apart in the tile,
           which never crosses the end of the RAM. */
        typedef uint16_t __attribute__((may_alias)) ram16;
        uint32_t fill2[4];

        for (p = 0; p < nplanes; p++)
            fill[p] = (uint8_t)((((c0 >> p) & 1) ? 0xAA : 0) | (((c1 >> p) & 1) ? 0x55 : 0));
        for (p = 0; p < nplanes / 2; p++)
            fill2[p] = fill[2 * p] | ((uint32_t)fill[2 * p + 1] << 8);

        for (n = total; n != 0; )
        {
            const uint32_t a = (scbase + pixel_offset(x, y, layout, tile_shift)) & gsu.ram_mask;
            ram16 *const w = (ram16 *)&gsu.ram[a];
            uint32_t mask = 0xFFu >> (x & 7);
            uint32_t count = 8 - (x & 7);

            if (count > n)
            {
                mask &= 0xFF00u >> ((x & 7) + n);
                count = n;
            }
            mask &= drawn;
            if (mask == 0xFF)
            {
                for (p = 0; p < nplanes / 2; p++)
                    w[p * 8] = (uint16_t)fill2[p];
            }
            else
            {
                mask |= mask << 8;
                for (p = 0; p < nplanes / 2; p++)
                    w[p * 8] = (uint16_t)((w[p * 8] & ~mask) | (fill2[p] & mask));
            }
            x = (x + count) & 0xFF;
            n -= count;
        }
    }
}

/*
 * R13 points to a LOOP followed by PLOT: a horizontal line. One pass is PLOT,
 * LOOP.
 */
static GSU_SEPARATE uint32_t plot_span(uint32_t *r, uint32_t left, const uint8_t *loop,
                                       uint32_t colr, uint32_t por, uint32_t scbase,
                                       uint32_t screen)
{
    uint32_t total;

    if (!loop_is_fixed(loop, r[13], 2) || loop[1] != 0x4C)
        return 0;
    total = r[12] - 1;
    if (total > left / 2)
        total = left / 2;
    plot_run(r[1] & 0xFF, r[2] & 0xFF, total, colr, por, scbase, screen);
    r[1] = (r[1] + total) & 0xFFFF;
    r[12] -= total;
    return total;
}

/*
 * Star Fox fills its polygons with one routine, run once per scanline (here
 * at 01:A752, R13 = A75C):
 *
 *   +0   FROM R7; TO R1; HIB       R1 = left edge
 *        FROM R9; HIB              R0 = right edge
 *        TO R12; SUB R1
 *        BMI +12; INC R12          no span when the right edge is on the left
 *   +10  LOOP; PLOT                the span
 *   +12  WITH R7; ADD R8           next left edge
 *        BPL +26; DEC R11
 *        IWT R0,#0800; ADD R7      below 0: set to 0 unless under -0x800
 *        BMI +26; NOP
 *        IBT R7,#00
 *   +26  WITH R9; ADD R10          the same for the right edge, with R3
 *        ...
 *   +40  FROM R11; AND R3
 *        BNE +0; INC R2            next row while R11 and R3 are not 0
 *   +45  the end
 *
 * Called at the LOOP of the span, taken, its PLOT waiting in the pipe. Ends
 * that span, runs the following rows, each one whole, within 'left'
 * instructions, and stops at +0 or at +45, in the state of the instructions
 * run one by one. Returns how many instructions: 0 when the code is not this
 * routine or when the first row does not fit.
 */
static const uint8_t poly_code[45] =
{
    0xB7, 0x11, 0xC0, 0xB9, 0xC0, 0x1C, 0x61, 0x0B, 0x03, 0xDC, 0x3C, 0x4C,
    0x27, 0x58, 0x0A, 0x0A, 0xEB, 0xF0, 0x00, 0x08, 0x57, 0x0B, 0x03, 0x01,
    0xA7, 0x00, 0x29, 0x5A, 0x0A, 0x0A, 0xE3, 0xF0, 0x00, 0x08, 0x59, 0x0B,
    0x03, 0x01, 0xA9, 0x00, 0xBB, 0x73, 0x08, 0xD4, 0xD2
};

typedef struct poly_state { uint32_t pipe, pc, zs, cy, ov; } poly_state;

/* ADD of the GSU: result and flags */
#define POLY_ADD(d, s, o) \
    do { \
        v = (s) + (o); \
        cy = v >> 16; \
        ov = ~((s) ^ (o)) & ((s) ^ v) & 0x8000; \
        (d) = v & 0xFFFF; \
    } while (0)

/* One edge: WITH Re; ADD Rd; BPL; DEC Rc; IWT R0,#0800; ADD Re; BMI; NOP; IBT Re,#00 */
#define POLY_EDGE(e, d, c) \
    do { \
        POLY_ADD(e, e, d); \
        c = (c - 1) & 0xFFFF; \
        t += 4; \
        if (e & 0x8000) \
        { \
            POLY_ADD(r0, 0x800u, e); \
            t += 4; \
            if (!(r0 & 0x8000)) \
            { \
                e = 0; \
                t++; \
            } \
        } \
    } while (0)

#ifdef GSU_POLY_STATS
uint32_t gsu_poly_calls, gsu_poly_rows, gsu_poly_steps;
#endif

static GSU_SEPARATE uint32_t poly_scanlines(uint32_t *r, uint32_t left, const uint8_t *loop,
                                            uint32_t colr, uint32_t por, uint32_t scbase,
                                            uint32_t screen, poly_state *st)
{
    const uint8_t *const base = loop - 10;
    const uint32_t pc0 = r[13] - 10;
    uint32_t used = 0, first = 1, i;

#ifdef GSU_POLY_STATS
    gsu_poly_calls++;
#endif

    if (base != poly_found)
    {
        if (r[13] < 10 || !loop_is_fixed(base, pc0, sizeof poly_code + 1))
            return 0;
        for (i = 0; i < sizeof poly_code; i++)
            if (base[i] != poly_code[i])
                return 0;
        poly_found = base;
    }

    for (;;)
    {
        uint32_t r0 = r[0], r1 = r[1], r2 = r[2], r3 = r[3], r7 = r[7], r9 = r[9];
        uint32_t r11 = r[11], r12 = r[12];
        uint32_t cy = st->cy, ov = st->ov, v, t, x = 0, npix = 0;

        if (first)
        {
            npix = r12 + 1;         /* the PLOT in the pipe, then R12 passes */
            t = 2 * r12 + 1;
        }
        else
        {
            r1 = r7 >> 8;
            r0 = r9 >> 8;
            v = r0 - r1;
            cy = ((v >> 16) & 1) ^ 1;
            ov = (r0 ^ r1) & (r0 ^ v) & 0x8000;
            r12 = ((v & 0xFFFF) + 1) & 0xFFFF;
            t = 9;
            if (!(v & 0x8000))
            {
                npix = r12;
                t += 2 * npix;
            }
        }
        if (npix != 0)
        {
            x = r1;
            r1 = (r1 + npix) & 0xFFFF;
            r12 = 0;
        }
        POLY_EDGE(r7, r[8], r11);
        POLY_EDGE(r9, r[10], r3);
        r0 = r11 & r3;
        t += 4;
        if (used + t > left)
            break;

        if (npix != 0)
            plot_run(x & 0xFF, r2 & 0xFF, npix, colr, por, scbase, screen);
        r2 = (r2 + 1) & 0xFFFF;
        r[0] = r0; r[1] = r1; r[2] = r2; r[3] = r3; r[7] = r7; r[9] = r9;
        r[11] = r11; r[12] = r12;
        st->zs = r2;
        st->cy = cy;
        st->ov = ov;
        used += t;
        first = 0;
#ifdef GSU_POLY_STATS
        gsu_poly_rows++;
        gsu_poly_steps += t;
#endif
        if (r0 == 0)
        {
            st->pipe = base[sizeof poly_code];
            st->pc = (pc0 + sizeof poly_code + 1) & 0xFFFF;
            return used;
        }
    }
    if (!first)
    {
        st->pipe = base[0];
        st->pc = (pc0 + 1) & 0xFFFF;
    }
    return used;
}

/*
 * The vertices of Star Fox go through two loops, run once per vertex:
 *
 * 01:896A (R13), INC R11 in the delay slot: rotation. Three signed bytes
 * X Y Z are read from the ROM (GETB, INC R14). The matrix is in R5..R9, two
 * signed 8 bit entries a register, the low byte of R9 being a scale:
 *   R0 = (R5l X + R6h Y + R8l Z) * 2, high byte * R9l, stored at R11
 *   then (R5h, R7l, R8h) and (R6l, R7h, R9h) the same way, R11 += 6.
 * 63 instructions a pass, always the same.
 *
 * 01:8A6B (R13), SBK in the delay slot: projection. Three words are read at
 * R7, plus R3, R11 and R9: X, Y, Z. Z is kept under $3000; under $101 the
 * vertex is near (a jump to 8AF5, not done here: that pass is left to the
 * interpreter). 1/Z comes from a ROM table at $896C (bank of ROMB), the
 * screen X and Y (FMULT, ROL, plus the centre at $34 and $36) are stored at
 * R8 with their clip code (bits left, right, top, bottom, against $3A and
 * $3E). The codes are OR-ed into $138, by the SBK of the next pass.
 * 88 to 101 instructions a pass.
 *
 * Both are called at the LOOP, taken, its delay slot waiting in the pipe, and
 * run whole passes up to the same point, as plot_span(): the registers, the
 * flags, the ROM buffer, the last RAM address and the memory are the ones of
 * the instructions run one by one. They return how many instructions, 0 when
 * the code is not the one expected.
 */
static const uint8_t vtx_rot_code[62] =
{
    0x11, 0xEF, 0xDE, 0xB5, 0x14, 0x81, 0x12, 0xEF, 0xDE, 0xB6, 0xC0, 0x82,
    0x14, 0x54, 0x13, 0xEF, 0xDE, 0xB8, 0x83, 0x54, 0x50, 0xC0, 0x89, 0x3B,
    0xDB, 0xDB, 0xB5, 0xC0, 0x14, 0x81, 0xB7, 0x82, 0x14, 0x54, 0xB8, 0xC0,
    0x83, 0x54, 0x50, 0xC0, 0x89, 0x3B, 0xDB, 0xDB, 0xB6, 0x14, 0x81, 0xB7,
    0xC0, 0x82, 0x14, 0x54, 0xB9, 0xC0, 0x83, 0x54, 0x50, 0xC0, 0x89, 0x3B,
    0xDB, 0x3C
};

static const uint8_t vtx_proj_code[125] =
{
    0x47, 0xD7, 0xD7, 0x11, 0x53, 0x47, 0xD7, 0xD7, 0x12, 0x5B, 0x47, 0xD7,
    0xD7, 0x16, 0x59, 0xA4, 0x00, 0xF0, 0x00, 0x30, 0x66, 0x0A, 0x04, 0x01,
    0xF6, 0xFF, 0x2F, 0xF0, 0x00, 0x01, 0x66, 0x0B, 0x05, 0x01, 0xFF, 0xF5,
    0x8A, 0x01, 0x26, 0x3F, 0x71, 0xF0, 0x6C, 0x89, 0x1E, 0x56, 0x16, 0xEF,
    0xDE, 0x26, 0x3D, 0xEF, 0x24, 0x1E, 0xB1, 0x9F, 0x04, 0x3D, 0xA1, 0x1A,
    0x51, 0x20, 0x11, 0x38, 0xD8, 0xD8, 0xB2, 0x9F, 0x04, 0x3D, 0xA2, 0x1B,
    0x52, 0x20, 0x12, 0x38, 0xD8, 0xD8, 0x2E, 0x14, 0x20, 0xB1, 0x0B, 0x09,
    0x01, 0x3D, 0xA5, 0x1D, 0x65, 0x0B, 0x03, 0x01, 0xD4, 0xD4, 0x24, 0x3E,
    0x84, 0x20, 0xB2, 0x0B, 0x09, 0x01, 0x3D, 0xA5, 0x1F, 0x65, 0x0B, 0x03,
    0x01, 0xD4, 0xD4, 0xA0, 0x1F, 0x3D, 0xC4, 0x4D, 0xC4, 0x38, 0xD8, 0xD8,
    0x3D, 0xA6, 0x9C, 0xC6, 0x3C
};

typedef struct vtx_state { uint32_t zs, cy, ov, rombuf, lastram; } vtx_state;

#ifdef GSU_POLY_STATS
uint32_t gsu_vtx_passes[2], gsu_vtx_steps[2];
#endif

/* MULT: 8 x 8 signed, 16 bit result */
#define VTX_MULT(a, b)  ((uint32_t)((int32_t)(int8_t)(a) * (int32_t)(int8_t)(b)) & 0xFFFF)

static int vtx_code_is(const uint8_t *loop, uint32_t pc, const uint8_t *code, uint32_t n,
                       const uint8_t **found)
{
    if (loop == *found)
        return 1;
    if (!loop_is_fixed(loop, pc, n) || memcmp(loop, code, n) != 0)
        return 0;
    *found = loop;
    return 1;
}

static GSU_SEPARATE uint32_t vtx_rotate(uint32_t *r, uint32_t left, const uint8_t *loop,
                                        uint8_t *ram, uint32_t rammask, uint32_t rambase,
                                        const uint8_t *const *romb, vtx_state *st)
{
    uint32_t r0 = r[0], r1 = r[1], r2 = r[2], r3 = r[3], r4 = r[4], r11 = r[11], r14 = r[14];
    const uint32_t r5 = r[5], r6 = r[6], r7 = r[7], r8 = r[8], r9 = r[9];
    uint32_t rombuf = st->rombuf, cy = st->cy, ov = st->ov, v, k, passes;

    if (!vtx_code_is(loop, r[13], vtx_rot_code, sizeof vtx_rot_code, &vtx_rot_found))
        return 0;
    passes = r[12] - 1;             /* the last LOOP is not taken: left to the interpreter */
    if (passes > left / 63)
        passes = left / 63;
    if (passes == 0)
        return 0;

/* ADD R4; ADD R0; HIB; MULT R9; STW (R11) */
#define VTX_ROW() \
    do { \
        r0 = (r0 + r4) & 0xFFFF; \
        v = r0 + r0; \
        cy = v >> 16; \
        ov = (r0 ^ v) & 0x8000; \
        r0 = VTX_MULT((v & 0xFFFF) >> 8, r9); \
        RAM(r11) = (uint8_t)r0; \
        RAM(r11 ^ 1) = (uint8_t)(r0 >> 8); \
    } while (0)

    for (k = 0; k < passes; k++)
    {
        r11 = (r11 + 1) & 0xFFFF;
        r1 = rombuf;
        r14 = (r14 + 1) & 0xFFFF;
        rombuf = ROM_BYTE(r14);
        r4 = VTX_MULT(r5, r1);
        r2 = rombuf;
        r14 = (r14 + 1) & 0xFFFF;
        rombuf = ROM_BYTE(r14);
        r0 = VTX_MULT(r6 >> 8, r2);
        r4 = (r0 + r4) & 0xFFFF;
        r3 = rombuf;
        r14 = (r14 + 1) & 0xFFFF;
        rombuf = ROM_BYTE(r14);
        r0 = VTX_MULT(r8, r3);
        VTX_ROW();
        r11 = (r11 + 2) & 0xFFFF;

        r4 = VTX_MULT(r5 >> 8, r1);
        r0 = VTX_MULT(r7, r2);
        r4 = (r0 + r4) & 0xFFFF;
        r0 = VTX_MULT(r8 >> 8, r3);
        VTX_ROW();
        r11 = (r11 + 2) & 0xFFFF;

        r4 = VTX_MULT(r6, r1);
        r0 = VTX_MULT(r7 >> 8, r2);
        r4 = (r0 + r4) & 0xFFFF;
        r0 = VTX_MULT(r9 >> 8, r3);
        VTX_ROW();
        st->lastram = r11;
        r11 = (r11 + 1) & 0xFFFF;
    }
#undef VTX_ROW

    r[0] = r0; r[1] = r1; r[2] = r2; r[3] = r3; r[4] = r4; r[11] = r11; r[14] = r14;
    r[12] -= passes;
    st->zs = r[12];
    st->cy = cy;
    st->ov = ov;
    st->rombuf = rombuf;
#ifdef GSU_POLY_STATS
    gsu_vtx_passes[0] += passes;
    gsu_vtx_steps[0] += passes * 63;
#endif
    return passes * 63;
}

/* 16 bit word of the RAM as LDW and STW read it (the other byte: a ^ 1),
   and as LMS reads it (a + 1) */
#define VTX_LDW(a)      (RAM(a) | ((uint32_t)RAM((a) ^ 1) << 8))
#define VTX_LMS(a)      (RAM(a) | ((uint32_t)RAM((a) + 1) << 8))
#define VTX_STW(a, v)   do { RAM(a) = (uint8_t)(v); RAM((a) ^ 1) = (uint8_t)((v) >> 8); } while (0)

static GSU_SEPARATE uint32_t vtx_project(uint32_t *r, uint32_t left, const uint8_t *loop,
                                         uint8_t *ram, uint32_t rammask, uint32_t rambase,
                                         const uint8_t *const *romb, vtx_state *st)
{
    uint32_t r0 = r[0], r1 = r[1], r2 = r[2], r4 = r[4], r5 = r[5], r6 = r[6];
    uint32_t r7 = r[7], r8 = r[8], r12 = r[12], r14 = r[14];
    const uint32_t r3 = r[3], r9 = r[9], r11 = r[11];
    uint32_t rombuf = st->rombuf, cy = st->cy, ov = st->ov, lastram = st->lastram;
    uint32_t used = 0, passes = 0;

    if (!vtx_code_is(loop, r[13], vtx_proj_code, sizeof vtx_proj_code, &vtx_proj_found))
        return 0;

    while (r12 > 1 && used + 101 <= left)
    {
        uint32_t t = 25, z, a, s, o, v, p, code;

        /* SBK of the delay slot: done again by the interpreter when the pass
           is left to it, the same bytes */
        VTX_STW(lastram, r0);
        z = (VTX_LDW((r7 + 4) & 0xFFFF) + r9) & 0xFFFF;
        if ((0x3000 - z) & 0x8000)
        {
            z = 0x2FFF;
            t++;
        }
        if (!((0x100 - z) & 0x8000))
            break;                  /* near: 8AF5 */

        r1 = (VTX_LDW(r7) + r3) & 0xFFFF;
        r2 = (VTX_LDW((r7 + 2) & 0xFFFF) + r11) & 0xFFFF;
        r7 = (r7 + 6) & 0xFFFF;

        /* 1/Z: ROM word at $896C + (Z & ~1); R14 then = R4 = 0 */
        a = (0x896C + (z & 0xFFFE)) & 0xFFFF;
        v = ROM_BYTE(a);
        a = (a + 1) & 0xFFFF;
        r6 = v | ((uint32_t)ROM_BYTE(a) << 8);
        r4 = 0;
        r14 = r4;
        rombuf = ROM_BYTE(r14);
        t += 38;

        /* FROM Rc; FMULT; ROL; LMS Rc,(centre); ADD Rc; MOVE Rc,R0; STW (R8) */
#define VTX_SCREEN(c, centre) \
        do { \
            p = (uint32_t)(SEXT16(c) * SEXT16(r6)); \
            v = p >> 16; \
            cy = (p >> 15) & 1; \
            s = ((v << 1) | cy) & 0xFFFF; \
            o = VTX_LMS(centre); \
            v = s + o; \
            cy = v >> 16; \
            ov = ~(s ^ o) & (s ^ v) & 0x8000; \
            c = r0 = v & 0xFFFF; \
            VTX_STW(r8, r0); \
            r8 = (r8 + 2) & 0xFFFF; \
        } while (0)

        VTX_SCREEN(r1, 0x34);
        VTX_SCREEN(r2, 0x36);
#undef VTX_SCREEN
        r4 = r14;
        code = r4;

        /* MOVES R0,Rc; BMI; LMS R5,(limit); SUB R5; BMI; INC R4; INC R4 */
#define VTX_CLIP(c, limit) \
        do { \
            r0 = c; \
            ov = c & 0x80; \
            t += 4; \
            if (c & 0x8000) \
            { \
                code++; \
                t += 1; \
            } \
            else \
            { \
                r5 = VTX_LMS(limit); \
                v = c - r5; \
                cy = ((v >> 16) & 1) ^ 1; \
                ov = (c ^ r5) & (c ^ v) & 0x8000; \
                r0 = v & 0xFFFF; \
                t += 5; \
                if (!(r0 & 0x8000)) \
                { \
                    code += 2; \
                    t += 2; \
                } \
            } \
        } while (0)

        VTX_CLIP(r1, 0x3A);
        r4 = code = VTX_MULT(code, 4);
        t += 3;
        VTX_CLIP(r2, 0x3E);
#undef VTX_CLIP
        r4 = code;

        /* IBT R0,#1F; XOR R4; SWAP; OR R4; STW (R8); LMS R6,($138); OR R6; LOOP */
        r0 = (0x1F ^ r4) & 0xFFFF;
        r0 = (((r0 << 8) | (r0 >> 8)) & 0xFFFF) | r4;
        VTX_STW(r8, r0);
        r8 = (r8 + 2) & 0xFFFF;
        r6 = VTX_LMS(0x138);
        lastram = 0x138;
        r0 |= r6;
        r12--;
        t += 12;

        used += t;
        passes++;
        /* the pass is done: its registers are kept */
        r[0] = r0; r[1] = r1; r[2] = r2; r[4] = r4; r[5] = r5; r[6] = r6;
        r[7] = r7; r[8] = r8; r[12] = r12; r[14] = r14;
        st->zs = r12;
        st->cy = cy;
        st->ov = ov;
        st->rombuf = rombuf;
        st->lastram = lastram;
    }
#ifdef GSU_POLY_STATS
    gsu_vtx_passes[1] += passes;
    gsu_vtx_steps[1] += used;
#endif
    return used;
}
#undef VTX_LDW
#undef VTX_LMS
#undef VTX_STW

/*
 * Star Fox draws its textured polygons a row at a time, one pass a pixel
 * (01:A4D2, R13):
 *
 *   MERGE; AND R3              texel: high bytes of R7 (V) and R8 (U), masked
 *   TO R14; ADD R4             plus the texture, in the bank of ROMB
 *   WITH R7; ADD R6            next V
 *   WITH R8; ADD R5            next U
 *   GETC; LOOP; PLOT           the colour of the texel, the pixel
 *
 * 11 instructions a pass. Called at the LOOP, taken, the PLOT waiting in the
 * pipe, as plot_span(): runs whole passes up to the same point, in the state
 * of the instructions run one by one. Returns how many instructions, 0 when
 * the code is not this one.
 */
static const uint8_t tex_code[10] = { 0x70, 0x73, 0x1E, 0x54, 0x27, 0x56, 0x28, 0x55, 0xDF, 0x3C };

typedef struct tex_state { uint32_t zs, cy, ov, rombuf, colr; } tex_state;

#ifdef GSU_POLY_STATS
uint32_t gsu_tex_calls, gsu_tex_pixels;
#endif

static GSU_SEPARATE uint32_t tex_span(uint32_t *r, uint32_t left, const uint8_t *loop,
                                      const uint8_t *const *romb, uint32_t por, uint32_t scbase,
                                      uint32_t screen, tex_state *st)
{
    const uint32_t nplanes = screen >> 8, tile_shift = screen & 15;
    const uint32_t layout = (por & POR_OBJ) ? 3 : (screen >> 4) & 15;
    uint8_t *const ram = gsu.ram;
    const uint32_t rammask = gsu.ram_mask;
    const uint32_t y = r[2] & 0xFF, r3 = r[3], r4 = r[4], r5 = r[5], r6 = r[6];
    uint32_t r0 = r[0], r1 = r[1], r7 = r[7], r8 = r[8], r14 = r[14];
    uint32_t colr = st->colr, rombuf = st->rombuf, cy = st->cy, ov = st->ov;
    uint32_t v, k, passes;

#ifdef GSU_POLY_STATS
    gsu_tex_calls++;
#endif
    if (!vtx_code_is(loop, r[13], tex_code, sizeof tex_code, &tex_found))
        return 0;
    passes = r[12] - 1;             /* the last LOOP is not taken: left to the interpreter */
    if (passes > left / 11)
        passes = left / 11;
    if (passes == 0)
        return 0;

    for (k = 0; k < passes; k++)
    {
        /* PLOT, as the interpreter does it */
        const uint32_t x = r1 & 0xFF;
        uint32_t c = colr;

        r1 = (r1 + 1) & 0xFFFF;
        if (nplanes != 8)
        {
            if ((por & POR_DITHER) && ((x ^ y) & 1))
                c >>= 4;
            if (!(por & POR_TRANSPARENT) && !(c & 0x0F))
                goto plotted;
        }
#ifdef GSU_LEGACY_COMPAT
        else if ((por & POR_OBJ) && !(por & POR_TRANSPARENT) && !(c & 0x0F))
            goto plotted;
#else
        else if (!(por & POR_TRANSPARENT)
                 && !(c & ((por & POR_FREEZE_HIGH) ? 0x0F : 0xFF)))
            goto plotted;
#endif
        {
            const uint32_t a = scbase + pixel_offset(x, y, layout, tile_shift);
            const uint32_t bit = 0x80u >> (x & 7);
            uint32_t p;

            for (p = 0; p < nplanes; p++)
            {
                uint8_t *b = &ram[(a + ((p >> 1) << 4) + (p & 1)) & rammask];

                if ((c >> p) & 1) *b |= (uint8_t)bit;
                else              *b &= (uint8_t)~bit;
            }
        }
    plotted:
        /* MERGE; AND R3; TO R14; ADD R4: the ROM buffer is loaded */
        r0 = ((r7 & 0xFF00) | (r8 >> 8)) & r3;
        r14 = (r0 + r4) & 0xFFFF;
        rombuf = ROM_BYTE(r14);
        r7 = (r7 + r6) & 0xFFFF;
        v = r8 + r5;
        cy = v >> 16;
        ov = ~(r8 ^ r5) & (r8 ^ v) & 0x8000;
        r8 = v & 0xFFFF;
        /* GETC */
        v = rombuf;
        if (por & POR_HIGH_NIBBLE)
            v = (v & 0xF0) | (v >> 4);
        if (por & POR_FREEZE_HIGH)
            colr = (colr & 0xF0) | (v & 0x0F);
        else
            colr = v;
    }

    r[0] = r0; r[1] = r1; r[7] = r7; r[8] = r8; r[14] = r14;
    r[12] -= passes;
    st->zs = r[12];
    st->cy = cy;
    st->ov = ov;
    st->rombuf = rombuf;
    st->colr = colr;
#ifdef GSU_POLY_STATS
    gsu_tex_pixels += passes;
#endif
    return passes * 11;
}

/*
 * Fills 'words' 16-bit words at p (2-byte aligned) with v16, 32 bits at a
 * time. The memset of newlib nano writes one byte per loop: Star Fox clears
 * its 21 KB picture with fill_words() for every image, and that byte loop
 * took 5 % of the time of its intro.
 */
__attribute__((optimize("no-tree-loop-distribute-patterns")))
static inline void fill16(uint8_t *p, uint32_t v16, uint32_t words)
{
    uint32_t v = v16 | (v16 << 16), *w;

    if (((uintptr_t)p & 2) && words)
    {
        *(uint16_t *)p = (uint16_t)v16;
        p += 2;
        words--;
    }
    w = (uint32_t *)p;
    for (; words >= 8; words -= 8, w += 4)
    {
        w[0] = v; w[1] = v; w[2] = v; w[3] = v;
    }
    for (; words >= 2; words -= 2)
        *w++ = v;
    if (words)
        *(uint16_t *)w = (uint16_t)v16;
}

/*
 * R13 points to STW (R1), INC R1, LOOP, INC R1: memory filled with R0. One
 * pass is INC R1 (delay slot), STW, INC R1, LOOP. Only for even addresses, up
 * to the end of the bank.
 */
static GSU_SEPARATE uint32_t fill_words(uint32_t *r, uint32_t left, const uint8_t *loop,
                                        uint32_t rambase)
{
    uint32_t total, n;
    uint8_t *p;

    if (!loop_is_fixed(loop, r[13], 4) || loop[1] != 0xD1 || loop[2] != 0x3C || loop[3] != 0xD1)
        return 0;
    if (!(r[1] & 1) || r[1] == 0xFFFF)
        return 0;

    total = r[12] - 1;
    if (total > left / 4)
        total = left / 4;
    n = (0xFFFF - r[1]) / 2;                    /* words left in the bank */
    if (total > n)
        total = n;
    p = &gsu.ram[(rambase | (r[1] + 1)) & gsu.ram_mask];
    n = (uint32_t)(gsu.ram + gsu.ram_mask + 1 - p) / 2;  /* and in the RAM */
    if (total > n)
        total = n;

    fill16(p, r[0] & 0xFFFF, total);     /* p[0] = low byte, p[1] = high */
    r[1] += 2 * total;
    r[12] -= total;
    return total;
}

/* SFR only, from the state kept by a running program (see gsu_sync()): the
   65816 reads it again and again while it waits for the STOP. */
void gsu_sync_sfr(void)
{
#ifdef GSU_ASM
    if (gsu_live)
    {
        const gsu_asm_state *const st = &gsu_st;
        const uint32_t zs = st->zs;
        uint32_t sfr = st->sfr;

        sfr &= ~(uint32_t)(GSU_SFR_Z | GSU_SFR_S | GSU_SFR_CY | GSU_SFR_OV
                           | GSU_SFR_ALT1 | GSU_SFR_ALT2 | GSU_SFR_B);
        if (FLAG_Z)  sfr |= GSU_SFR_Z;
        if (FLAG_S)  sfr |= GSU_SFR_S;
        if (st->cy)  sfr |= GSU_SFR_CY;
        if (st->ov)  sfr |= GSU_SFR_OV;
        sfr |= st->mode << 8;
        WR16(gsu.io + GSU_IO_SFR, sfr);
    }
#endif
}

GSU_CODE
uint32_t gsu_run(uint32_t max_steps)
{
    uint8_t *const io = gsu.io;
    uint8_t *const ram = gsu.ram;
    const uint32_t rammask = gsu.ram_mask;
    const uint8_t *const *prg;      /* program bank windows  */
    const uint8_t *const *romb;     /* ROM data bank windows */

    const uint8_t *code;            /* see CODE_WINDOW()     */

    /* The registers are 32 bit words for the sake of ARM, where halfword
       loads are slower. They always hold 16 bit values. */
    uint32_t r[16];
    uint32_t sfr, pc, pipe, mode, zs, cy, ov;
    uint32_t sreg, dreg, colr, por, rombuf, lastram, cache_on;
    uint32_t pbr, rombr, rambase, cbr;
    uint32_t scbase, tile_shift, nplanes, height_mode, irq_masked;
    uint32_t left, i;

    if (io == NULL)
        return 0;

#ifdef GSU_ASM
    if (gsu_live)
    {
        /* the program goes on from the state of the last slice; with 0
           steps (gsu_sync) or at the STOP, the image is written */
        gsu_asm_state *const st = &gsu_st;

        if (max_steps != 0)
        {
            st->left = max_steps;
            gsu_asm_loop(st);
            if (st->sfr & GSU_SFR_G)
                return max_steps - st->left;
        }
        gsu_live = 0;
        GSU_ST_LOCALS(GSU_ST_FROM)
        memcpy(r, st->r, sizeof(r));
        goto write_back;
    }
#endif

    /* ---- read the register image ---- */
    for (i = 0; i < 16; i++)
        r[i] = RD16(io + GSU_IO_R(i));
    pc = r[15];
    sfr = RD16(io + GSU_IO_SFR);
    pbr = io[GSU_IO_PBR];
    rombr = io[GSU_IO_ROMBR];
    rambase = (uint32_t)(io[GSU_IO_RAMBR] & 3) << 16;
    cbr = RD16(io + GSU_IO_CBR);
    irq_masked = io[GSU_IO_CFGR] & GSU_CFGR_IRQ;

    zs = ((sfr & GSU_SFR_Z) ? 0 : 1) | ((sfr & GSU_SFR_S) ? 0x10000 : 0);
    cy = (sfr & GSU_SFR_CY) ? 1 : 0;
    ov = sfr & GSU_SFR_OV;
    mode = (sfr >> 8) & MODE_MASK;

    {
        /* depth 2 is reserved on the chip: four planes in 64 byte tiles */
        static const uint8_t shift_of_depth[4] = { 4, 5, 6, 6 };
        static const uint8_t planes_of_depth[4] = { 2, 4, 4, 8 };
        uint32_t scmr = io[GSU_IO_SCMR];
        uint32_t md = scmr & GSU_SCMR_MD;

        tile_shift = shift_of_depth[md];
        nplanes = planes_of_depth[md];
        height_mode = ((scmr & GSU_SCMR_HT0) ? 1 : 0) | ((scmr & GSU_SCMR_HT1) ? 2 : 0);
        scbase = (uint32_t)io[GSU_IO_SCBR] << 10;

        pipe = gsu.pipe;
        sreg = gsu.sreg;
        dreg = gsu.dreg;
        colr = gsu.colr;
        por = gsu.por;
        rombuf = gsu.rom_buffer;
        lastram = gsu.last_ram_addr;
        cache_on = gsu.cache_on;

        prg = &gsu.blk[(pbr & 0x7F) * 2];
        CODE_WINDOW();
        romb = &gsu.blk[(rombr & 0x7F) * 2];

        left = max_steps;
        if (!can_execute(pbr, pc, cbr, scmr, cache_on))
        {
            sfr &= ~(uint32_t)GSU_SFR_G;
            goto write_back;
        }
    }

    sfr &= ~(uint32_t)GSU_SFR_IRQ;
#ifndef GSU_LEGACY_COMPAT
    /* The buffer is loaded when R14 is written, from the bank selected at that
       time. A program resumed after a slice keeps it: it may have changed ROMB
       since (Star Fox does). */
    if (!gsu.paused || r[14] != gsu.paused_r14)
#endif
        rombuf = ROM_BYTE(r[14]);

    if (!(sfr & GSU_SFR_G))
        goto write_back;

#ifdef GSU_ASM
    if (gsu_use_asm && left != 0)
    {
        gsu_asm_state *const st = &gsu_st;

        memcpy(st->r, r, sizeof(r));
        st->ram = ram;
        st->rammask = rammask;
        GSU_ST_LOCALS(GSU_ST_TO)
        gsu_asm_loop(st);
        GSU_ST_LOCALS(GSU_ST_FROM)
        memcpy(r, st->r, sizeof(r));
        gsu_live = (sfr & GSU_SFR_G) && gsu_keep_state;
        goto write_back;
    }
#endif

    for (; left != 0; left--)
    {
        const uint32_t op = pipe;
        const uint32_t n = op & 15;
        uint32_t s, o, v;

        r[15] = pc;
        FETCH();
        COVER(mode & 3, op);

#include "gsu_ops.inc"
    }

write_back:
    for (i = 0; i < 15; i++)
        WR16(io + GSU_IO_R(i), r[i]);
    WR16(io + GSU_IO_R(15), pc);

    sfr &= ~(uint32_t)(GSU_SFR_Z | GSU_SFR_S | GSU_SFR_CY | GSU_SFR_OV
                       | GSU_SFR_ALT1 | GSU_SFR_ALT2 | GSU_SFR_B);
    if (FLAG_Z) sfr |= GSU_SFR_Z;
    if (FLAG_S) sfr |= GSU_SFR_S;
    if (cy)     sfr |= GSU_SFR_CY;
    if (ov)     sfr |= GSU_SFR_OV;
    sfr |= mode << 8;
    WR16(io + GSU_IO_SFR, sfr);

    io[GSU_IO_PBR] = (uint8_t)pbr;
    io[GSU_IO_ROMBR] = (uint8_t)rombr;
    io[GSU_IO_RAMBR] = (uint8_t)(rambase >> 16);
    WR16(io + GSU_IO_CBR, cbr);

    gsu.pipe = (uint8_t)pipe;
    gsu.sreg = (uint8_t)sreg;
    gsu.dreg = (uint8_t)dreg;
    gsu.colr = (uint8_t)colr;
    gsu.por = (uint8_t)por;
    gsu.rom_buffer = (uint8_t)rombuf;
    gsu.last_ram_addr = (uint16_t)lastram;
    gsu.cache_on = (uint8_t)cache_on;
    gsu.paused = (sfr & GSU_SFR_G) != 0;
    gsu.paused_r14 = (uint16_t)r[14];

    return max_steps - left;
}

#ifdef GSU_ASM
/*
 * One opcode for the assembly loop, with the code of gsu_run(): the loop has
 * done the prefetch (r[15], pipe, pc), as gsu_run() does before its switch.
 */
GSU_SEPARATE uint32_t gsu_asm_exec(gsu_asm_state *st, uint32_t opcode)
{
    uint8_t *const ram = st->ram;
    const uint32_t rammask = st->rammask;
    uint32_t *const r = st->r;
    const uint8_t *code;
    const uint8_t *const *prg;
    const uint8_t *const *romb;
    uint32_t sfr, pc, pipe, mode, zs, cy, ov;
    uint32_t sreg, dreg, colr, por, rombuf, lastram, cache_on;
    uint32_t pbr, rombr, rambase, cbr;
    uint32_t scbase, tile_shift, nplanes, height_mode, irq_masked;
    uint32_t left, i, once, stopped = 0;

    GSU_ST_LOCALS(GSU_ST_FROM)
    (void)irq_masked;

    for (once = 1; once; once = 0)
    {
        const uint32_t op = opcode;
        const uint32_t n = op & 15;
        uint32_t s, o, v;

#include "gsu_ops.inc"
    }
    goto store;

write_back:
    stopped = 1;
store:
    GSU_ST_LOCALS(GSU_ST_TO)
    return stopped;
}
#endif
