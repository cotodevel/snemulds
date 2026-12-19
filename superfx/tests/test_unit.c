/*
 * Directed tests of the GSU core. Every expected value below was worked
 * out by hand from the hardware description (SPEC.md); nothing here needs
 * the legacy module. The few expectations that come from the legacy
 * behaviour, because the documentation is silent, are marked "legacy".
 *
 * Exit status: 0 when every check passed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../gsu.h"
#include "gsu_asm.h"
#include "testlib.h"

#define Z   GSU_SFR_Z
#define CY  GSU_SFR_CY
#define S   GSU_SFR_S
#define OV  GSU_SFR_OV
#define FLAGS (Z | CY | S | OV)

#define ROM_SIZE 0x40000u   /* default: 256 KiB, 8 banks of 32 KiB or 4 of 64 KiB */
#define RAM_SIZE 0x20000u   /* default: 128 KiB */

static uint8_t io[GSU_IO_SIZE];
static uint8_t rom[0x400000];   /* room for the largest configuration tested */
static uint8_t ram[0x40000];

static const char *test_name = "";
static int checks, failures;

/* ---------------- framework ---------------- */

static void expect(const char *what, uint32_t got, uint32_t want, int line)
{
    checks++;
    if (got != want)
    {
        failures++;
        printf("FAIL [%s] line %d: %s = %04X, expected %04X\n", test_name, line, what, got, want);
    }
}
#define EXPECT(what, got, want) expect(what, (uint32_t)(got), (uint32_t)(want), __LINE__)

/* The ROM is filled with this pattern, so that reads can be predicted. */
static uint8_t rom_pattern(uint32_t offset)
{
    return (uint8_t)((offset * 0x9D) ^ (offset >> 8) ^ (offset >> 13)
                     ^ (offset >> 17) ^ (offset >> 21) ^ 0x5A);
}

static uint32_t getr(int n)            { return io[n * 2] | (io[n * 2 + 1] << 8); }
static void setr(int n, uint32_t v)    { io[n * 2] = (uint8_t)v; io[n * 2 + 1] = (uint8_t)(v >> 8); }
static uint32_t sfr(void)              { return io[GSU_IO_SFR] | (io[GSU_IO_SFR + 1] << 8); }
static uint32_t flags(void)            { return sfr() & FLAGS; }
static void set_flags(uint32_t f)      { io[GSU_IO_SFR] = (uint8_t)((io[GSU_IO_SFR] & ~FLAGS) | f); }

/* Cursor at LoROM address bank:addr (addr >= 0x8000). */
static void org(uint32_t bank, uint32_t addr)
{
    asm_at = rom + bank * 0x8000 + (addr & 0x7FFF);
}

static void begin_sized(const char *name, uint32_t rom_size, uint32_t ram_size)
{
    gsu_config c;
    uint32_t i;

    test_name = name;
    for (i = 0; i < (rom_size > ROM_SIZE ? rom_size : ROM_SIZE); i++)
        rom[i] = rom_pattern(i);
    memset(ram, 0, sizeof(ram));
    memset(io, 0xEE, sizeof(io));

    c.io = io;
    c.rom = rom;
    c.rom_size = rom_size;
    c.ram = ram;
    c.ram_size = ram_size;
    if (gsu_reset(&c) != 0)
    {
        printf("FAIL [%s]: gsu_reset refused the configuration\n", name);
        exit(1);
    }
    io[GSU_IO_SCMR] = GSU_SCMR_RON | GSU_SCMR_RAN;
    org(0, 0x8000);
}

static void begin(const char *name)
{
    begin_sized(name, ROM_SIZE, RAM_SIZE);
}

/* Starts the GSU at $00:start and lets it run until it stops. */
static uint32_t run_from(uint32_t start)
{
    uint32_t steps;

    setr(15, start);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    steps = gsu_run(100000);
    checks++;
    if (sfr() & GSU_SFR_G)
    {
        failures++;
        printf("FAIL [%s]: the program did not reach STOP\n", test_name);
    }
    return steps;
}

/* Terminates the program being assembled and runs it from $00:8000. */
static uint32_t run(void)
{
    STOP();
    NOP();
    return run_from(0x8000);
}

/* ---------------- sessions ---------------- */

static void t_session(void)
{
    gsu_debug d;
    uint32_t i, steps, sum = 0;

    begin("reset");
    io[GSU_IO_SCMR] = 0;
    for (i = 0; i < GSU_IO_SIZE; i++)
        sum += io[i];
    EXPECT("register image cleared", sum, 0);
    gsu_get_debug(&d);
    EXPECT("pipe holds a NOP", d.pipe, 0x01);

    begin("idle without GO");
    IBT(1, 5); STOP(); NOP();
    setr(15, 0x8000);
    steps = gsu_run(100);
    EXPECT("steps", steps, 0);
    EXPECT("R1", getr(1), 0);
    EXPECT("R15", getr(15), 0x8000);

    begin("simple program");
    IBT(1, 5);
    steps = run();
    EXPECT("R1", getr(1), 5);
    EXPECT("steps (NOP in the pipe, IBT, STOP)", steps, 3);
    EXPECT("R15 = address of STOP + 2", getr(15), 0x8004);
    EXPECT("GO cleared, IRQ raised", sfr() & (GSU_SFR_G | GSU_SFR_IRQ), GSU_SFR_IRQ);
    gsu_get_debug(&d);
    EXPECT("pipe holds a NOP after STOP", d.pipe, 0x01);

    begin("IRQ masked by CFGR");
    io[GSU_IO_CFGR] = GSU_CFGR_IRQ;
    io[GSU_IO_SFR + 1] = 0x80;          /* stale IRQ flag: cleared on entry */
    IBT(1, 5);
    run();
    EXPECT("IRQ", sfr() & GSU_SFR_IRQ, 0);

    begin("step budget");
    IBT(1, 1); IBT(2, 2); IBT(3, 3); STOP(); NOP();
    setr(15, 0x8000);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    steps = gsu_run(3);                 /* NOP, IBT R1, IBT R2 */
    EXPECT("steps", steps, 3);
    EXPECT("R2 done", getr(2), 2);
    EXPECT("R3 not yet", getr(3), 0);
    EXPECT("still running", sfr() & GSU_SFR_G, GSU_SFR_G);
    steps = gsu_run(100);
    EXPECT("remaining steps (IBT R3, STOP)", steps, 2);
    EXPECT("R3 done", getr(3), 3);
}

static void t_start_address(void)
{
    static const struct { uint8_t pbr; uint16_t pc; uint8_t scmr; uint8_t runs; } c[] = {
        { 0x00, 0x8000, 0x18, 1 },
        { 0x3F, 0xFFF0, 0x18, 1 },
        { 0x00, 0x7FFF, 0x18, 0 },      /* lower half of a LoROM bank */
        { 0x00, 0x8000, 0x08, 0 },      /* the SNES owns the ROM */
        { 0x40, 0x0000, 0x10, 1 },
        { 0x5F, 0x1234, 0x10, 1 },
        { 0x60, 0x8000, 0x18, 0 },
        { 0x6F, 0x8000, 0x18, 0 },
        { 0x70, 0x0000, 0x18, 1 },      /* RAM */
        { 0x73, 0x4000, 0x18, 1 },
        { 0x70, 0x0000, 0x10, 0 },      /* the SNES owns the RAM */
        { 0x74, 0x8000, 0x18, 0 },
        { 0x7F, 0x8000, 0x18, 0 },
        { 0xC0, 0x8000, 0x18, 0 },
    };
    uint32_t i;

    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        begin("start address");
        memset(rom, 0x00, ROM_SIZE);    /* STOP everywhere */
        memset(rom + ROM_SIZE, 0x00, 0x10000);
        io[GSU_IO_PBR] = c[i].pbr;
        io[GSU_IO_SCMR] = c[i].scmr;
        setr(15, c[i].pc);
        io[GSU_IO_SFR] |= GSU_SFR_G;
        gsu_run(100);
        EXPECT("GO cleared", sfr() & GSU_SFR_G, 0);
        /* when it ran: NOP from the pipe, then the STOP found at pc */
        EXPECT("ran (IRQ raised)", (sfr() & GSU_SFR_IRQ) != 0, c[i].runs);
        EXPECT("R15", getr(15), c[i].runs ? (uint16_t)(c[i].pc + 2) : c[i].pc);
    }
}

