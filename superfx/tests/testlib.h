/*
 * Shared by the GSU tests: deterministic random numbers, a CRC, and the
 * random scenario generator used by both the differential test and the
 * golden (regression) test.
 *
 * Everything here is deterministic and uses fixed-width integers only, so
 * a given seed produces the same scenario on a PC and on the DS.
 */
#ifndef GSU_TESTLIB_H_
#define GSU_TESTLIB_H_

#include <stdint.h>
#include <string.h>
#include "../gsu.h"

/* ---------------- random numbers (xorshift64*) ---------------- */

typedef struct { uint64_t s; } rng_t;

static inline void rng_seed(rng_t *g, uint64_t seed)
{
    g->s = seed * 0x9E3779B97F4A7C15ull + 0x1234567887654321ull;
    if (g->s == 0)
        g->s = 1;
}

static inline uint32_t rng_next(rng_t *g)
{
    g->s ^= g->s >> 12;
    g->s ^= g->s << 25;
    g->s ^= g->s >> 27;
    return (uint32_t)((g->s * 0x2545F4914F6CDD1Dull) >> 32);
}

/* 0 <= result < n */
static inline uint32_t rng_below(rng_t *g, uint32_t n)
{
    return (uint32_t)(((uint64_t)rng_next(g) * n) >> 32);
}

static inline int rng_chance(rng_t *g, uint32_t percent)
{
    return rng_below(g, 100) < percent;
}

static inline void rng_fill(rng_t *g, uint8_t *p, uint32_t n)
{
    while (n >= 4)
    {
        uint32_t v = rng_next(g);
        p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
        p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
        p += 4; n -= 4;
    }
    while (n--)
        *p++ = (uint8_t)rng_next(g);
}

/* ---------------- CRC-32 ---------------- */

