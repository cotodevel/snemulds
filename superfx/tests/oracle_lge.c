/*
 * Adapter around the legacy SuperFX module of SNEmul for DOS (sfxemu.c and
 * sfxinst.c), used as a behavioural reference by the differential test.
 *
 * Nothing from that module is copied into this repository: its two source
 * files and its headers are compiled straight from the directory given by
 * ORACLE_DIR (see the Makefile). This file is only built by "make diff".
 */
#include <string.h>
#include "superfx.h"    /* from ORACLE_DIR */
#include "sfxinst.h"    /* from ORACLE_DIR */
#include "oracle.h"

extern struct s_FxRegs GSU;

static struct s_SuperFX cfg;

/*
 * The legacy module only recomputes its screen layout when the colour
 * depth or the height changes, not when SCBR alone changes. The new core
 * always honours SCBR. With this flag set (the default) the adapter forces
 * the recomputation, so that the comparison is not polluted by that bug.
 */
int oracle_fix_scbr = 1;

void oracle_reset(uint8_t *io, uint8_t *rom, uint32_t rom_size, uint8_t *ram, uint32_t ram_banks)
{
    /* The legacy reset does not clear the whole state: do it here. */
    memset(&GSU, 0, sizeof(GSU));

    cfg.vFlags = 0;
    cfg.Regs = io;
    cfg.RamBanks = ram_banks;       /* 64 KiB each */
    cfg.Ram = ram;
    cfg.RomBanks = rom_size >> 15;
    cfg.Rom = rom;
    SuperFXReset(&cfg);
}

void oracle_run(uint32_t steps)
{
    if (oracle_fix_scbr)
        GSU.vPrevScreenHeight = ~0u;
    SuperFXEmulate(steps);
}

void oracle_flush(void)
{
    SuperFXFlushCache();
}

void oracle_get_debug(oracle_debug *out)
{
    out->pipe = GSU.vPipe;
    out->sreg = (uint8_t)(GSU.pvSreg - GSU.avReg);
    out->dreg = (uint8_t)(GSU.pvDreg - GSU.avReg);
    out->colr = (uint8_t)GSU.vColorReg;
    out->por = (uint8_t)GSU.vPlotOptionReg;
    out->rom_buffer = GSU.vRomBuffer;
    out->cache_on = GSU.bCacheActive ? 1 : 0;
    out->last_ram_addr = (uint16_t)GSU.vLastRamAdr;
}