/* The same program gives the same result whatever the size of the slices. */
/* ROMB after a write to R14: the buffer keeps the byte of the old bank, and
   a slice boundary between ROMB and GETB must not read it again. */
static void t_slices_rom_buffer(void)
{
    uint32_t len, guard;

    for (len = 1; len <= 8; len++)
    {
        begin("ROM buffer kept between slices");
        IBT(0, 1); ROMB();
        IWT(14, 0x9234);
        IBT(0, 2); ROMB();
        NOP(); NOP();
        TO(5); GETB();
        STOP(); NOP();
        setr(15, 0x8000);
        io[GSU_IO_SFR] |= GSU_SFR_G;
        for (guard = 0; guard < 1000 && (sfr() & GSU_SFR_G); guard++)
            gsu_run(len);
        EXPECT("byte of the bank selected when R14 was written", getr(5), rom_pattern(0x8000 + 0x1234));
    }

    for (len = 1; len <= 4; len++)
    {
        begin("slice ending in the mirror of the lower half");
        IWT(8, 0x0200); JMP(8); NOP();
        org(0, 0x8200);                 /* runs at $00:0200 */
        IBT(5, 0x11); NOP(); NOP(); INC(5);
        STOP(); NOP();
        setr(15, 0x8000);
        io[GSU_IO_SFR] |= GSU_SFR_G;
        for (guard = 0; guard < 1000 && (sfr() & GSU_SFR_G); guard++)
            gsu_run(len);
        EXPECT("program completed", getr(5), 0x12);
    }

    begin("R14 written by the SNES between two slices");
    NOP(); NOP(); NOP(); NOP();
    TO(5); GETB();
    STOP(); NOP();
    setr(15, 0x8000);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    gsu_run(2);
    setr(14, 0x8456);
    gsu_run(100);
    EXPECT("new address used", getr(5), rom_pattern(0x0456));
}

/*
 * The loops that the core runs as a block (LOOP/PLOT, word fill) against the
 * same program cut in slices of one step, where each instruction runs alone.
 */
static void t_block_loops(void)
{
    static uint8_t io_ref[GSU_IO_SIZE], ram_ref[sizeof(ram)], fill[sizeof(ram)];
    static const uint32_t slice[] = { 1, 100000, 665, 37, 2 };
    rng_t g;
    uint32_t n, pass, steps, steps_ref = 0;

    rng_seed(&g, 77);
    rng_fill(&g, fill, sizeof(fill));
    for (n = 0; n < 1500; n++)
    {
        const int plot = n & 1;
        const uint32_t scmr = rng_next(&g) & 0x27, scbr = rng_next(&g) & 0xFF;
        const uint32_t por = rng_next(&g) & 0x1F, colour = rng_next(&g) & (rng_chance(&g, 30) ? 0xF0 : 0xFF);
        const uint32_t x = rng_next(&g) & 0xFFFF, y = rng_next(&g) & 0xFF;
        const uint32_t count = rng_chance(&g, 97) ? 1 + rng_below(&g, plot ? 300 : 1200) : rng_below(&g, 40000);
        const uint32_t value = rng_chance(&g, 50) ? rng_below(&g, 256) * 0x101 : rng_next(&g) & 0xFFFF;
        const uint32_t bank = rng_next(&g) & 1, at = 0x9000 + rng_below(&g, 64);
        const uint32_t ram_size = rng_chance(&g, 80) ? 0x20000 : 0x8000;

        for (pass = 0; pass < sizeof(slice) / sizeof(slice[0]); pass++)
        {
            gsu_debug d;
            uint32_t guard = 600000;

            if (count > 2000 && slice[pass] < 37 && pass)
                continue;
            begin_sized(plot ? "line of pixels" : "word fill", ROM_SIZE, ram_size);
            memcpy(ram, fill, sizeof(ram));
            io[GSU_IO_SCMR] = (uint8_t)(GSU_SCMR_RON | GSU_SCMR_RAN | scmr);
            io[GSU_IO_SCBR] = (uint8_t)scbr;
            IBT(0, (int)bank); RAMB();
            IBT(0, (int)por); CMODE();
            IWT(0, colour); COLOR();
            IWT(0, value); IWT(1, x); IWT(2, y); IWT(12, count); IWT(13, at);
            JMP(13); NOP();
            org(0, at);
            if (!plot) { STW(1); INC(1); }
            LOOP();
            if (plot) PLOT(); else INC(1);
            SBK(); TO(3); FROM(1); ADDI(1);
            STOP(); NOP();
            setr(15, 0x8000);
            io[GSU_IO_SFR] |= GSU_SFR_G;
            for (steps = 0; guard && (sfr() & GSU_SFR_G); guard--)
                steps += gsu_run(slice[pass]);
            gsu_get_debug(&d);
            if (pass == 0)
            {
                memcpy(io_ref, io, sizeof(io));
                memcpy(ram_ref, ram, sizeof(ram));
                steps_ref = steps;
                continue;
            }
            checks += 3;
            if (memcmp(io, io_ref, sizeof(io)) || memcmp(ram, ram_ref, sizeof(ram)) || steps != steps_ref)
            {
                failures++;
                printf("FAIL [%s] case %u, slices of %u: registers %s, RAM %s, %u steps for %u\n", test_name, n,
                       slice[pass], memcmp(io, io_ref, sizeof(io)) ? "differ" : "ok",
                       memcmp(ram, ram_ref, sizeof(ram)) ? "differs" : "ok", steps, steps_ref);
                if (failures > 20)
                    return;
            }
        }
    }
}

static void t_slices(void)
{
    static uint8_t io_ref[GSU_IO_SIZE], ram_ref[sizeof(ram)];
    int pass, guard;

    for (pass = 0; pass < 2; pass++)
    {
        begin(pass ? "slices of one step" : "single slice");
        io[GSU_IO_SCMR] |= 1;                       /* 16 colours */
        IWT(1, 0x1234); IWT(2, 0x0101);
        FROM(1); TO(3); ADD(2);                     /* R3 = 1335 */
        SM(0x0100, 3); LM(4, 0x0100);               /* R4 = 1335 */
        MOVES(5, 4);
        BRANCH(OP_BNE, 2); INC(6); INC(7); INC(8);  /* skips INC R7 */
        IBT(0, 0x4B); COLOR();
        IBT(1, 20); IBT(2, 30); PLOT(); PLOT();
        WITH(9); ADDI(7);                           /* R9 = 7 */
        IWT(14, 0x8123); TO(10); GETB();
        STOP(); NOP();
        setr(15, 0x8000);
        io[GSU_IO_SFR] |= GSU_SFR_G;
        if (pass == 0)
        {
            gsu_run(100000);
            memcpy(io_ref, io, sizeof(io));
            memcpy(ram_ref, ram, sizeof(ram));
            EXPECT("R3", getr(3), 0x1335);
            EXPECT("R4", getr(4), 0x1335);
            EXPECT("R6", getr(6), 1);
            EXPECT("R7", getr(7), 0);
            EXPECT("R8", getr(8), 1);
            EXPECT("R9", getr(9), 7);
            EXPECT("R10", getr(10), rom_pattern(0x123));
            EXPECT("R1 after two plots", getr(1), 22);
        }
        else
        {
            for (guard = 0; guard < 1000 && (sfr() & GSU_SFR_G); guard++)
                gsu_run(1);
            EXPECT("same registers", memcmp(io, io_ref, sizeof(io)), 0);
            EXPECT("same RAM", memcmp(ram, ram_ref, sizeof(ram)), 0);
        }
    }
}

/* ---------------- data movement ---------------- */

static void t_moves(void)
{
    begin("IBT / IWT / MOVE");
    set_flags(Z | CY);
    IBT(3, 0x7F); IBT(4, 0x80); IWT(5, 0xBEEF); MOVE(6, 5);
    run();
    EXPECT("IBT positive", getr(3), 0x007F);
    EXPECT("IBT sign-extends", getr(4), 0xFF80);
    EXPECT("IWT", getr(5), 0xBEEF);
    EXPECT("MOVE", getr(6), 0xBEEF);
    EXPECT("flags untouched", flags(), Z | CY);

    begin("MOVES bit 7 to OV");
    set_flags(CY);
    setr(1, 0x0080);
    MOVES(2, 1);
    run();
    EXPECT("R2", getr(2), 0x0080);
    EXPECT("flags", flags(), OV | CY);

    begin("MOVES negative");
    set_flags(OV);
    setr(1, 0x8000);
    MOVES(2, 1);
    run();
    EXPECT("flags", flags(), S);

    begin("MOVES zero");
    setr(2, 0x1234);
    MOVES(2, 1);
    run();
    EXPECT("R2", getr(2), 0);
    EXPECT("flags", flags(), Z);
}