static inline uint32_t crc32_update(uint32_t crc, const uint8_t *p, uint32_t n)
{
    static uint32_t table[256];
    uint32_t i;

    if (table[1] == 0)
    {
        for (i = 0; i < 256; i++)
        {
            uint32_t c = i;
            int k;
            for (k = 0; k < 8; k++)
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
            table[i] = c;
        }
    }
    crc = ~crc;
    while (n--)
        crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

/* ---------------- scenario generator ---------------- */

#define SC_RAM_SIZE     0x20000u    /* buffers are 128 KiB; a scenario uses
                                       32, 64 or 128 KiB (sc->ram_size)      */
#define SC_ROM_MAX      0x200000u   /* 2 MiB                                 */
#define SC_ROM_PAD      0x8000u     /* readable area in front of the ROM     */

/*
 * Kind A, "wild": the ROM is one 32 KiB block of weighted random code
 *   repeated everywhere, so execution may jump to any address of any bank.
 * Kind B, "banked": every ROM byte is different and the program is a
 *   straight line of instructions that never writes R14/R15 freely, so
 *   that the bank registers (ROMB, RAMB, ROM buffer) are really exercised.
 * Kind C, "stress": like "wild", but nothing is kept within sensible
 *   limits: any screen base, any bank register, small RAM. The legacy
 *   module cannot follow there (it reads and writes outside its buffers),
 *   so this kind is never used by the differential test. It shows that
 *   the new core stays inside its memory whatever a program does.
 */
enum { SC_WILD = 0, SC_BANKED = 1, SC_STRESS = 2 };

typedef struct scenario
{
    int       kind;
    uint32_t  rom_size;
    uint32_t  ram_size;     /* 0x10000 or 0x20000 */
    uint8_t  *rom_alloc;    /* SC_ROM_PAD + SC_ROM_MAX bytes, owned by the caller */
    uint8_t  *rom;          /* rom_alloc + SC_ROM_PAD */
    rng_t     rng;          /* drives the "SNES side" between time slices */
} scenario;

/* One random opcode byte, with the interesting ones made more frequent. */
static inline uint8_t sc_opcode(rng_t *g)
{
    static const uint8_t favourites[] = {
        0x4C, 0x4C, 0x4C, 0x4C,     /* PLOT / RPIX   */
        0x4E, 0x4E, 0x4E,           /* COLOR / CMODE */
        0xDF, 0xDF,                 /* GETC / RAMB / ROMB */
        0xEF, 0xEF,                 /* GETB...       */
        0x9F, 0x70, 0x90, 0x3C, 0x02, 0x96,
        0xD1, 0xD2, 0xE1, 0xE2      /* INC/DEC R1,R2: moves the plot cursor */
    };
    uint8_t op;

    if (rng_chance(g, 25))
        return favourites[rng_below(g, sizeof(favourites))];
    op = (uint8_t)rng_next(g);
    /* STOP ends the session: keep it, but ten times rarer than chance. */
    if (op == 0x00 && !rng_chance(g, 10))
        op = 0x01;
    return op;
}

static inline uint8_t sc_prefix(rng_t *g)
{
    switch (rng_below(g, 6))
    {
    case 0:  return 0x3D;                                   /* ALT1 */
    case 1:  return 0x3E;                                   /* ALT2 */
    case 2:  return 0x3F;                                   /* ALT3 */
    case 3:  return (uint8_t)(0x10 + rng_below(g, 16));     /* TO   */
    case 4:  return (uint8_t)(0x20 + rng_below(g, 16));     /* WITH */
    default: return (uint8_t)(0xB0 + rng_below(g, 16));     /* FROM */
    }
}

/* Opcodes a "banked" program must not contain (they write R14 or R15). */
static inline int sc_banked_forbidden(uint8_t op)
{
    if (op == 0x00) return 1;                       /* STOP: only at the end */
    if (op >= 0x05 && op <= 0x0F) return 1;         /* branches, emitted apart */
    if (op == 0x1E || op == 0x1F) return 1;         /* TO R14/R15   */
    if (op == 0x2E || op == 0x2F) return 1;         /* WITH R14/R15 */
    if (op == 0x3C) return 1;                       /* LOOP */
    if (op >= 0x98 && op <= 0x9D) return 1;         /* JMP / LJMP */
    if (op == 0xAE || op == 0xAF) return 1;         /* IBT/LMS R14/R15 */
    if (op == 0xFE || op == 0xFF) return 1;         /* IWT/LM R14/R15 */
    if (op == 0xDE || op == 0xEE) return 1;         /* INC/DEC R14 */
    return 0;
}

static inline void sc_build_rom(scenario *sc, rng_t *g)
{
    uint32_t i;

    if (sc->kind != SC_BANKED)
    {
        uint8_t *blk = sc->rom;

        sc->rom_size = 0x8000u << (1 + rng_below(g, 2));    /* 64 or 128 KiB */
        i = 0;
        while (i < 0x8000)
        {
            if (rng_chance(g, 30))
                blk[i++] = sc_prefix(g);
            else if (rng_chance(g, 85))
                blk[i++] = sc_opcode(g);
            else
                blk[i++] = (uint8_t)rng_next(g);            /* plain data */
        }
        for (i = 0x8000; i < sc->rom_size; i += 0x8000)
            memcpy(sc->rom + i, blk, 0x8000);
        memcpy(sc->rom_alloc, blk, SC_ROM_PAD);
    }
    else
    {
        static const uint32_t sizes[] = { 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x200000 };
        uint8_t *p, *end;

        sc->rom_size = sizes[rng_below(g, 6)];
        rng_fill(g, sc->rom_alloc, SC_ROM_PAD + sc->rom_size);

        /* straight-line program at $00:8000 */
        p = sc->rom;
        end = p + 600 + rng_below(g, 3000);
        while (p < end)
        {
            uint32_t pick = rng_below(g, 100);
            uint8_t op;

            if (pick < 28)
            {
                *p++ = sc_prefix(g);
                if (p[-1] == 0x1E || p[-1] == 0x1F || p[-1] == 0x2E || p[-1] == 0x2F)
                    p[-1] -= 2;                              /* R12/R13 instead */
                continue;
            }
            if (pick < 32)
            {
                /* IWT R14,#xx with an address in the upper half
                   (the NOP drops any pending ALT prefix) */
                *p++ = 0x01;
                *p++ = 0xFE;
                *p++ = (uint8_t)rng_next(g);
                *p++ = (uint8_t)(0x80 | rng_next(g));
                continue;
            }
            if (pick < 36)
            {
                /* short forward branch, followed by its delay slot (a NOP) */
                *p++ = (uint8_t)(0x05 + rng_below(g, 11));
                *p++ = (uint8_t)(1 + rng_below(g, 4));
                *p++ = 0x01;
                *p++ = 0x01; *p++ = 0x01; *p++ = 0x01; *p++ = 0x01;
                continue;
            }
            do op = sc_opcode(g); while (sc_banked_forbidden(op));
            *p++ = op;
            if ((op & 0xF0) == 0xA0)
                *p++ = (uint8_t)rng_next(g);
            if ((op & 0xF0) == 0xF0)
            {
                *p++ = (uint8_t)rng_next(g);
                *p++ = (uint8_t)rng_next(g);
            }
        }
        /* a prefix may be pending: flush it, then stop */
        *p++ = 0x01; *p++ = 0x01; *p++ = 0x01;
        *p++ = 0x00;
        *p++ = 0x01; *p++ = 0x01;
    }
}

/*
 * Exclusive upper bound for SCBR: the largest frame buffer (64 KiB) has to
 * fit in the RAM, because the two engines disagree, by design, on what an
 * out-of-range screen does (the new core wraps, the legacy one moved the
 * screen or wrote outside its RAM).
 */
static inline uint32_t sc_scbr_limit(const scenario *sc)
{
    if (sc->kind == SC_STRESS)
        return 0x100;
    return ((sc->ram_size - 0x10000u) >> 10) + 1;
}

/* Writes the registers a game would set up before starting the GSU. */
static inline void sc_initial_registers(scenario *sc, rng_t *g, uint8_t *io)
{
    static const uint8_t banks[] = { 0x00, 0x01, 0x02, 0x03, 0x1F, 0x3F, 0x40, 0x41, 0x5F,
                                     0x60, 0x6F, 0x70, 0x71, 0x72, 0x73, 0x74, 0x7F };
    uint32_t i, sfr;

    for (i = 0; i < 0x20; i++)
        io[i] = (uint8_t)rng_next(g);
    sfr = (rng_next(g) & (GSU_SFR_Z | GSU_SFR_CY | GSU_SFR_S | GSU_SFR_OV)) | GSU_SFR_G;
    io[GSU_IO_SFR] = (uint8_t)sfr;
    io[GSU_IO_SFR + 1] = (uint8_t)(sfr >> 8);
    io[GSU_IO_CFGR] = (uint8_t)(rng_next(g) & (GSU_CFGR_IRQ | GSU_CFGR_MS0));
    io[GSU_IO_CLSR] = (uint8_t)(rng_next(g) & 1);
    io[GSU_IO_SCBR] = (uint8_t)rng_below(g, sc_scbr_limit(sc));
    io[GSU_IO_SCMR] = (uint8_t)((rng_next(g) & 0x27) | GSU_SCMR_RON | GSU_SCMR_RAN);
    io[GSU_IO_RAMBR] = (uint8_t)rng_next(g);
    io[GSU_IO_ROMBR] = banks[rng_below(g, sizeof(banks))];
    io[GSU_IO_CBR] = (uint8_t)(rng_next(g) & 0xF0);
    io[GSU_IO_CBR + 1] = (uint8_t)rng_next(g);

    if (sc->kind == SC_STRESS)
    {
        io[GSU_IO_PBR] = (uint8_t)rng_next(g);
        io[GSU_IO_ROMBR] = (uint8_t)rng_next(g);
        io[GSU_IO_SCMR] = (uint8_t)(rng_next(g) | (rng_chance(g, 90) ? 0x18 : 0));
    }
    else if (sc->kind == SC_WILD)
    {
        io[GSU_IO_PBR] = rng_chance(g, 50) ? 0x00 : banks[rng_below(g, sizeof(banks))];
        if (io[GSU_IO_PBR] < 0x40)
            io[GSU_IO_R(15) + 1] |= 0x80;
    }
    else
    {
        io[GSU_IO_PBR] = 0x00;
        io[GSU_IO_R(15)] = 0x00;
        io[GSU_IO_R(15) + 1] = 0x80;
        io[GSU_IO_R(14) + 1] |= 0x80;
    }
}

/*
 * What the SNES program might do between two time slices. 'stopped' tells
 * whether the GSU reached a STOP. Returns 0 when the scenario is over.
 * 'flush' is set when the cache-flush entry point has to be called.
 */
static inline int sc_between_slices(scenario *sc, uint8_t *io, int *flush)
{
    rng_t *g = &sc->rng;
    int stopped = !(io[GSU_IO_SFR] & GSU_SFR_G);

    *flush = 0;

    if (sc->kind == SC_BANKED)
        return !stopped;        /* one session, cut into slices */

    /* the SNES reads SFR high byte: acknowledges the interrupt */
    if (rng_chance(g, 30))
        io[GSU_IO_SFR + 1] &= 0x7F;

    if (rng_chance(g, 8))
        io[rng_below(g, 0x20)] = (uint8_t)rng_next(g);          /* any Rn byte */
    if (rng_chance(g, 5))
        io[GSU_IO_SCBR] = (uint8_t)rng_below(g, sc_scbr_limit(sc));
    if (rng_chance(g, 5))
        io[GSU_IO_SCMR] = (uint8_t)((rng_next(g) & 0x27) | (rng_chance(g, 95) ? 0x18 : (rng_next(g) & 0x18)));
    if (rng_chance(g, 5))
        io[GSU_IO_CFGR] = (uint8_t)(rng_next(g) & (GSU_CFGR_IRQ | GSU_CFGR_MS0));
    if (rng_chance(g, 3))
        io[GSU_IO_RAMBR] = (uint8_t)rng_next(g);
    if (rng_chance(g, 3))
        io[GSU_IO_ROMBR] = (uint8_t)(rng_next(g) & 0x7F);
    if (rng_chance(g, 3))
        io[GSU_IO_SFR] ^= (uint8_t)(rng_next(g) & (GSU_SFR_Z | GSU_SFR_CY | GSU_SFR_S | GSU_SFR_OV));
    if (rng_chance(g, 2))
        io[GSU_IO_SFR + 1] ^= (uint8_t)(rng_next(g) & 0x13);     /* ALT1, ALT2, B */
    if (rng_chance(g, 2))
    {
        io[GSU_IO_SFR] &= (uint8_t)~GSU_SFR_G;                   /* SNES halts the GSU */
        *flush = 1;
        stopped = 1;
    }

    if (stopped)
    {
        if (rng_chance(g, 12))
            return 0;
        if (rng_chance(g, 15))
            io[GSU_IO_PBR] = (uint8_t)(rng_next(g) & (sc->kind == SC_STRESS ? 0xFF : 0x7F));
        if (rng_chance(g, 70))
        {
            io[GSU_IO_R(15)] = (uint8_t)rng_next(g);
            io[GSU_IO_R(15) + 1] = (uint8_t)rng_next(g);
            if (io[GSU_IO_PBR] < 0x40 && rng_chance(g, 90))
                io[GSU_IO_R(15) + 1] |= 0x80;
        }
        io[GSU_IO_SFR] |= GSU_SFR_G;
    }
    return 1;
}

/* Length of the next time slice, in steps. */
static inline uint32_t sc_slice_length(scenario *sc)
{
    rng_t *g = &sc->rng;
    uint32_t pick = rng_below(g, 100);

    if (pick < 10) return 1 + rng_below(g, 8);
    if (pick < 90) return 1 + rng_below(g, 1330);
    return 1 + rng_below(g, 6000);
}

#define SC_MAX_SLICES 40

/*
 * Builds everything a scenario starts from: the ROM (inside 'sc'), the
 * initial RAM contents and the register image as the SNES program leaves
 * it right before the first time slice. The caller resets its engine(s),
 * copies the two images into them, then alternates sc_slice_length() /
 * run / sc_between_slices().
 */
static inline void sc_prepare(scenario *sc, uint64_t seed, int kind,
                              uint8_t *ram_image, uint8_t *io_image)
{
    rng_seed(&sc->rng, seed);
    sc->kind = kind;
    sc->rom = sc->rom_alloc + SC_ROM_PAD;
    sc->ram_size = rng_chance(&sc->rng, 25) ? 0x10000u : 0x20000u;
    if (kind == SC_STRESS)
        sc->ram_size = 0x8000u << rng_below(&sc->rng, 3);
    sc_build_rom(sc, &sc->rng);
    rng_fill(&sc->rng, ram_image, SC_RAM_SIZE);
    memset(io_image, 0, GSU_IO_SIZE);
    sc_initial_registers(sc, &sc->rng, io_image);
}

#endif /* GSU_TESTLIB_H_ */
