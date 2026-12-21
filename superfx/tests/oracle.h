/* Interface of the reference ("oracle") engine used by test_diff.c. */
#ifndef GSU_ORACLE_H_
#define GSU_ORACLE_H_

#include <stdint.h>

/* Same layout as gsu_debug (gsu.h), kept separate so that the adapter does
   not have to include gsu.h next to the legacy headers. */
typedef struct oracle_debug
{
    uint8_t  pipe;
    uint8_t  sreg, dreg;
    uint8_t  colr;
    uint8_t  por;
    uint8_t  rom_buffer;
    uint8_t  cache_on;
    uint16_t last_ram_addr;
} oracle_debug;

extern int oracle_fix_scbr;

void oracle_reset(uint8_t *io, uint8_t *rom, uint32_t rom_size, uint8_t *ram, uint32_t ram_banks);
void oracle_run(uint32_t steps);
void oracle_flush(void);
void oracle_get_debug(oracle_debug *out);

#endif