/* ---------------- arithmetic ---------------- */

enum { K_ADD, K_ADC, K_SUB, K_SBC, K_CMP, K_ADDI, K_ADCI, K_SUBI };

static void t_add_sub(void)
{
    static const struct { uint8_t kind; uint16_t a, b; uint8_t fin; uint16_t r; uint8_t fout; } c[] = {
        { K_ADD,  0x7FFF, 0x0001, 0,  0x8000, S | OV },
        { K_ADD,  0xFFFF, 0x0001, 0,  0x0000, Z | CY },
        { K_ADD,  0x8000, 0x8000, 0,  0x0000, Z | CY | OV },
        { K_ADD,  0x1234, 0x1111, CY, 0x2345, 0 },          /* ADD ignores carry */
        { K_ADC,  0x0001, 0x0001, CY, 0x0003, 0 },
        { K_ADC,  0x0001, 0x0001, 0,  0x0002, 0 },
        { K_ADC,  0xFFFF, 0x0000, CY, 0x0000, Z | CY },
        { K_ADC,  0x7FFF, 0x0000, CY, 0x8000, S | OV },
        { K_SUB,  0x0005, 0x0005, 0,  0x0000, Z | CY },
        { K_SUB,  0x0000, 0x0001, CY, 0xFFFF, S },
        { K_SUB,  0x8000, 0x0001, 0,  0x7FFF, CY | OV },
        { K_SUB,  0x7FFF, 0xFFFF, 0,  0x8000, S | OV },
        { K_SBC,  0x0005, 0x0003, CY, 0x0002, CY },
        { K_SBC,  0x0005, 0x0003, 0,  0x0001, CY },         /* carry clear = borrow */
        { K_SBC,  0x0000, 0x0000, 0,  0xFFFF, S },
        { K_CMP,  0x0005, 0x0005, 0,  0xAAAA, Z | CY },     /* result discarded */
        { K_CMP,  0x0004, 0x0005, CY, 0xAAAA, S },
        { K_ADDI, 0xFFF1, 15,     0,  0x0000, Z | CY },
        { K_ADCI, 0x0001, 1,      CY, 0x0003, 0 },
        { K_SUBI, 0x0000, 1,      CY, 0xFFFF, S },
    };
    static const char *const names[] = { "ADD", "ADC", "SUB", "SBC", "CMP", "ADD #", "ADC #", "SUB #" };
    uint32_t i;

    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        begin(names[c[i].kind]);
        set_flags(c[i].fin);
        setr(1, c[i].a);
        setr(2, c[i].b);
        setr(3, 0xAAAA);
        FROM(1); TO(3);
        switch (c[i].kind)
        {
        case K_ADD:  ADD(2); break;
        case K_ADC:  ADC(2); break;
        case K_SUB:  SUB(2); break;
        case K_SBC:  SBC(2); break;
        case K_CMP:  CMP(2); break;
        case K_ADDI: ADDI(c[i].b); break;
        case K_ADCI: ADCI(c[i].b); break;
        default:     SUBI(c[i].b); break;
        }
        run();
        EXPECT("result", getr(3), c[i].r);
        EXPECT("flags", flags(), c[i].fout);
        EXPECT("source untouched", getr(1), c[i].a);
    }
}

enum { K_AND, K_BIC, K_OR, K_XOR, K_ANDI, K_BICI, K_ORI, K_XORI };

static void t_logic(void)
{
    static const struct { uint8_t kind; uint16_t a, b, r; uint8_t f; } c[] = {
        { K_AND,  0xF0F0, 0x3C3C, 0x3030, 0 },
        { K_AND,  0xF0F0, 0x0F0F, 0x0000, Z },
        { K_BIC,  0xF0F0, 0x3C3C, 0xC0C0, S },
        { K_BIC,  0xFFFF, 0x00F0, 0xFF0F, S },
        { K_OR,   0xF0F0, 0x3C3C, 0xFCFC, S },
        { K_XOR,  0xF0F0, 0x3C3C, 0xCCCC, S },
        { K_XOR,  0x1234, 0x1234, 0x0000, Z },
        { K_ANDI, 0xF0F5, 5,      0x0005, 0 },
        { K_BICI, 0xF0F5, 5,      0xF0F0, S },
        { K_ORI,  0xF0F0, 5,      0xF0F5, S },
        { K_XORI, 0xF0F5, 5,      0xF0F0, S },
    };
    static const char *const names[] = { "AND", "BIC", "OR", "XOR", "AND #", "BIC #", "OR #", "XOR #" };
    uint32_t i;

    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        begin(names[c[i].kind]);
        set_flags(CY | OV);             /* logic leaves CY and OV alone */
        setr(1, c[i].a);
        setr(2, c[i].b);
        FROM(1); TO(3);
        switch (c[i].kind)
        {
        case K_AND:  AND(2); break;
        case K_BIC:  BIC(2); break;
        case K_OR:   OR(2); break;
        case K_XOR:  XOR(2); break;
        case K_ANDI: ANDI(c[i].b); break;
        case K_BICI: BICI(c[i].b); break;
        case K_ORI:  ORI(c[i].b); break;
        default:     XORI(c[i].b); break;
        }
        run();
        EXPECT("result", getr(3), c[i].r);
        EXPECT("flags", flags(), c[i].f | CY | OV);
    }
}

static void t_mult(void)
{
    begin("MULT signed 8x8");
    set_flags(CY | OV);
    setr(1, 0x00FF); setr(2, 0x00FF);
    FROM(1); TO(3); MULT(2);
    run();
    EXPECT("-1 * -1", getr(3), 0x0001);
    EXPECT("flags", flags(), CY | OV);

    begin("MULT uses the low bytes only");
    setr(1, 0x12FE); setr(2, 0x3403);
    FROM(1); TO(3); MULT(2);
    run();
    EXPECT("-2 * 3", getr(3), 0xFFFA);
    EXPECT("flags", flags(), S);

    begin("UMULT");
    setr(1, 0x12FF); setr(2, 0x34FF);
    FROM(1); TO(3); UMULT(2);
    run();
    EXPECT("255 * 255", getr(3), 0xFE01);
    EXPECT("flags", flags(), S);

    begin("MULT #n / UMULT #n");
    setr(1, 0x00FE);
    FROM(1); TO(3); MULTI(3);
    FROM(1); TO(4); UMULTI(15);
    FROM(5); TO(6); MULTI(9);
    run();
    EXPECT("-2 * 3", getr(3), 0xFFFA);
    EXPECT("254 * 15", getr(4), 0x0EE2);
    EXPECT("0 * 9", getr(6), 0);
    EXPECT("flags of the last one", flags(), Z);

    begin("FMULT");
    setr(1, 0x4000); setr(6, 0x4000); setr(4, 0x5555);
    FROM(1); TO(3); FMULT();
    run();
    EXPECT("high word", getr(3), 0x1000);
    EXPECT("R4 untouched", getr(4), 0x5555);
    EXPECT("flags", flags(), 0);

    begin("FMULT carry is bit 15 of the product");
    setr(1, 0x7FFF); setr(6, 0x0002);
    FROM(1); TO(3); FMULT();
    run();
    EXPECT("high word", getr(3), 0x0000);
    EXPECT("flags", flags(), Z | CY);

    begin("FMULT negative");
    setr(1, 0x8000); setr(6, 0x7FFF);       /* -32768 * 32767 = C0008000 */
    FROM(1); TO(3); FMULT();
    run();
    EXPECT("high word", getr(3), 0xC000);
    EXPECT("flags", flags(), S | CY);

    begin("LMULT");
    setr(1, 0x1234); setr(6, 0x5678);       /* = 06260060 */
    FROM(1); TO(3); LMULT();
    run();
    EXPECT("high word", getr(3), 0x0626);
    EXPECT("low word in R4", getr(4), 0x0060);
    EXPECT("flags", flags(), 0);

    begin("LMULT into R4 keeps the high word");
    setr(1, 0x1234); setr(6, 0x5678);
    FROM(1); TO(4); LMULT();
    run();
    EXPECT("R4", getr(4), 0x0626);

    begin("LMULT carry is bit 15 of the low word");
    setr(1, 0x00FF); setr(6, 0x3400);       /* = 0033CC00 */
    FROM(1); TO(3); LMULT();
    run();
    EXPECT("high word", getr(3), 0x0033);
    EXPECT("low word", getr(4), 0xCC00);
    EXPECT("flags", flags(), CY);

    begin("LMULT into R4: the carry follows what R4 ends up holding (legacy)");
    set_flags(CY);
    setr(1, 0x00FF); setr(6, 0x3400);
    FROM(1); TO(4); LMULT();
    run();
    EXPECT("R4", getr(4), 0x0033);
    EXPECT("flags", flags(), 0);

    begin("LMULT into R4, negative product (legacy)");
    setr(1, 0xFFFD); setr(6, 0x4000);       /* -3 * 16384 = FFFF4000 */
    FROM(1); TO(4); LMULT();
    run();
    EXPECT("R4", getr(4), 0xFFFF);
    EXPECT("flags", flags(), S | CY);
}

