/*
 * Differential test: plays random scenarios on the new core and on the
 * reference engine side by side, and reports the first instruction after
 * which their visible state differs.
 *
 *   test_diff [-n scenarios] [-s first_seed] [-k wild|banked|both]
 *             [-f max_failures] [--no-scbr-fix]
 *
 * Exit status: 0 when every scenario matched.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "testlib.h"
#include "oracle.h"

typedef struct side
{
    uint8_t   io[GSU_IO_SIZE];
    uint8_t  *ram;
    gsu_debug dbg;
} side;

static side mine, ref;
static scenario sc;
static uint8_t *ram_image;
static uint8_t io_image[GSU_IO_SIZE];
static uint64_t total_steps;

enum { SAME = 0, DIFF_IO, DIFF_STATE, DIFF_RAM };
static const char *const diff_name[] = { "none", "registers", "internal state", "RAM" };

typedef struct outcome
{
    int      what;          /* SAME or DIFF_xxx */
    int      slice;         /* slice after which the difference was seen */
    uint32_t slice_len;     /* number of steps asked for in that slice */
} outcome;

static void fetch_debug(void)
{
    oracle_debug od;

    gsu_get_debug(&mine.dbg);
    oracle_get_debug(&od);
    ref.dbg.pipe = od.pipe;
    ref.dbg.sreg = od.sreg;
    ref.dbg.dreg = od.dreg;
    ref.dbg.colr = od.colr;
    ref.dbg.por = od.por;
    ref.dbg.rom_buffer = od.rom_buffer;
    ref.dbg.cache_on = od.cache_on;
    ref.dbg.last_ram_addr = od.last_ram_addr;
    /* only the low five bits of the plot options mean something */
    mine.dbg.por &= 0x1F;
    ref.dbg.por &= 0x1F;
}

static int compare(int with_ram)
{
    if (memcmp(mine.io, ref.io, GSU_IO_SIZE) != 0)
        return DIFF_IO;
    if (mine.dbg.pipe != ref.dbg.pipe || mine.dbg.sreg != ref.dbg.sreg
        || mine.dbg.dreg != ref.dbg.dreg || mine.dbg.colr != ref.dbg.colr
        || mine.dbg.por != ref.dbg.por || mine.dbg.rom_buffer != ref.dbg.rom_buffer
        || mine.dbg.cache_on != ref.dbg.cache_on
        || mine.dbg.last_ram_addr != ref.dbg.last_ram_addr)
        return DIFF_STATE;
    if (with_ram && memcmp(mine.ram, ref.ram, SC_RAM_SIZE) != 0)
        return DIFF_RAM;
    return SAME;
}

/*
 * Plays scenario (seed, kind). When limit_slice >= 0 the scenario ends
 * with that slice, shortened to limit_steps. 'thorough' compares the RAM
 * after every slice instead of only at the end.
 */
static void play(uint64_t seed, int kind, int limit_slice, uint32_t limit_steps,
                 int thorough, outcome *out)
{
    int slice;

    out->what = SAME;
    out->slice = -1;
    out->slice_len = 0;

    sc_prepare(&sc, seed, kind, ram_image, io_image);

    {
        gsu_config c;
        c.io = mine.io;
        c.rom = sc.rom;
        c.rom_size = sc.rom_size;
        c.ram = mine.ram;
        c.ram_size = sc.ram_size;
        if (gsu_reset(&c) != 0)
        {
            fprintf(stderr, "gsu_reset failed\n");
            exit(2);
        }
    }
    oracle_reset(ref.io, sc.rom, sc.rom_size, ref.ram, sc.ram_size >> 16);

    /* both resets must leave the same register image */
    if (memcmp(mine.io, ref.io, GSU_IO_SIZE) != 0)
    {
        out->what = DIFF_IO;
        return;
    }

    memcpy(mine.ram, ram_image, SC_RAM_SIZE);
    memcpy(ref.ram, ram_image, SC_RAM_SIZE);
    memcpy(mine.io, io_image, GSU_IO_SIZE);
    memcpy(ref.io, io_image, GSU_IO_SIZE);

    for (slice = 0; slice < SC_MAX_SLICES; slice++)
    {
        uint32_t len = sc_slice_length(&sc);
        int last = 0, flush;

        if (slice == limit_slice)
        {
            if (limit_steps < len)
                len = limit_steps;
            last = 1;
        }

        total_steps += gsu_run(len);
        oracle_run(len);
        fetch_debug();

        out->slice = slice;
        out->slice_len = len;
        out->what = compare(thorough || last);
        if (out->what != SAME || last)
            return;

        last = !sc_between_slices(&sc, mine.io, &flush);
        memcpy(ref.io, mine.io, GSU_IO_SIZE);
        if (last)
            break;
        if (flush)
        {
            gsu_cache_flush();
            oracle_flush();
        }
    }
    fetch_debug();
    out->what = compare(1);
}

/* ---------------- reporting ---------------- */

