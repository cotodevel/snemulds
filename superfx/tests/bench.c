/*
 * Speed of the core on the host, in millions of steps per second, on two
 * workloads:
 *   - "random": the wild scenarios of the test generator (every opcode,
 *     many prefixes, short sessions);
 *   - "render": a hand-written loop that mixes arithmetic, a multiply, RAM
 *     access and PLOT, closer to what a game does.
 * Built with ORACLE_DIR, the legacy module runs the same workloads.
 *
 * Host figures only say how the two implementations compare; they are not
 * a prediction of the speed on an ARM9.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "testlib.h"
#include "gsu_asm.h"
#ifdef WITH_ORACLE
#include "oracle.h"
#endif

static uint8_t io[GSU_IO_SIZE], io_image[GSU_IO_SIZE];
static uint8_t ram[SC_RAM_SIZE], ram_image[SC_RAM_SIZE];
static scenario sc;

typedef struct engine
{
    const char *name;
    void (*reset)(void);
    void (*run)(uint32_t steps);
    void (*flush)(void);
} engine;

static uint64_t steps_done;     /* counted by the new core only */

static void new_reset(void)
{
    gsu_config c;
    c.io = io; c.rom = sc.rom; c.rom_size = sc.rom_size; c.ram = ram; c.ram_size = sc.ram_size;
    gsu_reset(&c);
}
static void new_run(uint32_t steps) { steps_done += gsu_run(steps); }
static void new_flush(void)         { gsu_cache_flush(); }

#ifdef WITH_ORACLE
static void old_reset(void)         { oracle_reset(io, sc.rom, sc.rom_size, ram, sc.ram_size >> 16); }
static void old_run(uint32_t steps) { oracle_run(steps); }
static void old_flush(void)         { oracle_flush(); }
#endif

/* Time spent inside e->run() only. */
static double run_time;

static void timed_run(const engine *e, uint32_t steps)
{
    clock_t t0 = clock();
    e->run(steps);
    run_time += (double)(clock() - t0) / CLOCKS_PER_SEC;
}

static void random_workload(const engine *e, uint32_t scenarios)
{
    uint32_t seed;

    for (seed = 1; seed <= scenarios; seed++)
    {
        int slice, flush;

        sc_prepare(&sc, seed, SC_WILD, ram_image, io_image);
        e->reset();
        memcpy(ram, ram_image, SC_RAM_SIZE);
        memcpy(io, io_image, GSU_IO_SIZE);
        for (slice = 0; slice < SC_MAX_SLICES; slice++)
        {
            timed_run(e, sc_slice_length(&sc));
            if (!sc_between_slices(&sc, io, &flush))
                break;
            if (flush)
                e->flush();
        }
    }
}

#define RENDER_PASSES 60u

static void render_workload(const engine *e)
{
    uint32_t pass;

    sc.kind = SC_BANKED;
    sc.rom = sc.rom_alloc + SC_ROM_PAD;
    sc.rom_size = 0x10000;
    sc.ram_size = 0x20000;
    memset(sc.rom_alloc, 0x01, SC_ROM_PAD + sc.rom_size);

    asm_at = sc.rom;
    /* 8000 */ IWT(12, 0x8000);                 /* loop counter */
    /* 8003 */ IWT(13, 0x8009);                 /* loop address */
    /* 8006 */ IWT(10, 0x0400);                 /* a pointer into RAM */
    /* 8009 */ FROM(3); TO(4); ADD(5);          /* loop: some arithmetic */
               WITH(5); ADDI(3);
               FROM(4); TO(6); LMULT();
               FROM(4); STW(10);                /* RAM write */
               TO(7); LDW(10);                  /* RAM read  */
               FROM(7); COLOR();
               PLOT();                          /* advances R1 */
               WITH(2); ADDI(1);                /* and one line down */
               INC(10); INC(10);
               LOOP();
               NOP();                           /* delay slot */
               STOP(); NOP();

    e->reset();
    memset(ram, 0, sizeof(ram));
    io[GSU_IO_SCMR] = GSU_SCMR_RON | GSU_SCMR_RAN | 1 | GSU_SCMR_HT1;    /* 16 colours, 192 lines */
    for (pass = 0; pass < RENDER_PASSES; pass++)
    {
        io[GSU_IO_R(15)] = 0x00;
        io[GSU_IO_R(15) + 1] = 0x80;
        io[GSU_IO_SFR] |= GSU_SFR_G;
        while (io[GSU_IO_SFR] & GSU_SFR_G)
            timed_run(e, 1330);
    }
}

int main(int argc, char **argv)
{
    static const engine fresh = { "new", new_reset, new_run, new_flush };
#ifdef WITH_ORACLE
    static const engine legacy = { "legacy", old_reset, old_run, old_flush };
    const engine *const engines[] = { &fresh, &legacy };
#else
    const engine *const engines[] = { &fresh };
#endif
    uint32_t scenarios = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 3000;
    uint64_t random_steps, render_steps;
    unsigned round, k;

    sc.rom_alloc = malloc(SC_ROM_PAD + SC_ROM_MAX);
    if (!sc.rom_alloc)
        return 2;

    /* both engines execute the same steps: count them once with the new core */
    steps_done = 0; random_workload(&fresh, scenarios); random_steps = steps_done;
    steps_done = 0; render_workload(&fresh);            render_steps = steps_done;

    printf("workloads: random = %.1f M steps, render = %.1f M steps\n",
           (double)random_steps / 1e6, (double)render_steps / 1e6);
    for (round = 0; round < 3; round++)
    {
        for (k = 0; k < sizeof(engines) / sizeof(engines[0]); k++)
        {
            double t_random, t_render;

            run_time = 0; random_workload(engines[k], scenarios); t_random = run_time;
            run_time = 0; render_workload(engines[k]);            t_render = run_time;
            printf("%-7s random: %6.1f M steps/s   render: %6.1f M steps/s\n", engines[k]->name,
                   (double)random_steps / (t_random > 0 ? t_random : 1e-9) / 1e6,
                   (double)render_steps / (t_render > 0 ? t_render : 1e-9) / 1e6);
        }
    }
    return 0;
}