enum { K_LSR, K_ROL, K_ROR, K_ASR, K_DIV2 };

static void t_shifts(void)
{
    static const struct { uint8_t kind; uint16_t a; uint8_t fin; uint16_t r; uint8_t fout; } c[] = {
        { K_LSR,  0x8001, 0,  0x4000, CY },
        { K_LSR,  0x0001, 0,  0x0000, Z | CY },
        { K_LSR,  0x8000, CY, 0x4000, 0 },
        { K_ROL,  0x8001, 0,  0x0002, CY },
        { K_ROL,  0x8001, CY, 0x0003, CY },
        { K_ROL,  0x4000, 0,  0x8000, S },
        { K_ROR,  0x0001, CY, 0x8000, S | CY },
        { K_ROR,  0x0001, 0,  0x0000, Z | CY },
        { K_ROR,  0x0002, CY, 0x8001, S },
        { K_ASR,  0x8001, 0,  0xC000, S | CY },
        { K_ASR,  0xFFFF, 0,  0xFFFF, S | CY },
        { K_ASR,  0x0004, CY, 0x0002, 0 },
        { K_DIV2, 0xFFFF, 0,  0x0000, Z | CY },     /* -1 / 2 = 0 */
        { K_DIV2, 0xFFFE, 0,  0xFFFF, S },          /* -2 / 2 = -1 */
        { K_DIV2, 0x0007, 0,  0x0003, CY },
    };
    static const char *const names[] = { "LSR", "ROL", "ROR", "ASR", "DIV2" };
    uint32_t i;

    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        begin(names[c[i].kind]);
        set_flags(c[i].fin | OV);       /* shifts leave OV alone */
        setr(1, c[i].a);
        FROM(1); TO(3);
        switch (c[i].kind)
        {
        case K_LSR: LSR(); break;
        case K_ROL: ROL(); break;
        case K_ROR: ROR(); break;
        case K_ASR: ASR(); break;
        default:    DIV2(); break;
        }
        run();
        EXPECT("result", getr(3), c[i].r);
        EXPECT("flags", flags(), c[i].fout | OV);
    }
}

enum { K_SWAP, K_NOT, K_SEX, K_LOB, K_HIB, K_INC, K_DEC };

static void t_unary(void)
{
    static const struct { uint8_t kind; uint16_t a, r; uint8_t f; } c[] = {
        { K_SWAP, 0x1234, 0x3412, 0 },
        { K_SWAP, 0x0080, 0x8000, S },
        { K_SWAP, 0x0000, 0x0000, Z },
        { K_NOT,  0x0000, 0xFFFF, S },
        { K_NOT,  0xFFFF, 0x0000, Z },
        { K_SEX,  0x1280, 0xFF80, S },
        { K_SEX,  0x127F, 0x007F, 0 },
        { K_LOB,  0x1280, 0x0080, S },      /* sign taken from bit 7 */
        { K_LOB,  0x1200, 0x0000, Z },
        { K_LOB,  0x8001, 0x0001, 0 },
        { K_HIB,  0x8012, 0x0080, S },
        { K_HIB,  0x00FF, 0x0000, Z },
        { K_INC,  0xFFFF, 0x0000, Z },
        { K_INC,  0x7FFF, 0x8000, S },
        { K_DEC,  0x0001, 0x0000, Z },
        { K_DEC,  0x0000, 0xFFFF, S },
    };
    static const char *const names[] = { "SWAP", "NOT", "SEX", "LOB", "HIB", "INC", "DEC" };
    uint32_t i;

    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        begin(names[c[i].kind]);
        set_flags(CY | OV);
        setr(1, c[i].a);
        setr(3, c[i].a);
        FROM(1); TO(3);
        switch (c[i].kind)
        {
        case K_SWAP: SWAP(); break;
        case K_NOT:  NOT(); break;
        case K_SEX:  SEX(); break;
        case K_LOB:  LOB(); break;
        case K_HIB:  HIB(); break;
        case K_INC:  NOP(); INC(3); break;      /* INC/DEC name their register */
        default:     NOP(); DEC(3); break;
        }
        run();
        EXPECT("result", getr(3), c[i].r);
        EXPECT("flags", flags(), c[i].f | CY | OV);
    }

    begin("MERGE");
    setr(7, 0x12FF); setr(8, 0x34FF);       /* 1234: only the E0E0 and F0F0 tests hit */
    TO(3); MERGE();
    run();
    EXPECT("result", getr(3), 0x1234);
    EXPECT("flags", flags(), Z | CY);

    begin("MERGE all flags");
    setr(7, 0x8000); setr(8, 0x0000);
    TO(3); MERGE();
    run();
    EXPECT("result", getr(3), 0x8000);
    EXPECT("flags", flags(), Z | CY | S | OV);

    begin("MERGE bit 4 only reaches the Z test");
    setr(7, 0x0000); setr(8, 0x1000);
    TO(3); MERGE();
    run();
    EXPECT("result", getr(3), 0x0010);
    EXPECT("flags", flags(), Z);

    begin("MERGE no flag");
    set_flags(FLAGS);
    setr(7, 0x0100); setr(8, 0x0100);
    TO(3); MERGE();
    run();
    EXPECT("result", getr(3), 0x0101);
    EXPECT("flags", flags(), 0);
}

/* ---------------- RAM ---------------- */

static void t_ram(void)
{
    begin("STW / LDW");
    setr(1, 0x0101); setr(2, 0xBEEF);
    FROM(2); STW(1);
    TO(3); LDW(1);
    run();
    EXPECT("low byte at the address", ram[0x0101], 0xEF);
    EXPECT("high byte at address ^ 1", ram[0x0100], 0xBE);
    EXPECT("LDW", getr(3), 0xBEEF);

    begin("STB / LDB");
    setr(1, 0x0101); setr(2, 0xBEEF);
    FROM(2); STB(1);
    TO(3); LDB(1);
    run();
    EXPECT("byte stored", ram[0x0101], 0xEF);
    EXPECT("neighbour untouched", ram[0x0100], 0x00);
    EXPECT("LDB zero-extends", getr(3), 0x00EF);

    begin("SM / LM");
    setr(2, 0xBEEF);
    SM(0x1235, 2); LM(4, 0x1235);
    run();
    EXPECT("low byte", ram[0x1235], 0xEF);
    EXPECT("high byte", ram[0x1234], 0xBE);
    EXPECT("LM", getr(4), 0xBEEF);

    begin("SMS / LMS");
    setr(2, 0xBEEF);
    SMS(0x0042, 2); LMS(5, 0x0042);
    run();
    EXPECT("low byte", ram[0x0042], 0xEF);
    EXPECT("high byte", ram[0x0043], 0xBE);
    EXPECT("LMS", getr(5), 0xBEEF);

    begin("SBK");
    setr(2, 0xBEEF);
    LM(4, 0x2000); FROM(2); SBK();
    run();
    EXPECT("low byte", ram[0x2000], 0xEF);
    EXPECT("high byte", ram[0x2001], 0xBE);

    begin("RAMB");
    setr(1, 0x0100); setr(2, 0xBEEF);
    IBT(0, 1); RAMB();
    FROM(2); STW(1);
    run();
    EXPECT("bank 0 untouched", ram[0x0100], 0x00);
    EXPECT("bank 1 low", ram[0x10100], 0xEF);
    EXPECT("bank 1 high", ram[0x10101], 0xBE);
    EXPECT("RAMBR", io[GSU_IO_RAMBR], 1);

    begin("RAMBR set by the SNES");
    io[GSU_IO_RAMBR] = 1;
    setr(1, 0x0100); setr(2, 0xBEEF);
    FROM(2); STW(1);
    run();
    EXPECT("bank 1 low", ram[0x10100], 0xEF);

    begin_sized("256 KiB RAM", ROM_SIZE, 0x40000);
    setr(1, 0x0100); setr(2, 0xBEEF);
    IBT(0, 3); RAMB();
    FROM(2); STW(1);
    run();
    EXPECT("bank 3 low", ram[0x30100], 0xEF);
    EXPECT("bank 3 high", ram[0x30101], 0xBE);

    begin("128 KiB RAM: bank 3 mirrors bank 1");
    setr(1, 0x0100); setr(2, 0xBEEF);
    IBT(0, 3); RAMB();
    FROM(2); STW(1);
    run();
    EXPECT("bank 1 low", ram[0x10100], 0xEF);
    EXPECT("nothing in bank 3", ram[0x30100], 0x00);

    begin_sized("32 KiB RAM mirrors", ROM_SIZE, 0x8000);
    setr(1, 0x8004); setr(2, 0xBEEF);
    IBT(0, 1); RAMB();
    FROM(2); STW(1);
    run();
    EXPECT("low byte", ram[0x0004], 0xEF);
    EXPECT("high byte", ram[0x0005], 0xBE);
    EXPECT("nothing above 32 KiB", ram[0x8004] | ram[0x10004] | ram[0x18004], 0);
}