static const char *mnemonic(uint32_t op, uint32_t alt)
{
    static const char *const branch[] = { "BRA", "BGE", "BLT", "BNE", "BEQ", "BPL",
                                          "BMI", "BCC", "BCS", "BVC", "BVS" };

    switch (op >> 4)
    {
    case 0x0:
        if (op >= 5) return branch[op - 5];
        return op == 0 ? "STOP" : op == 1 ? "NOP" : op == 2 ? "CACHE" : op == 3 ? "LSR" : "ROL";
    case 0x1: return "TO / MOVE";
    case 0x2: return "WITH";
    case 0x3:
        if (op == 0x3C) return "LOOP";
        if (op == 0x3D) return "ALT1";
        if (op == 0x3E) return "ALT2";
        if (op == 0x3F) return "ALT3";
        return (alt & 1) ? "STB (Rn)" : "STW (Rn)";
    case 0x4:
        if (op == 0x4C) return (alt & 1) ? "RPIX" : "PLOT";
        if (op == 0x4D) return "SWAP";
        if (op == 0x4E) return (alt & 1) ? "CMODE" : "COLOR";
        if (op == 0x4F) return "NOT";
        return (alt & 1) ? "LDB (Rn)" : "LDW (Rn)";
    case 0x5: return alt == 0 ? "ADD Rn" : alt == 1 ? "ADC Rn" : alt == 2 ? "ADD #n" : "ADC #n";
    case 0x6: return alt == 0 ? "SUB Rn" : alt == 1 ? "SBC Rn" : alt == 2 ? "SUB #n" : "CMP Rn";
    case 0x7:
        if (op == 0x70) return "MERGE";
        return alt == 0 ? "AND Rn" : alt == 1 ? "BIC Rn" : alt == 2 ? "AND #n" : "BIC #n";
    case 0x8: return alt == 0 ? "MULT Rn" : alt == 1 ? "UMULT Rn" : alt == 2 ? "MULT #n" : "UMULT #n";
    case 0x9:
        if (op == 0x90) return "SBK";
        if (op <= 0x94) return "LINK";
        if (op == 0x95) return "SEX";
        if (op == 0x96) return (alt & 1) ? "DIV2" : "ASR";
        if (op == 0x97) return "ROR";
        if (op <= 0x9D) return (alt & 1) ? "LJMP" : "JMP";
        if (op == 0x9E) return "LOB";
        return (alt & 1) ? "LMULT" : "FMULT";
    case 0xA: return (alt & 1) ? "LMS Rn,(yy)" : alt == 2 ? "SMS (yy),Rn" : "IBT Rn,#pp";
    case 0xB: return "FROM / MOVES";
    case 0xC:
        if (op == 0xC0) return "HIB";
        return alt == 0 ? "OR Rn" : alt == 1 ? "XOR Rn" : alt == 2 ? "OR #n" : "XOR #n";
    case 0xD:
        if (op == 0xDF) return alt == 2 ? "RAMB" : alt == 3 ? "ROMB" : "GETC";
        return "INC Rn";
    case 0xE:
        if (op == 0xEF) return alt == 0 ? "GETB" : alt == 1 ? "GETBH" : alt == 2 ? "GETBL" : "GETBS";
        return "DEC Rn";
    default: return (alt & 1) ? "LM Rn,(xx)" : alt == 2 ? "SM (xx),Rn" : "IWT Rn,#xx";
    }
}

static uint32_t io16(const uint8_t *io, int off)
{
    return (uint32_t)io[off] | ((uint32_t)io[off + 1] << 8);
}

static void dump(const char *label, const side *s)
{
    int i;

    printf("  %-7s", label);
    for (i = 0; i < 16; i++)
        printf(" %04X", io16(s->io, GSU_IO_R(i)));
    printf("\n          SFR=%04X PBR=%02X ROMBR=%02X RAMBR=%02X CBR=%04X SCBR=%02X SCMR=%02X CFGR=%02X"
           " | pipe=%02X sreg=%d dreg=%d colr=%02X por=%02X rombuf=%02X cache=%d last=%04X\n",
           io16(s->io, GSU_IO_SFR), s->io[GSU_IO_PBR], s->io[GSU_IO_ROMBR], s->io[GSU_IO_RAMBR],
           io16(s->io, GSU_IO_CBR), s->io[GSU_IO_SCBR], s->io[GSU_IO_SCMR], s->io[GSU_IO_CFGR],
           s->dbg.pipe, s->dbg.sreg, s->dbg.dreg, s->dbg.colr, s->dbg.por, s->dbg.rom_buffer,
           s->dbg.cache_on, s->dbg.last_ram_addr);
}

