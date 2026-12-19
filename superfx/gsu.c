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

/* Code and ROM data, 'a' being a 16 bit address. */
#define FETCH(a)        (prg[(a) >> 15][(a) & 0x7FFF])
#define ROM_BYTE(a)     (romb[(a) >> 15][(a) & 0x7FFF])

/* Data RAM in the bank selected by RAMBR, 'a' being a 16 bit address. */
#define RAM(a)          (ram[(rambase | (a)) & rammask])

/* Screen RAM, 'a' being an offset from the start of the cartridge RAM. */
#define VRAM(a)         (ram[(a) & rammask])

/* Next byte of the instruction stream (immediate operands). */
#define OPERAND(dst) \
    do { (dst) = pipe; pipe = FETCH(pc); pc = (pc + 1) & 0xFFFF; } while (0)

/* Register write: R14 refills the ROM buffer, R15 is a jump. */
#define SET_REG(idx, val) \
    do { \
        uint32_t i_ = (idx), v_ = (val) & 0xFFFF; \
        r[i_] = (uint16_t)v_; \
        if (i_ >= 14) { \
            if (i_ == 14) rombuf = ROM_BYTE(v_); \
            else pc = v_; \
        } \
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

GSU_CODE
uint32_t gsu_run(uint32_t max_steps)
{
    uint8_t *const io = gsu.io;
    uint8_t *const ram = gsu.ram;
    const uint32_t rammask = gsu.ram_mask;
    const uint8_t *const *prg;      /* program bank windows  */
    const uint8_t *const *romb;     /* ROM data bank windows */

    uint16_t r[16];
    uint32_t sfr, pc, pipe, mode, zs, cy, ov;
    uint32_t sreg, dreg, colr, por, rombuf, lastram, cache_on;
    uint32_t pbr, rombr, rambase, cbr;
    uint32_t scbase, tile_shift, nplanes, height_mode, irq_masked;
    uint32_t left, i;

    if (io == NULL)
        return 0;

    /* ---- read the register image ---- */
    for (i = 0; i < 16; i++)
        r[i] = (uint16_t)RD16(io + GSU_IO_R(i));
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

    for (; left != 0; left--)
    {
        const uint32_t op = pipe;
        const uint32_t n = op & 15;
        uint32_t s, o, v;

        r[15] = (uint16_t)pc;
        pipe = FETCH(pc);
        pc = (pc + 1) & 0xFFFF;
        COVER(mode & 3, op);

        switch (op)
        {
        /* ---------------- control ---------------- */
        case 0x00:  /* STOP */
            sfr &= ~(uint32_t)GSU_SFR_G;
            if (!irq_masked)
                sfr |= GSU_SFR_IRQ;
            por = 0;
            pipe = 0x01;
            mode = 0; sreg = 0; dreg = 0;
            left--;
            goto write_back;

        case 0x01:  /* NOP */
            break;

        case 0x02:  /* CACHE */
            cbr = r[15] & 0xFFF0;
            cache_on = 1;
            break;

        case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0A:
        case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:
        {
            /* BRA BGE BLT BNE BEQ BPL BMI BCC BCS BVC BVS */
            uint32_t taken, disp;

            switch (op)
            {
            default:   taken = 1; break;
            case 0x06: taken = FLAG_S == (ov != 0); break;
            case 0x07: taken = FLAG_S != (ov != 0); break;
            case 0x08: taken = !FLAG_Z; break;
            case 0x09: taken = FLAG_Z; break;
            case 0x0A: taken = !FLAG_S; break;
            case 0x0B: taken = FLAG_S; break;
            case 0x0C: taken = !cy; break;
            case 0x0D: taken = cy; break;
            case 0x0E: taken = !ov; break;
            case 0x0F: taken = ov != 0; break;
            }
            OPERAND(disp);
            if (taken)
                pc = (pc - 1 + SEXT8(disp)) & 0xFFFF;
            continue;   /* a branch keeps the prefix state */
        }

        case 0x3C:  /* LOOP */
            r[12]--;
            zs = r[12];
            if (r[12] != 0)
                pc = r[13];
            break;

        case 0x98: case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D:
            if (mode & MODE_ALT1)
            {
                /* LJMP: bank from Rn, address from the source register */
                pbr = r[n] & 0x7F;
                prg = &gsu.blk[pbr * 2];
                pc = r[sreg];
                cbr = pc & 0xFFF0;
                cache_on = 1;
            }
            else
            {
                pc = r[n];  /* JMP */
            }
            break;

        case 0x91: case 0x92: case 0x93: case 0x94:  /* LINK #n */
            r[11] = (uint16_t)(r[15] + n);
            break;

        /* ---------------- prefixes ---------------- */
        CASE_16(0x10):  /* TO Rn, or MOVE Rn,Rs after WITH */
            if (mode & MODE_B)
            {
                SET_REG(n, r[sreg]);
                break;
            }
            dreg = n;
            continue;

        CASE_16(0x20):  /* WITH Rn */
            sreg = dreg = n;
            mode |= MODE_B;
            continue;

        CASE_16(0xB0):  /* FROM Rn, or MOVES Rd,Rn after WITH */
            if (mode & MODE_B)
            {
                v = r[n];
                SET_REG(dreg, v);
                zs = v;
                ov = v & 0x80;
                break;
            }
            sreg = n;
            continue;

        case 0x3D:  /* ALT1 */
        case 0x3E:  /* ALT2 */
        case 0x3F:  /* ALT3 */
            mode = (mode | (op - 0x3C)) & ~(uint32_t)MODE_B;
            continue;

        /* ---------------- shifts, single operand ---------------- */
        case 0x03:  /* LSR */
            s = r[sreg];
            cy = s & 1;
            v = s >> 1;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x04:  /* ROL */
            s = r[sreg];
            v = ((s << 1) | cy) & 0xFFFF;
            cy = s >> 15;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x97:  /* ROR */
            s = r[sreg];
            v = (s >> 1) | (cy << 15);
            cy = s & 1;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x96:  /* ASR, DIV2 (ALT1: -1 gives 0) */
            s = r[sreg];
            cy = s & 1;
            v = (uint32_t)(SEXT16(s) >> 1) & 0xFFFF;
#ifdef GSU_LEGACY_COMPAT
            if ((mode & MODE_ALT1) && v == 0xFFFF)  /* -2 gives 0 as well */
#else
            if ((mode & MODE_ALT1) && s == 0xFFFF)
#endif
                v = 0;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x4D:  /* SWAP */
            s = r[sreg];
            v = ((s << 8) | (s >> 8)) & 0xFFFF;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x4F:  /* NOT */
            v = ~(uint32_t)r[sreg] & 0xFFFF;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x95:  /* SEX */
            v = SEXT8(r[sreg]) & 0xFFFF;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x9E:  /* LOB */
            v = r[sreg] & 0xFF;
            SET_REG(dreg, v);
            zs = v << 8;
            break;

        case 0xC0:  /* HIB */
            v = r[sreg] >> 8;
            SET_REG(dreg, v);
            zs = v << 8;
            break;

        case 0x70:  /* MERGE */
            v = (r[7] & 0xFF00) | (r[8] >> 8);
            SET_REG(dreg, v);
            ov = v & 0xC0C0;
            cy = (v & 0xE0E0) != 0;
            zs = ((v & 0xF0F0) ? 0 : 1) | ((v & 0x8080) ? 0x10000 : 0);
            break;

        /* ---------------- arithmetic and logic ---------------- */
        CASE_16(0x50):  /* ADD Rn, ADC Rn, ADD #n, ADC #n */
            s = r[sreg];
            o = (mode & MODE_ALT2) ? n : r[n];
            v = s + o + ((mode & MODE_ALT1) ? cy : 0);
            cy = v >> 16;
            ov = ~(s ^ o) & (s ^ v) & 0x8000;
            v &= 0xFFFF;
            SET_REG(dreg, v);
            zs = v;
            break;

        CASE_16(0x60):  /* SUB Rn, SBC Rn, SUB #n, CMP Rn */
            s = r[sreg];
            o = ((mode & 3) == MODE_ALT2) ? n : r[n];
            v = s - o - (((mode & 3) == MODE_ALT1) ? (cy ^ 1) : 0);
            cy = ((v >> 16) & 1) ^ 1;
            ov = (s ^ o) & (s ^ v) & 0x8000;
            v &= 0xFFFF;
            if ((mode & 3) != 3)
                SET_REG(dreg, v);
            zs = v;
            break;

        CASE_1_TO_15(0x70):  /* AND Rn, BIC Rn, AND #n, BIC #n */
            o = (mode & MODE_ALT2) ? n : r[n];
#ifdef GSU_LEGACY_COMPAT
            if ((mode & 3) == 3)    /* BIC Rn behaves as AND Rn */
#else
            if (mode & MODE_ALT1)
#endif
                o = ~o;
            v = r[sreg] & o & 0xFFFF;
            SET_REG(dreg, v);
            zs = v;
            break;

        CASE_1_TO_15(0xC0):  /* OR Rn, XOR Rn, OR #n, XOR #n */
            o = (mode & MODE_ALT2) ? n : r[n];
            v = (mode & MODE_ALT1) ? (r[sreg] ^ o) : (r[sreg] | o);
            SET_REG(dreg, v);
            zs = v;
            break;

        CASE_0_TO_14(0xD0):  /* INC Rn */
            v = (r[n] + 1u) & 0xFFFF;
            SET_REG(n, v);
            zs = v;
            break;

        CASE_0_TO_14(0xE0):  /* DEC Rn */
            v = (r[n] - 1u) & 0xFFFF;
            SET_REG(n, v);
            zs = v;
            break;

        CASE_16(0x80):  /* MULT Rn, UMULT Rn, MULT #n, UMULT #n: 8x8 */
            s = r[sreg];
            o = (mode & MODE_ALT2) ? n : r[n];
            if (mode & MODE_ALT1)
                v = (s & 0xFF) * (o & 0xFF);
            else
                v = (uint32_t)((int32_t)SEXT8(s) * (int32_t)SEXT8(o)) & 0xFFFF;
            SET_REG(dreg, v);
            zs = v;
            break;

        case 0x9F:  /* FMULT, LMULT: 16x16 signed, by R6 */
        {
            uint32_t product = (uint32_t)(SEXT16(r[sreg]) * SEXT16(r[6]));

            v = product >> 16;
            cy = (product >> 15) & 1;
            if (mode & MODE_ALT1)
            {
                /* LMULT: low word in R4, unless R4 is also the destination,
                   in which case the high word wins and gives the carry */
                r[4] = (uint16_t)product;
                if (dreg == 4)
                    cy = (v >> 15) & 1;
            }
            SET_REG(dreg, v);
            zs = v;
            break;
        }

        /* ---------------- memory ---------------- */
        CASE_0_TO_11(0x30):  /* STW (Rn), STB (Rn) */
            s = r[sreg];
            o = r[n];
            lastram = o;
            RAM(o) = (uint8_t)s;
            if (!(mode & MODE_ALT1))
                RAM(o ^ 1) = (uint8_t)(s >> 8);
            break;

        CASE_0_TO_11(0x40):  /* LDW (Rn), LDB (Rn) */
            o = r[n];
            lastram = o;
            v = RAM(o);
            if (!(mode & MODE_ALT1))
                v |= (uint32_t)RAM(o ^ 1) << 8;
            SET_REG(dreg, v);
            break;

        case 0x90:  /* SBK: store back at the last RAM address used */
            s = r[sreg];
            RAM(lastram) = (uint8_t)s;
            RAM(lastram ^ 1) = (uint8_t)(s >> 8);
            break;

        CASE_16(0xA0):  /* IBT Rn,#pp / LMS Rn,(yy) / SMS (yy),Rn */
            OPERAND(o);
            if (mode & MODE_ALT1)
            {
                o <<= 1;
                lastram = o;
                v = RAM(o) | ((uint32_t)RAM(o + 1) << 8);
                SET_REG(n, v);
            }
            else if (mode & MODE_ALT2)
            {
                o <<= 1;
                lastram = o;
                RAM(o) = (uint8_t)r[n];
                RAM(o + 1) = (uint8_t)(r[n] >> 8);
            }
            else
            {
                SET_REG(n, SEXT8(o));
            }
            break;

        CASE_16(0xF0):  /* IWT Rn,#xx / LM Rn,(xx) / SM (xx),Rn */
            OPERAND(o);
            OPERAND(v);
            o |= v << 8;
            if (mode & MODE_ALT1)
            {
                lastram = o;
                v = RAM(o) | ((uint32_t)RAM(o ^ 1) << 8);
                SET_REG(n, v);
            }
            else if (mode & MODE_ALT2)
            {
                lastram = o;
                RAM(o) = (uint8_t)r[n];
                RAM(o ^ 1) = (uint8_t)(r[n] >> 8);
            }
            else
            {
                SET_REG(n, o);
            }
            break;

        /* ---------------- ROM buffer, bank registers ---------------- */
        case 0xEF:  /* GETB, GETBH, GETBL, GETBS */
            switch (mode & 3)
            {
            default: v = rombuf; break;
            case 1:  v = (r[sreg] & 0x00FF) | (rombuf << 8); break;
            case 2:  v = (r[sreg] & 0xFF00) | rombuf; break;
            case 3:  v = SEXT8(rombuf); break;
            }
            SET_REG(dreg, v);
            break;

        case 0xDF:  /* GETC, RAMB (ALT2), ROMB (ALT3) */
            if ((mode & 3) == 2)
            {
                rambase = (uint32_t)(r[sreg] & 3) << 16;
                break;
            }
            if ((mode & 3) == 3)
            {
                rombr = r[sreg] & 0x7F;
                romb = &gsu.blk[rombr * 2];
                break;
            }
            v = rombuf;
            goto set_colour;

        /* ---------------- plotting ---------------- */
        case 0x4E:  /* COLOR, CMODE (ALT1) */
            if (mode & MODE_ALT1)
            {
                por = r[sreg] & 0xFF;
                break;
            }
            v = r[sreg] & 0xFF;
        set_colour:
            if (por & POR_HIGH_NIBBLE)
                v = (v & 0xF0) | (v >> 4);
            if (por & POR_FREEZE_HIGH)
                colr = (colr & 0xF0) | (v & 0x0F);
            else
                colr = v;
            break;

        case 0x4C:  /* PLOT, RPIX (ALT1) */
        {
            const uint32_t x = r[1] & 0xFF;
            const uint32_t y = r[2] & 0xFF;
            const uint32_t a = scbase + pixel_offset(x, y, (por & POR_OBJ) ? 3 : height_mode, tile_shift);
            const uint32_t bit = 0x80u >> (x & 7);
            uint32_t p, c;

            if (mode & MODE_ALT1)
            {
                v = 0;
                for (p = 0; p < nplanes; p++)
                    if (VRAM(a + ((p >> 1) << 4) + (p & 1)) & bit)
                        v |= 1u << p;
                SET_REG(dreg, v);
#ifndef GSU_LEGACY_COMPAT
                zs = v;
#endif
                break;
            }

            r[1]++;
            c = colr;
            if (nplanes != 8)
            {
                if ((por & POR_DITHER) && ((x ^ y) & 1))
                    c >>= 4;
                if (!(por & POR_TRANSPARENT) && !(c & 0x0F))
                    break;
            }
#ifdef GSU_LEGACY_COMPAT
            else if ((por & POR_OBJ) && !(por & POR_TRANSPARENT) && !(c & 0x0F))
                break;
#else
            else if (!(por & POR_TRANSPARENT)
                     && !(c & ((por & POR_FREEZE_HIGH) ? 0x0F : 0xFF)))
                break;      /* 256 colours: no dithering, 8 bit test */
#endif
            for (p = 0; p < nplanes; p++)
            {
                uint8_t *b = &VRAM(a + ((p >> 1) << 4) + (p & 1));

                if ((c >> p) & 1) *b |= (uint8_t)bit;
                else              *b &= (uint8_t)~bit;
            }
            break;
        }

        default:
            /* 0x3C..0x4B gaps etc. are all decoded above; nothing is left. */
            break;
        }

        /* End of a complete instruction: the prefix state is consumed. */
        mode = 0;
        sreg = 0;
        dreg = 0;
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
    gsu.paused_r14 = r[14];

    return max_steps - left;
}