/* ---------------- ROM ---------------- */

static void t_rom(void)
{
    begin("GETB");
    IWT(14, 0x8123); TO(5); GETB();
    run();
    EXPECT("byte", getr(5), rom_pattern(0x0123));

    begin("GETBH / GETBL / GETBS");
    rom[0x0200] = 0x9C;
    setr(1, 0x00AA); setr(2, 0xAA00);
    IWT(14, 0x8200);
    FROM(1); TO(5); GETBH();
    FROM(2); TO(6); GETBL();
    TO(7); GETBS();
    run();
    EXPECT("GETBH", getr(5), 0x9CAA);
    EXPECT("GETBL", getr(6), 0xAA9C);
    EXPECT("GETBS", getr(7), 0xFF9C);

    begin("ROMB, 32 KiB bank");
    IBT(0, 3); ROMB();
    IWT(14, 0x8010); TO(5); GETB();
    run();
    EXPECT("byte", getr(5), rom_pattern(3 * 0x8000 + 0x10));
    EXPECT("ROMBR", io[GSU_IO_ROMBR], 3);

    begin("ROMB, 64 KiB bank");
    IBT(0, 0x41); ROMB();
    IWT(14, 0x0010); TO(5); GETB();
    IWT(14, 0x8010); TO(6); GETB();
    run();
    EXPECT("lower half", getr(5), rom_pattern(0x10000 + 0x0010));
    EXPECT("upper half", getr(6), rom_pattern(0x10000 + 0x8010));

    begin("ROM banks wrap with the ROM size");
    IBT(0, 0x0B); ROMB();                   /* 8 banks: 0B is bank 3 */
    IWT(14, 0x8010); TO(5); GETB();
    IBT(0, 0x45); ROMB();                   /* 4 banks of 64 KiB: 45 is bank 1 */
    IWT(14, 0x0010); TO(6); GETB();
    run();
    EXPECT("32 KiB bank", getr(5), rom_pattern(3 * 0x8000 + 0x10));
    EXPECT("64 KiB bank", getr(6), rom_pattern(0x10000 + 0x10));

    begin("lower half of a 32 KiB bank mirrors the upper half");
    IBT(0, 2); ROMB();
    IWT(14, 0x0123); TO(5); GETB();
    run();
    EXPECT("byte", getr(5), rom_pattern(2 * 0x8000 + 0x123));

    begin("the buffer is filled when R14 is written, not when ROMB changes");
    IWT(14, 0x8110);                        /* bank 0 */
    IBT(0, 1); ROMB();
    TO(5); GETB();
    run();
    EXPECT("byte of the old bank", getr(5), rom_pattern(0x110));

    begin("every write to R14 refills the buffer");
    setr(1, 0x8120);
    IWT(14, 0x8110);
    INC(14); TO(5); GETB();                 /* 8111 */
    MOVE(14, 1); TO(6); GETB();             /* 8120 */
    FROM(14); TO(14); ADDI(2); TO(7); GETB();   /* 8122 */
    run();
    EXPECT("after INC", getr(5), rom_pattern(0x111));
    EXPECT("after MOVE", getr(6), rom_pattern(0x120));
    EXPECT("after ADD", getr(7), rom_pattern(0x122));

    begin("R14 written by the SNES before the start");
    setr(14, 0x8200);
    TO(5); GETB();
    run();
    EXPECT("byte", getr(5), rom_pattern(0x200));

    begin("RAM read through the ROM buffer");
    ram[0x0321] = 0x77;
    IBT(0, 0x70); ROMB();
    IWT(14, 0x0321); TO(5); GETB();
    run();
    EXPECT("byte", getr(5), 0x77);

    begin_sized("only the first 2 MiB of a larger ROM are reachable", 0x400000, RAM_SIZE);
    IBT(0, 0x60); ROMB();                   /* 32 banks of 64 KiB: 60 is bank 0 */
    IWT(14, 0x0110); TO(5); GETB();
    IBT(0, 0x5F); ROMB();                   /* bank 31, the last one */
    IWT(14, 0xFFF0); TO(6); GETB();
    run();
    EXPECT("bank 60", getr(5), rom_pattern(0x000110));
    EXPECT("bank 5F", getr(6), rom_pattern(0x1FFFF0));

    begin_sized("ROM size not a power of two", 0x18000, RAM_SIZE);
    IBT(0, 3); ROMB();                      /* 3 banks: bank 3 is bank 0 */
    IWT(14, 0x8105); TO(5); GETB();
    run();
    EXPECT("byte", getr(5), rom_pattern(0x105));
}

/* ---------------- colour register ---------------- */

static void t_colour(void)
{
    gsu_debug d;

    begin("COLOR");
    IBT(0, 0x35); COLOR();
    run();
    gsu_get_debug(&d);
    EXPECT("colr", d.colr, 0x35);

    begin("CMODE keeps five bits; STOP clears the plot options (legacy)");
    IWT(0, 0xFFFF); CMODE();
    STOP(); NOP();
    setr(15, 0x8000);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    gsu_run(4);                             /* NOP, IWT, ALT1, CMODE */
    gsu_get_debug(&d);
    EXPECT("por", d.por & 0x1F, 0x1F);
    gsu_run(10);
    gsu_get_debug(&d);
    EXPECT("por after STOP", d.por, 0x00);

    begin("high nibble option");
    IBT(0, 0x04); CMODE();
    IBT(0, 0x35); COLOR();
    STOP(); NOP();
    setr(15, 0x8000);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    gsu_run(6);
    gsu_get_debug(&d);
    EXPECT("colr", d.colr, 0x33);

    begin("freeze high option");
    IWT(0, 0x00A5); COLOR();
    IBT(0, 0x08); CMODE();
    IBT(0, 0x3C); COLOR();
    STOP(); NOP();
    setr(15, 0x8000);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    gsu_run(8);
    gsu_get_debug(&d);
    EXPECT("colr", d.colr, 0xAC);

    begin("high nibble + freeze high");
    IWT(0, 0x00A5); COLOR();
    IBT(0, 0x0C); CMODE();
    IBT(0, 0x3C); COLOR();
    STOP(); NOP();
    setr(15, 0x8000);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    gsu_run(8);
    gsu_get_debug(&d);
    EXPECT("colr", d.colr, 0xA3);

    begin("GETC");
    rom[0x0300] = 0x6E;
    IWT(14, 0x8300); GETC();
    run();
    gsu_get_debug(&d);
    EXPECT("colr", d.colr, 0x6E);
}

/* ---------------- control flow ---------------- */

static int branch_taken(unsigned op, uint32_t f)
{
    int z = (f & Z) != 0, c = (f & CY) != 0, s = (f & S) != 0, v = (f & OV) != 0;

    switch (op)
    {
    case OP_BRA: return 1;
    case OP_BGE: return s == v;
    case OP_BLT: return s != v;
    case OP_BNE: return !z;
    case OP_BEQ: return z;
    case OP_BPL: return !s;
    case OP_BMI: return s;
    case OP_BCC: return !c;
    case OP_BCS: return c;
    case OP_BVC: return !v;
    default:     return v;
    }
}