static void report(uint64_t seed, int kind)
{
    static side before;
    static uint8_t *ram_before;
    outcome o;
    uint32_t k, len, shown = 0, a;
    int slice;

    if (ram_before == NULL)
        ram_before = malloc(SC_RAM_SIZE);

    play(seed, kind, -1, 0, 1, &o);
    if (o.what == SAME)
    {
        printf("seed %llu: mismatch not reproduced?!\n", (unsigned long long)seed);
        return;
    }
    slice = o.slice;
    len = o.slice_len;
    if (slice < 0)
    {
        printf("MISMATCH seed=%llu kind=%s right after reset (%s)\n",
               (unsigned long long)seed, kind ? "banked" : "wild", diff_name[o.what]);
        return;
    }

    /* shortest prefix of that slice which shows a difference */
    for (k = 0; k <= len; k++)
    {
        play(seed, kind, slice, k, 1, &o);
        if (o.what != SAME)
            break;
    }

    /* state one step earlier, for the report */
    if (k > 0)
    {
        outcome p;
        play(seed, kind, slice, k - 1, 1, &p);
        before = mine;
        before.ram = NULL;
        memcpy(ram_before, mine.ram, SC_RAM_SIZE);
        play(seed, kind, slice, k, 1, &o);
    }

    printf("MISMATCH seed=%llu kind=%s slice=%d step=%u of %u: %s differ\n",
           (unsigned long long)seed, kind ? "banked" : "wild", slice, k, len, diff_name[o.what]);
    if (k > 0)
    {
        uint32_t alt = (before.io[GSU_IO_SFR + 1]) & 3;
        printf("  executing opcode %02X (%s), ALT%u, B=%d\n", before.dbg.pipe,
               mnemonic(before.dbg.pipe, alt), alt, (before.io[GSU_IO_SFR + 1] >> 4) & 1);
        dump("before", &before);
    }
    else
    {
        printf("  difference appears on entry of the slice (zero steps)\n");
    }
    dump("new", &mine);
    dump("oracle", &ref);
    for (a = 0; a < SC_RAM_SIZE && shown < 8; a++)
    {
        if (mine.ram[a] != ref.ram[a])
        {
            printf("  RAM[%05X]: before=%02X new=%02X oracle=%02X\n", a,
                   k > 0 ? ram_before[a] : 0, mine.ram[a], ref.ram[a]);
            shown++;
        }
    }
    fflush(stdout);
}

#ifdef GSU_COVERAGE
static void coverage_report(void)
{
    int alt, op, hit = 0, col = 0;

    for (alt = 0; alt < 4; alt++)
        for (op = 0; op < 256; op++)
            if (gsu_coverage[alt][op])
                hit++;
    printf("coverage: %d of 1024 (ALT mode, opcode) pairs executed\n", hit);
    if (hit != 1024)
    {
        printf("never executed:");
        for (alt = 0; alt < 4; alt++)
            for (op = 0; op < 256; op++)
                if (!gsu_coverage[alt][op])
                {
                    printf("%s ALT%d:%02X", (col++ % 12) ? "" : "\n ", alt, op);
                }
        printf("\n");
    }
}
#endif

int main(int argc, char **argv)
{
    uint64_t seed0 = 1, n = 2000, i;
    int kinds = 2, max_fail = 3, failures = 0, a;

    for (a = 1; a < argc; a++)
    {
        if (!strcmp(argv[a], "-n") && a + 1 < argc) n = strtoull(argv[++a], NULL, 0);
        else if (!strcmp(argv[a], "-s") && a + 1 < argc) seed0 = strtoull(argv[++a], NULL, 0);
        else if (!strcmp(argv[a], "-f") && a + 1 < argc) max_fail = atoi(argv[++a]);
        else if (!strcmp(argv[a], "-k") && a + 1 < argc)
        {
            const char *k = argv[++a];
            kinds = !strcmp(k, "wild") ? 0 : !strcmp(k, "banked") ? 1 : 2;
        }
        else if (!strcmp(argv[a], "--no-scbr-fix")) oracle_fix_scbr = 0;
        else
        {
            fprintf(stderr, "usage: %s [-n scenarios] [-s first_seed] [-k wild|banked|both]"
                            " [-f max_failures] [--no-scbr-fix]\n", argv[0]);
            return 2;
        }
    }

    mine.ram = malloc(SC_RAM_SIZE);
    ref.ram = malloc(SC_RAM_SIZE);
    ram_image = malloc(SC_RAM_SIZE);
    sc.rom_alloc = malloc(SC_ROM_PAD + SC_ROM_MAX);
    if (!mine.ram || !ref.ram || !ram_image || !sc.rom_alloc)
        return 2;

    for (i = 0; i < n && failures < max_fail; i++)
    {
        uint64_t seed = seed0 + i;
        int kind = kinds == 2 ? (int)(seed % 4 == 0) : kinds;   /* banked is slower: 1 in 4 */
        outcome o;

        play(seed, kind, -1, 0, 0, &o);
        if (o.what != SAME)
        {
            failures++;
            report(seed, kind);
        }
    }

    printf("%llu scenarios, %llu steps compared, %d mismatch%s\n",
           (unsigned long long)i, (unsigned long long)total_steps, failures,
           failures == 1 ? "" : "es");
#ifdef GSU_COVERAGE
    coverage_report();
#endif
    return failures ? 1 : 0;
}