static void t_branches(void)
{
    static const char *const names[] = { "BRA", "BGE", "BLT", "BNE", "BEQ", "BPL",
                                         "BMI", "BCC", "BCS", "BVC", "BVS" };
    unsigned op;
    uint32_t f;

    for (op = OP_BRA; op <= OP_BVS; op++)
    {
        for (f = 0; f < 16; f++)
        {
            uint32_t fl = f << 1;       /* Z CY S OV are bits 1..4 */
            int taken = branch_taken(op, fl);

            begin(names[op - OP_BRA]);
            set_flags(fl);
            /* 8000 */ BRANCH(op, 2);   /* target = 8002 + 2 */
            /* 8002 */ INC(1);          /* delay slot: always executed */
            /* 8003 */ INC(2);          /* skipped when taken */
            /* 8004 */ INC(3);          /* target */
            run();
            EXPECT("delay slot", getr(1), 1);
            EXPECT("fall-through", getr(2), taken ? 0 : 1);
            EXPECT("target", getr(3), 1);

            begin(names[op - OP_BRA]);
            set_flags(fl);
            BRANCH(op, 1); NOP(); NOP();
            run();
            EXPECT("flags untouched", flags(), fl);
        }
    }

    begin("backward branch");
    /* 8000 */ IBT(1, 3);
    /* 8002 */ INC(2);                  /* loop body */
    /* 8003 */ DEC(1);
    /* 8004 */ BRANCH(OP_BNE, -4);      /* target = 8006 - 4 = 8002 */
    /* 8006 */ INC(3);                  /* delay slot, runs on every pass */
    run();
    EXPECT("iterations", getr(2), 3);
    EXPECT("delay slot count", getr(3), 3);
}

static void t_jumps(void)
{
    begin("JMP");
    setr(9, 0x8010);
    JMP(9); INC(1); INC(2);
    org(0, 0x8010); INC(4); STOP(); NOP();
    run_from(0x8000);
    EXPECT("delay slot executed", getr(1), 1);
    EXPECT("skipped", getr(2), 0);
    EXPECT("target", getr(4), 1);

    begin("write to R15");
    IWT(15, 0x8010); INC(1); INC(2);
    org(0, 0x8010); INC(4); STOP(); NOP();
    run_from(0x8000);
    EXPECT("delay slot executed", getr(1), 1);
    EXPECT("skipped", getr(2), 0);
    EXPECT("target", getr(4), 1);

    begin("R15 through the destination register");
    setr(1, 0x8000); setr(2, 0x0010);
    FROM(1); TO(15); ADD(2); INC(3); INC(4);
    org(0, 0x8010); INC(5); STOP(); NOP();
    run_from(0x8000);
    EXPECT("delay slot executed", getr(3), 1);
    EXPECT("skipped", getr(4), 0);
    EXPECT("target", getr(5), 1);

    begin("reading R15");
    /* 8000 */ NOP();
    /* 8001 */ MOVE(5, 15);             /* WITH at 8001, TO at 8002 */
    /* 8003 */ FROM(15); TO(6); ADDI(0);/* FROM 8003, TO 8004, ALT2 8005, ADD 8006 */
    run();
    EXPECT("address of the next opcode", getr(5), 0x8003);
    EXPECT("same through an ALU opcode", getr(6), 0x8007);

    begin("LINK");
    /* 8000 */ NOP();
    /* 8001 */ LINK(4);
    run();
    EXPECT("R11", getr(11), 0x8002 + 4);

    begin("LOOP");
    setr(12, 3); setr(13, 0x8001);
    /* 8000 */ NOP();
    /* 8001 */ INC(1);
    /* 8002 */ LOOP();
    /* 8003 */ INC(2);                  /* delay slot */
    run();
    EXPECT("iterations", getr(1), 3);
    EXPECT("delay slot count", getr(2), 3);
    EXPECT("R12", getr(12), 0);

    begin("LOOP flags");
    setr(12, 1); setr(13, 0x8000);
    LOOP(); NOP();
    run();
    EXPECT("Z when the counter reaches 0", flags(), Z);

    begin("LJMP");
    setr(8, 0x01); setr(2, 0x9000);
    FROM(2); LJMP(8); INC(1); INC(3);
    org(1, 0x9000); INC(4); STOP(); NOP();
    run_from(0x8000);
    EXPECT("delay slot executed", getr(1), 1);
    EXPECT("skipped", getr(3), 0);
    EXPECT("target in bank 1", getr(4), 1);
    EXPECT("PBR", io[GSU_IO_PBR], 1);
    EXPECT("CBR", io[GSU_IO_CBR] | (io[GSU_IO_CBR + 1] << 8), 0x9000);
    EXPECT("R15", getr(15), 0x9003);

    begin("code running from RAM");
    io[GSU_IO_PBR] = 0x70;
    asm_at = ram + 0x0400; INC(1); INC(1); STOP(); NOP();
    run_from(0x0400);
    EXPECT("R1", getr(1), 2);

    begin("operand of a delay-slot instruction comes from the target");
    /* 8000 */ BRANCH(OP_BRA, 0x0E);    /* target = 8002 + 0E = 8010 */
    /* 8002 */ emit(0xA1);              /* IBT R1,#?? : operand byte fetched at 8010 */
    /* 8003 */ emit(0x55);              /* never used */
    org(0, 0x8010);
    /* 8010 */ emit(0x42);              /* the operand */
    /* 8011 */ INC(2); STOP(); NOP();
    run_from(0x8000);
    EXPECT("R1", getr(1), 0x0042);
    EXPECT("execution resumes after the operand", getr(2), 1);
}

static void t_prefixes(void)
{
    begin("WITH selects source and destination");
    setr(1, 1); setr(4, 0x10);
    WITH(4); ADD(1);
    run();
    EXPECT("R4", getr(4), 0x11);
    EXPECT("R0", getr(0), 0);

    begin("TO only selects the destination");
    setr(0, 0x100); setr(1, 1);
    TO(5); ADD(1);
    run();
    EXPECT("R5", getr(5), 0x101);
    EXPECT("R0", getr(0), 0x100);

    begin("an instruction consumes the prefixes");
    setr(0, 0x100); setr(1, 1); setr(2, 0x10);
    FROM(2); TO(3); NOP(); ADD(1);
    run();
    EXPECT("R3", getr(3), 0);
    EXPECT("R0", getr(0), 0x101);

    begin("a branch not taken keeps the prefixes");
    setr(0, 0x100); setr(1, 1); setr(2, 0x10);
    FROM(2); TO(3); BRANCH(OP_BEQ, 5); ADD(1);
    run();
    EXPECT("R3", getr(3), 0x11);
    EXPECT("R0", getr(0), 0x100);

    begin("a branch taken keeps them for its delay slot");
    setr(0, 0x100); setr(1, 1); setr(2, 0x10);
    /* BRA +0 lands on its own delay slot: ADD runs twice, the second
       time without any prefix */
    FROM(2); TO(3); BRANCH(OP_BRA, 0); ADD(1);
    run();
    EXPECT("R3", getr(3), 0x11);
    EXPECT("R0", getr(0), 0x101);

    begin("ALT1 then ALT2 is ALT3");
    setr(0, 5); setr(1, 5);
    ALT1(); ALT2(); emit(0x61);         /* CMP R1 */
    run();
    EXPECT("R0 untouched", getr(0), 5);
    EXPECT("flags", flags(), Z | CY);

    begin("ALT3 falls back on the ALT1 form");
    ram[0x40] = 0x34; ram[0x41] = 0x12;
    ALT3(); emit(0xA1); emit(0x20);     /* LMS R1,(40) */
    run();
    EXPECT("R1", getr(1), 0x1234);

    begin("ALT2 without an ALT2 form is ignored");
    setr(1, 0x0100); setr(2, 0xBEEF);
    FROM(2); ALT2(); emit(0x31);        /* STW (R1) */
    run();
    EXPECT("low", ram[0x0100], 0xEF);
    EXPECT("high", ram[0x0101], 0xBE);

    begin("ALT cancels a pending WITH (legacy)");
    setr(1, 1); setr(2, 0x10);
    WITH(2); ALT1(); TO(3); emit(0x51); /* TO, not MOVE; then ADC R1 */
    run();
    EXPECT("R3", getr(3), 0x11);
}

/* ---------------- plotting ---------------- */

#define MD_4    0
#define MD_16   1
#define MD_256  3
#define HT_128  0x00
#define HT_160  0x04
#define HT_192  0x20
#define HT_OBJ  0x24

/* Plots one pixel of colour 'colr' at (x, y) with plot options 'por'. */
static void plot_one(const char *name, uint32_t scmr, uint32_t scbr, uint32_t por,
                     uint32_t colr, uint32_t x, uint32_t y, uint8_t fill)
{
    begin(name);
    memset(ram, fill, sizeof(ram));
    io[GSU_IO_SCMR] = (uint8_t)(GSU_SCMR_RON | GSU_SCMR_RAN | scmr);
    io[GSU_IO_SCBR] = (uint8_t)scbr;
    setr(1, x); setr(2, y);
    IWT(0, colr); COLOR();
    IBT(0, (int)por); CMODE();
    PLOT();
    run();
}

/* Number of RAM bytes that are not 'fill'. */
static uint32_t touched(uint8_t fill)
{
    uint32_t i, n = 0;

    for (i = 0; i < sizeof(ram); i++)
        if (ram[i] != fill)
            n++;
    return n;
}

static void t_plot_layout(void)
{
    plot_one("4 colours, origin", MD_4 | HT_128, 0, 0, 3, 0, 0, 0x00);
    EXPECT("plane 0", ram[0], 0x80);
    EXPECT("plane 1", ram[1], 0x80);
    EXPECT("bytes touched", touched(0), 2);
    EXPECT("R1 incremented", getr(1), 1);

    /* tile = (9/8)*16 + 10/8 = 17, 16 bytes each; row 2 of the tile */
    plot_one("4 colours, 128 lines", MD_4 | HT_128, 0, 0, 1, 9, 10, 0x00);
    EXPECT("plane 0", ram[17 * 16 + 4], 0x40);
    EXPECT("bytes touched", touched(0), 1);

    /* tile = 2*20 + 1 = 41, 32 bytes each */
    plot_one("16 colours, 160 lines", MD_16 | HT_160, 0, 0, 0x0B, 16, 8, 0x00);
    EXPECT("plane 0", ram[41 * 32 + 0], 0x80);
    EXPECT("plane 1", ram[41 * 32 + 1], 0x80);
    EXPECT("plane 2", ram[41 * 32 + 16], 0x00);
    EXPECT("plane 3", ram[41 * 32 + 17], 0x80);
    EXPECT("bytes touched", touched(0), 3);

    /* tile = 31*24 + 23 = 767, 64 bytes each; row 7, last pixel */
    plot_one("256 colours, 192 lines", MD_256 | HT_192, 0, 0, 0xA5, 255, 191, 0x00);
    EXPECT("plane 0", ram[767 * 64 + 14], 0x01);
    EXPECT("plane 1", ram[767 * 64 + 15], 0x00);
    EXPECT("plane 2", ram[767 * 64 + 30], 0x01);
    EXPECT("plane 5", ram[767 * 64 + 47], 0x01);
    EXPECT("plane 7", ram[767 * 64 + 63], 0x01);
    EXPECT("bytes touched", touched(0), 4);
    EXPECT("R1 wraps to 16 bits", getr(1), 256);

    plot_one("clearing bits", MD_16 | HT_128, 0, 0, 0x05, 0, 0, 0xFF);
    EXPECT("plane 0", ram[0], 0xFF);
    EXPECT("plane 1", ram[1], 0x7F);
    EXPECT("plane 2", ram[16], 0xFF);
    EXPECT("plane 3", ram[17], 0x7F);

    plot_one("screen base", MD_4 | HT_128, 0x12, 0, 1, 0, 0, 0x00);
    EXPECT("plane 0", ram[0x12 * 0x400], 0x80);

    /* OBJ layout: four 128x128 quadrants of 16x16 tiles */
    plot_one("OBJ layout, right half", MD_16 | HT_OBJ, 0, 0, 1, 128, 0, 0x00);
    EXPECT("tile 256", ram[256 * 32], 0x80);
    plot_one("OBJ layout, bottom half", MD_16 | HT_OBJ, 0, 0, 1, 0, 128, 0x00);
    EXPECT("tile 512", ram[512 * 32], 0x80);
    plot_one("OBJ layout, inside a quadrant", MD_16 | HT_OBJ, 0, 0, 1, 8, 8, 0x00);
    EXPECT("tile 17", ram[17 * 32], 0x80);
    plot_one("OBJ layout forced by the plot options", MD_16 | HT_128, 0, 0x10, 1, 128, 0, 0x00);
    EXPECT("tile 256", ram[256 * 32], 0x80);
    plot_one("without it, 128 lines", MD_16 | HT_128, 0, 0x00, 1, 128, 0, 0x00);
    EXPECT("tile 16*16", ram[16 * 16 * 32], 0x80);

    plot_one("only the low bytes of R1/R2 count", MD_4 | HT_128, 0, 0, 1, 0x1209, 0x340A, 0x00);
    EXPECT("plane 0", ram[17 * 16 + 4], 0x40);
}

static void t_plot_rules(void)
{
    /* colour 0 is transparent unless the plot option bit 0 is set */
    plot_one("colour 0 skipped", MD_16 | HT_128, 0, 0x00, 0x00, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 0);
    EXPECT("R1 still incremented", getr(1), 1);

    plot_one("colour 0 plotted on request", MD_16 | HT_128, 0, 0x01, 0x00, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 4);

    plot_one("16 colours: only the low nibble is tested", MD_16 | HT_128, 0, 0x00, 0x30, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 0);

    plot_one("4 colours: the low nibble is tested", MD_4 | HT_128, 0, 0x00, 0x04, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 2);

    plot_one("256 colours: all eight bits are tested", MD_256 | HT_128, 0, 0x00, 0x30, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 6);

    plot_one("256 colours: colour 0 skipped", MD_256 | HT_128, 0, 0x00, 0x00, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 0);

    plot_one("256 colours: colour 0 plotted on request", MD_256 | HT_128, 0, 0x01, 0x00, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 8);

    /* COLOR runs before CMODE in plot_one, so the colour is still 30 */
    plot_one("256 colours, freeze high: low nibble tested", MD_256 | HT_128, 0, 0x08, 0x30, 0, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 0);

    /* dithering: odd (x ^ y) uses the high nibble */
    plot_one("dither, even pixel", MD_16 | HT_128, 0, 0x02, 0xA5, 2, 0, 0x00);
    EXPECT("plane 0", ram[0], 0x20);
    EXPECT("plane 1", ram[1], 0x00);
    EXPECT("plane 2", ram[16], 0x20);
    EXPECT("plane 3", ram[17], 0x00);

    plot_one("dither, odd pixel", MD_16 | HT_128, 0, 0x02, 0xA5, 3, 0, 0x00);
    EXPECT("plane 0", ram[0], 0x00);
    EXPECT("plane 1", ram[1], 0x10);
    EXPECT("plane 2", ram[16], 0x00);
    EXPECT("plane 3", ram[17], 0x10);

    plot_one("dither, odd row", MD_16 | HT_128, 0, 0x02, 0xA5, 2, 1, 0x00);
    EXPECT("plane 1", ram[3], 0x20);

    plot_one("dither: the selected nibble is the one tested", MD_16 | HT_128, 0, 0x02, 0x05, 3, 0, 0xFF);
    EXPECT("bytes touched", touched(0xFF), 0);

    plot_one("no dithering in 256 colours", MD_256 | HT_128, 0, 0x02, 0xA5, 3, 0, 0x00);
    EXPECT("plane 0", ram[0], 0x10);
    EXPECT("plane 7", ram[49], 0x10);

    begin("PLOT leaves the flags alone");
    set_flags(FLAGS);
    IBT(0, 1); COLOR(); PLOT();
    run();
    EXPECT("flags", flags(), FLAGS);
}

static void t_rpix(void)
{
    begin("RPIX");
    io[GSU_IO_SCMR] |= MD_16;
    set_flags(FLAGS);
    setr(1, 9); setr(2, 10);
    IBT(0, 0x0D); COLOR(); PLOT();
    DEC(1);
    TO(5); RPIX();
    run();
    EXPECT("colour read back", getr(5), 0x0D);
    EXPECT("R1 not incremented by RPIX", getr(1), 9);
    EXPECT("S and Z from the value", flags(), CY | OV);

    begin("RPIX of an empty pixel");
    io[GSU_IO_SCMR] |= MD_256;
    setr(1, 100); setr(2, 50); setr(5, 0x1234);
    TO(5); RPIX();
    run();
    EXPECT("colour", getr(5), 0);
    EXPECT("flags", flags(), Z);

    begin("RPIX, 256 colours");
    io[GSU_IO_SCMR] |= MD_256 | HT_192;
    setr(1, 200); setr(2, 150);
    IWT(0, 0xC7); COLOR(); PLOT();
    DEC(1);
    TO(5); RPIX();
    run();
    EXPECT("colour read back", getr(5), 0xC7);
}

/* ---------------- cache, robustness ---------------- */

static void t_cache(void)
{
    int i;

    begin("CACHE");
    for (i = 0; i < 0x13; i++)
        NOP();
    /* 8013 */ CACHE();
    run();
    EXPECT("CBR = address of the next opcode & FFF0", io[GSU_IO_CBR] | (io[GSU_IO_CBR + 1] << 8), 0x8010);

    begin("cached code may run while the SNES owns the ROM");
    CACHE(); STOP(); NOP();
    org(0, 0x8100); INC(1); STOP(); NOP();
    run_from(0x8000);
    io[GSU_IO_SCMR] = 0;
    run_from(0x8100);
    EXPECT("ran inside the cache window", getr(1), 1);
    setr(15, 0x8200);                       /* just outside: 8000..81FF */
    io[GSU_IO_SFR] |= GSU_SFR_G;
    gsu_run(100);
    EXPECT("refused outside of it", sfr() & GSU_SFR_G, 0);
    EXPECT("R15", getr(15), 0x8200);
    EXPECT("CBR", io[GSU_IO_CBR] | (io[GSU_IO_CBR + 1] << 8), 0x8000);
    gsu_cache_flush();
    EXPECT("a flush resets CBR", io[GSU_IO_CBR] | (io[GSU_IO_CBR + 1] << 8), 0);
    setr(15, 0x8100);
    io[GSU_IO_SFR] |= GSU_SFR_G;
    gsu_run(100);
    EXPECT("refused after a flush", getr(1), 1);
    gsu_cache_write(0x3100);                /* accepted, no effect */
}

/* ---------------- save states ---------------- */

/* Uses every piece of state that lives outside the register image. */
static void state_program(void)
{
    io[GSU_IO_SCMR] |= 1;                       /* 16 colours */
    CACHE();
    IBT(0, 0x02); CMODE();                      /* dithering */
    IBT(0, 0x5A); COLOR();
    IBT(1, 21); IBT(2, 30); PLOT(); PLOT();     /* colour 5, then colour A */
    IWT(3, 0x0200); IWT(4, 0x1357);
    FROM(4); STW(3);
    INC(4); FROM(4); SBK();                     /* (0200) = 1358 */
    IWT(14, 0x8123); TO(10); GETB();
    FROM(4); TO(5); ADD(2);                     /* R5 = 1358 + 30 */
    STOP(); NOP();
    setr(15, 0x8000);
    io[GSU_IO_SFR] |= GSU_SFR_G;
}

static int same_debug(const gsu_debug *a, const gsu_debug *b)
{
    return a->pipe == b->pipe && a->sreg == b->sreg && a->dreg == b->dreg
        && a->colr == b->colr && a->por == b->por && a->rom_buffer == b->rom_buffer
        && a->cache_on == b->cache_on && a->last_ram_addr == b->last_ram_addr;
}

/* A session saved after any number of steps resumes as if never interrupted. */
static void t_state(void)
{
    static uint8_t io_ref[GSU_IO_SIZE], ram_ref[sizeof(ram)];
    static uint8_t io_mid[GSU_IO_SIZE], ram_mid[sizeof(ram)];
    gsu_debug ref, mid, back;
    uint32_t total, k, bad_set = 0, bad_io = 0, bad_ram = 0, bad_debug = 0;

    begin("save state: uninterrupted run");
    state_program();
    total = gsu_run(100000);
    memcpy(io_ref, io, sizeof(io));
    memcpy(ram_ref, ram, sizeof(ram));
    gsu_get_debug(&ref);
    EXPECT("stopped", sfr() & GSU_SFR_G, 0);
    EXPECT("R5", getr(5), 0x1376);
    EXPECT("R10", getr(10), rom_pattern(0x123));
    EXPECT("(0200)", ram[0x200] | (ram[0x201] << 8), 0x1358);
    EXPECT("cache seen", ref.cache_on, 1);

    for (k = 1; k < total; k++)
    {
        begin("save state: saved");
        state_program();
        gsu_run(k);
        memcpy(io_mid, io, sizeof(io));
        memcpy(ram_mid, ram, sizeof(ram));
        gsu_get_debug(&mid);

        begin("save state: restored");          /* a fresh core: all is lost */
        state_program();
        memcpy(io, io_mid, sizeof(io));
        memcpy(ram, ram_mid, sizeof(ram));
        gsu_set_debug(&mid);
        gsu_get_debug(&back);
        bad_set += !same_debug(&back, &mid);
        gsu_run(100000);
        gsu_get_debug(&back);
        bad_io += memcmp(io, io_ref, sizeof(io)) != 0;
        bad_ram += memcmp(ram, ram_ref, sizeof(ram)) != 0;
        bad_debug += !same_debug(&back, &ref);
    }
    EXPECT("steps: the NOP left by reset, then 24 opcode bytes", total, 25);
    EXPECT("state read back as written", bad_set, 0);
    EXPECT("same registers at the end", bad_io, 0);
    EXPECT("same RAM at the end", bad_ram, 0);
    EXPECT("same internal state at the end", bad_debug, 0);
}

static void t_robust(void)
{
    gsu_config c;
    static uint8_t small_io[GSU_IO_SIZE];

    test_name = "configuration checks";
    c.io = small_io; c.rom = rom; c.rom_size = ROM_SIZE; c.ram = ram; c.ram_size = RAM_SIZE;
    EXPECT("valid", gsu_reset(&c), 0);
    c.rom_size = 0x4000;
    EXPECT("ROM too small", gsu_reset(&c), -1);
    c.rom_size = ROM_SIZE; c.ram_size = 0x18000;
    EXPECT("RAM size not a power of two", gsu_reset(&c), -1);
    c.ram_size = 0x4000;
    EXPECT("RAM too small", gsu_reset(&c), -1);
    c.ram_size = 0x40000;
    EXPECT("256 KiB of RAM accepted", gsu_reset(&c), 0);
    c.ram_size = 0x80000;
    EXPECT("more refused", gsu_reset(&c), -1);
    c.ram_size = RAM_SIZE; c.io = NULL;
    EXPECT("no register image", gsu_reset(&c), -1);
    c.io = small_io; c.rom = NULL;
    EXPECT("no ROM", gsu_reset(&c), -1);
    c.rom = rom; c.ram = NULL;
    EXPECT("no RAM", gsu_reset(&c), -1);
    EXPECT("NULL", gsu_reset(NULL), -1);

    /* the screen may be anywhere: writes wrap inside the RAM */
    begin_sized("screen beyond the RAM", ROM_SIZE, 0x8000);
    io[GSU_IO_SCMR] |= MD_256 | HT_OBJ;
    io[GSU_IO_SCBR] = 0xFF;
    setr(1, 255); setr(2, 255);
    IBT(0, -1); COLOR(); PLOT();
    run();
    /* base 3FC00 + tile 1023 * 64 + 14 = 4FBCE, wrapped to 32 KiB */
    EXPECT("plane 0", ram[0x4FBCE & 0x7FFF], 0x01);

    begin_sized("smallest ROM", 0x8000, RAM_SIZE);
    IBT(0, 0x41); ROMB();
    IWT(14, 0xC123); TO(5); GETB();
    run();
    EXPECT("every bank maps the only block", getr(5), rom_pattern(0x4123));
}

int main(void)
{
    test_name = "before the first reset";
    EXPECT("nothing runs", gsu_run(100), 0);

    t_session();
    t_start_address();
    t_slices();
    t_slices_rom_buffer();
    t_block_loops();
    t_moves();
    t_add_sub();
    t_logic();
    t_mult();
    t_shifts();
    t_unary();
    t_ram();
    t_rom();
    t_colour();
    t_branches();
    t_jumps();
    t_prefixes();
    t_plot_layout();
    t_plot_rules();
    t_rpix();
    t_cache();
    t_state();
    t_robust();

    printf("unit tests: %d checks, %d failure%s\n", checks, failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
