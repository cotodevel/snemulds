/***********************************************************/
/* This source is part of SNEmulDS                         */
/* ------------------------------------------------------- */
/* Glue between the SNES core and the GSU (Super FX) core. */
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
 * The GSU core (superfx/gsu.c) knows nothing about the SNES. This file:
 *  - detects GSU cartridges and sets up the memory map of one
 *    (ROM at 00-3F:8000-FFFF and 40-5F:0000-FFFF, RAM at 70-71 and
 *    00-3F:6000-7FFF), see superfx/INTEGRATION.md;
 *  - routes $3000-$32FF to the register image of the core;
 *  - runs the GSU once per scan line and raises the SNES IRQ when a GSU
 *    program STOPs with interrupts enabled.
 */

#include <string.h>
#include <stdio.h>

#include "common.h"
#include "snes.h"
#include "cfg.h"
#include "core.h"
#include "opcodes.h"
#include "consoleTGDS.h"
#include "gsu.h"
#include "superfx_glue.h"

uint8 GSU_io[GSU_IO_SIZE] __attribute__((aligned(4)));
/* Instructions per scan line at 21.4 MHz. CLSR bit 0 = 0 asks for half of it
   (10.7 MHz): Star Fox never sets the bit, Yoshi's Island does. The bit is
   ignored: a 3D frame then takes fewer SNES frames, so less time is spent on
   the rest of the SNES (Star Fox: 9% more 3D frames per second). */
IN_DTCM int SuperFX_steps_per_line = 1330;

extern int BG3SplitCount;       /* ppu.c */
IN_DTCM static int  gsu_irq_line;   /* STOP with IRQ enabled, SFR not read yet */

/* Statistics, printed on the no$gba debug channel (melonDS: stdout). */
IN_DTCM static uint32 st_lines, st_busy_lines, st_steps, st_starts, st_irqs;
static int    st_trace = 0;       /* first STOPs are logged one by one */
IN_DTCM static uint32 st_nobus;           /* lines where GO was set without RON+RAN */
IN_DTCM static int    st_iolog = 0;       /* first register accesses are logged */

static void SuperFX_debug(const char *text);
IN_DTCM static uint32 st_clk0, st_gsu_clk;
IN_DTCM static int    st_startlog = 400;  /* first GSU starts are logged */
IN_DTCM static uint32 st_cachew;          /* SNES writes to the cache RAM */

static void SuperFX_logstart(void)
{
	static char msg[96];

	if (st_startlog <= 0)
		return;
	st_startlog--;
	snprintf(msg, sizeof(msg), "GO %02X:%04X scmr %02X cbr %04X rombr %02X line %d pc %02X:%04X",
	         GSU_io[GSU_IO_PBR], GSU_io[30] | (GSU_io[31] << 8), GSU_io[GSU_IO_SCMR],
	         GSU_io[GSU_IO_CBR] | (GSU_io[GSU_IO_CBR + 1] << 8), GSU_io[GSU_IO_ROMBR],
	         SNES.V_Count, (unsigned)(S & 0xFF),
	         (unsigned)(((uint32)PCptr + SnesPCOffset) & 0xFFFF));
	SuperFX_debug(msg);
}  /* melonDS system clock (33.5 MHz) */


/* no$gba clock counter as melonDS implements it; 0 on hardware. */
static inline uint32 SuperFX_clock(void)
{
	return *(volatile uint32 *)0x04FFFA20;
}

static void SuperFX_logio(char rw, uint32 o, uint8 v)
{
	static char msg[80];

	if (st_iolog <= 0)
		return;
	st_iolog--;
	/* registers of the asm 65816 core, saved by IORead/IOWrite */
	snprintf(msg, sizeof(msg), "GSU %c %04X %02X line %d pc %02X:%04X mx %d%d dec %08lX", rw,
	         (unsigned)(0x3000 + o), v, SNES.V_Count,
	         (unsigned)(S & 0xFF), (unsigned)(((uint32)PCptr + SnesPCOffset) & 0xFFFF),
	         (int)((SaveR8 >> 7) & 1), (int)((SaveR8 >> 6) & 1),
	         (unsigned long)((uint32 *)&PCptr)[-6]);   /* SaveEmuDecoder (r3) */
	SuperFX_debug(msg);
}

static void SuperFX_debug(const char *text)
{
	/* no$gba "String Out (with parameters, plus linefeed)". Ignored by
	   the hardware: nothing is mapped at that address. */
	*(volatile uint32 *)0x04FFFA18 = (uint32)text;
}

int SuperFX_detect(void)
{
	uint8 t = SNES.ROM_info.ROMtype;

	if (SNES.HiROM)
		return 0;
	return t == 0x13 || t == 0x14 || t == 0x15 || t == 0x1A;
}

/* Bank swap of the "odd" Super FX dumps: in 32 KiB blocks, bits 1-2 and
   bits 3-4 of the block number are exchanged (CFG.InterleavedROM2 in
   UnInterleaveROM). The header still sits at 7FC0 and the checksum, a plain
   sum, still matches, so the header does not tell. Long calls (JSL) do:
   their targets usually follow an RTS/RTL; count them with and without the
   swap. YISLAND (2 MiB): 16 against 1322; a linear LoROM: 134 against 2. */
static uint32 ilv_swap(uint32 b)
{
	return (b & ~0x1Eu) | ((b & 6u) << 2) | ((b & 0x18u) >> 2);
}

int SuperFX_fixInterleave(void)
{
	const uint8 *r = SNESC.ROM;
	uint32 nb = (uint32)SNES.ROMSize >> 15;
	uint32 i, a, b, sb, lin = 0, swp = 0;

	if (nb < 32 || (nb & 31))   /* the swap needs whole 1 MiB units */
		return 0;
	for (i = 0; i + 3 < (uint32)SNES.ROMSize; i++)
	{
		if (r[i] != 0x22)
			continue;
		a = r[i + 1] | (r[i + 2] << 8);
		b = r[i + 3];
		if (a <= 0x8000 || b == 0 || b >= 0x40 || b >= nb)
			continue;
		sb = ilv_swap(b);
		if (sb == b || sb >= nb)
			continue;
		a &= 0x7FFF;
		if (r[(b << 15) + a - 1] == 0x60 || r[(b << 15) + a - 1] == 0x6B)
			lin++;
		if (r[(sb << 15) + a - 1] == 0x60 || r[(sb << 15) + a - 1] == 0x6B)
			swp++;
	}
	{
		static char m[80];
		snprintf(m, sizeof(m), "SuperFX: JSL targets linear %lu swapped %lu",
		         (unsigned long)lin, (unsigned long)swp);
		SuperFX_debug(m);
	}
	if (swp <= 4 * lin + 16)
		return 0;
	CFG.InterleavedROM = CFG.InterleavedROM2 = 1;
	UnInterleaveROM();
	return 1;
}

/* The start of the ROM, copied to the NWRAM of the DSi (nwram.h): the GSU
   program of Star Fox and most of what the 65816 runs are there. Size of the
   copy, 0 without NWRAM. Nothing writes to the ROM once it is loaded. */
static uint32 fast_rom(void)
{
	uint32 n = SNES.ROMSize & ~0x7FFF;

	if (!NWRAM_on)
		return 0;
	if (n > NWRAM_ROM_SIZE)
		n = NWRAM_ROM_SIZE;
	memcpy(NWRAM_ROM, SNESC.ROM, n);
	return n;
}

void SuperFX_reset(void)
{
	gsu_config c;

	memset(SUPERFX_RAM_ADDRESS, 0, SUPERFX_RAM_SIZE);
	c.io       = GSU_io;
	c.rom      = SNESC.ROM;
	c.rom_size = SNES.ROMSize;
	c.ram      = SUPERFX_RAM_ADDRESS;
	c.ram_size = SUPERFX_RAM_SIZE;
	if (gsu_reset(&c) != 0)
	{
		GUI_printf((sint8 *)"SuperFX: unusable ROM/RAM setup");
		CFG.SuperFX = 0;
		return;
	}
	gsu_fast_rom(SNESC.ROM, NWRAM_ROM, fast_rom());
	/* VCR: 1 = MARIO chip / GSU-1, 4 = GSU-2 (the 2 MiB games). */
	GSU_io[GSU_IO_VCR] = (SNES.ROMSize > 0x100000) ? 4 : 1;
	gsu_irq_line = 0;
	st_lines = st_busy_lines = st_steps = st_starts = st_irqs = 0;
	SuperFX_debug(NWRAM_on ? "SuperFX: reset, NWRAM on" : "SuperFX: reset, NWRAM off");
}

/* Called by InitLoROMMap() after the normal LoROM map is built and before
   FixMap(): a MAP entry is then a pointer that the 16-bit offset is added
   to. */
void SuperFX_map(void)
{
	int bank, i, blk;
	uint32 off;

	for (bank = 0; bank < 0x40; bank++)
	{
		/* 6000-7FFF: first 8 KiB of the GSU RAM */
		blk = bank * 8 + 3;
		MAP[blk] = MAP[blk + 0x400] = SUPERFX_RAM_ADDRESS - 0x6000;
		SNES.BlockIsRAM[blk] = SNES.BlockIsRAM[blk + 0x400] = TRUE;
		SNES.BlockIsROM[blk] = SNES.BlockIsROM[blk + 0x400] = FALSE;
	}
	for (bank = 0x40; bank < 0x60; bank++)
	{
		/* 40-5F: the ROM again, 64 KiB per bank, mirrored */
		off = (uint32)(bank - 0x40) << 16;
		while (off >= (uint32)SNES.ROMSize)
			off -= SNES.ROMSize;
		for (i = 0; i < 8; i++)
		{
			blk = bank * 8 + i;
			MAP[blk] = MAP[blk + 0x400] = SNESC.ROM + off;
			SNES.BlockIsROM[blk] = SNES.BlockIsROM[blk + 0x400] = TRUE;
			SNES.BlockIsRAM[blk] = SNES.BlockIsRAM[blk + 0x400] = FALSE;
		}
	}
	for (bank = 0x70; bank < 0x72; bank++)
	{
		/* 70-71: the GSU RAM */
		for (i = 0; i < 8; i++)
		{
			blk = bank * 8 + i;
			MAP[blk] = SUPERFX_RAM_ADDRESS + ((bank - 0x70) << 16);
			SNES.BlockIsRAM[blk] = TRUE;
			SNES.BlockIsROM[blk] = FALSE;
		}
	}
	{
		/* the 8 KiB blocks of the start of the ROM: read from its copy */
		uint32 n = fast_rom();

		for (blk = 0; blk < 0x800; blk++)
		{
			uint32 o = (uint32)(MAP[blk] + ((blk & 7) << 13) - SNESC.ROM);

			if (SNES.BlockIsROM[blk] && o < n && n - o >= 0x2000)
				MAP[blk] += NWRAM_ROM - SNESC.ROM;
		}
	}
}

/* Cartridges with a battery keep the save in the GSU RAM; its size is in
   the header at $FFBD (2^n KiB). The SRAM load/save code uses SNESC.SRAM. */
void SuperFX_setupSRAM(void)
{
	uint8 t = SNES.ROM_info.ROMtype;
	uint8 n = SNESC.ROM[0x7FBD] & 0x0F;

	SNESC.SRAM = SUPERFX_RAM_ADDRESS;
	if ((t == 0x15 || t == 0x1A) && n >= 1 && n <= 7)
		SNESC.SRAMMask = (1024 << n) - 1;
	else
		SNESC.SRAMMask = 0;
}

uint8 SuperFX_read(uint32 address)
{
	uint32 o = (address & 0xFFFF) - 0x3000;
	uint8  b;

	/* a running program keeps its registers in the core */
	if (o == GSU_IO_SFR || o == GSU_IO_SFR + 1)
		gsu_sync_sfr();
	else
		gsu_sync();
	b = GSU_io[o];

	SuperFX_logio('r', o, b);
	if (o == GSU_IO_SFR + 1)
	{
		/* reading SFR high acknowledges the interrupt */
		GSU_io[o] = b & 0x7F;
		gsu_irq_line = 0;
	}
	return b;
}

#ifdef GSU_LOCKSTEP
/*
 * Test build: each slice runs twice from the same state, with the C loop of
 * gsu_run() then with the assembly one (gsu_asm.S). The registers, the
 * hidden state and the RAM must be the same; the C result is kept. LOCKSTEP
 * lines in the log, with the first difference of each bad slice.
 */
#include "gsu_asm.h"
extern uint32_t gsu_core_size(void);
extern void gsu_core_save(void *dst);
extern void gsu_core_load(const void *src);

#define LS_RAM0 ((uint8 *)0x02F00000)   /* unused TWL RAM, see autotest.c */
#define LS_RAM1 ((uint8 *)0x02F20000)
static uint8  ls_io0[GSU_IO_SIZE], ls_io1[GSU_IO_SIZE];
static uint8  ls_core0[1536], ls_core1[1536];
static uint32 ls_slices, ls_bad, ls_count;

static int ls_first_diff(const uint8 *a, const uint8 *b, uint32 n)
{
	uint32 i;

	for (i = 0; i < n; i++)
		if (a[i] != b[i])
			return (int)i;
	return -1;
}

static uint32 gsu_run_lockstep(uint32 steps)
{
	static char msg[160];
	const uint32 core = gsu_core_size();
	uint32 n1, n2;
	int dio, dcore, dram;

	gsu_keep_state = 0;     /* each slice from the register image */
	/* one slice out of 8: three copies of 128 KiB per slice are slow */
	if (core > sizeof(ls_core0) || (ls_count++ & 7) != 0)
	{
		gsu_use_asm = 0;
		return gsu_run(steps);
	}
	memcpy(ls_io0, GSU_io, GSU_IO_SIZE);
	gsu_core_save(ls_core0);
	memcpy(LS_RAM0, SUPERFX_RAM_ADDRESS, SUPERFX_RAM_SIZE);

	gsu_use_asm = 0;
	n1 = gsu_run(steps);
	memcpy(ls_io1, GSU_io, GSU_IO_SIZE);
	gsu_core_save(ls_core1);
	memcpy(LS_RAM1, SUPERFX_RAM_ADDRESS, SUPERFX_RAM_SIZE);

	memcpy(GSU_io, ls_io0, GSU_IO_SIZE);
	gsu_core_load(ls_core0);
	memcpy(SUPERFX_RAM_ADDRESS, LS_RAM0, SUPERFX_RAM_SIZE);
	gsu_use_asm = 1;
	n2 = gsu_run(steps);

	ls_slices++;
	dio = ls_first_diff(ls_io1, GSU_io, GSU_IO_SIZE);
	gsu_core_save(ls_core0);
	dcore = ls_first_diff(ls_core1, ls_core0, core);
	dram = ls_first_diff(LS_RAM1, SUPERFX_RAM_ADDRESS, SUPERFX_RAM_SIZE);
	if (n1 != n2 || dio >= 0 || dcore >= 0 || dram >= 0)
	{
		ls_bad++;
		if (ls_bad <= 30)
		{
			snprintf(msg, sizeof(msg),
			         "LOCKSTEP bad slice %lu from %02X:%04X steps %lu/%lu io %d (%02X/%02X) core %d (%02X/%02X) ram %d (%02X/%02X)",
			         (unsigned long)ls_slices, ls_io0[GSU_IO_PBR], ls_io0[30] | (ls_io0[31] << 8),
			         (unsigned long)n1, (unsigned long)n2,
			         dio, dio >= 0 ? ls_io1[dio] : 0, dio >= 0 ? GSU_io[dio] : 0,
			         dcore, dcore >= 0 ? ls_core1[dcore] : 0, dcore >= 0 ? ls_core0[dcore] : 0,
			         dram, dram >= 0 ? LS_RAM1[dram] : 0, dram >= 0 ? SUPERFX_RAM_ADDRESS[dram] : 0);
			SuperFX_debug(msg);
		}
		/* go on with the C result */
		memcpy(GSU_io, ls_io1, GSU_IO_SIZE);
		gsu_core_load(ls_core1);
		memcpy(SUPERFX_RAM_ADDRESS, LS_RAM1, SUPERFX_RAM_SIZE);
	}
	if ((ls_slices & 0x3FFF) == 0)
	{
		snprintf(msg, sizeof(msg), "LOCKSTEP slices %lu bad %lu",
		         (unsigned long)ls_slices, (unsigned long)ls_bad);
		SuperFX_debug(msg);
	}
	return n1;
}
#define gsu_run gsu_run_lockstep
#endif

static void SuperFX_exec(void)
{
	uint32 n;

	if (!(GSU_io[GSU_IO_SFR] & GSU_SFR_G))
		return;
	if ((GSU_io[GSU_IO_SCMR] & (GSU_SCMR_RON | GSU_SCMR_RAN)) !=
	    (GSU_SCMR_RON | GSU_SCMR_RAN))
	{
		st_nobus++;
		return;
	}

	{
		uint32 t = SuperFX_clock();

		n = gsu_run(SuperFX_steps_per_line);
		st_gsu_clk += SuperFX_clock() - t;
	}
	st_steps += n;
	if (n)
		st_busy_lines++;
	if (!(GSU_io[GSU_IO_SFR] & GSU_SFR_G))
	{
		if (GSU_io[GSU_IO_SFR + 1] & 0x80)
			gsu_irq_line = 1;
		if (st_trace > 0)
		{
			static char msg[96];

			st_trace--;
			snprintf(msg, sizeof(msg), "SuperFX: STOP at %02X:%04X SFR=%04X CFGR=%02X",
			         GSU_io[GSU_IO_PBR], GSU_io[30] | (GSU_io[31] << 8),
			         GSU_io[GSU_IO_SFR] | (GSU_io[GSU_IO_SFR + 1] << 8),
			         GSU_io[GSU_IO_CFGR]);
			SuperFX_debug(msg);
		}
	}
}

void SuperFX_write(uint32 address, uint8 value)
{
	uint32 o = (address & 0xFFFF) - 0x3000;

	gsu_sync();     /* the image is up to date before it changes */
	SuperFX_logio('w', o, value);
	switch (o)
	{
	case GSU_IO_R(15) + 1:              /* writing R15 high starts the GSU */
		GSU_io[o] = value;
		GSU_io[GSU_IO_SFR] |= GSU_SFR_G;
		st_starts++;
		SuperFX_logstart();
		SuperFX_exec();
		break;

	case GSU_IO_SFR:
	{
		uint8 old = GSU_io[o];

		GSU_io[o] = value;
		if ((old ^ value) & GSU_SFR_G)
		{
			if (value & GSU_SFR_G)
			{
				st_starts++;
				SuperFX_logstart();
				SuperFX_exec();
			}
			else
				gsu_cache_flush();
		}
		break;
	}

	case GSU_IO_PBR:
	case GSU_IO_ROMBR:
		GSU_io[o] = value & 0x7F;
		break;

	case GSU_IO_VCR:                    /* read only */
		break;

	default:
		GSU_io[o] = value;
		if (o >= GSU_IO_CACHE)
		{
			st_cachew++;
			gsu_cache_write(address & 0xFFFF);
		}
		break;
	}
}

/* Save state block: magic, version, register image, internal GSU state
   (gsu_debug), glue state, cartridge RAM. */
#define GSU_STATE_MAGIC   0x31555347u   /* "GSU1" */

typedef struct
{
	uint32    magic;
	uint32    ram_size;
	gsu_debug dbg;
	uint8     irq_line;
	uint8     pad[3];
} gsu_state_header;

int SuperFX_saveState(FILE *f)
{
	static gsu_state_header h;   /* static: kept off the DTCM stack (file I/O) */

	gsu_sync();
	memset(&h, 0, sizeof(h));
	h.magic = GSU_STATE_MAGIC;
	h.ram_size = SUPERFX_RAM_SIZE;
	gsu_get_debug(&h.dbg);
	h.irq_line = (uint8)gsu_irq_line;
	if (fwrite(&h, 1, sizeof(h), f) != sizeof(h) ||
	    fwrite(GSU_io, 1, GSU_IO_SIZE, f) != GSU_IO_SIZE ||
	    NWRAM_fwrite(SUPERFX_RAM_ADDRESS, SUPERFX_RAM_SIZE, f) != SUPERFX_RAM_SIZE)
		return -1;
	return 0;
}

int SuperFX_loadState(FILE *f)
{
	static gsu_state_header h;

	if (fread(&h, 1, sizeof(h), f) != sizeof(h) ||
	    h.magic != GSU_STATE_MAGIC || h.ram_size != SUPERFX_RAM_SIZE)
	{
		SuperFX_debug("SuperFX: no GSU state in the snapshot");
		return -1;
	}
	SuperFX_reset();   /* gsu_reset(): clears the image and the core state */
	if (fread(GSU_io, 1, GSU_IO_SIZE, f) != GSU_IO_SIZE ||
	    NWRAM_fread(SUPERFX_RAM_ADDRESS, SUPERFX_RAM_SIZE, f) != SUPERFX_RAM_SIZE)
	{
		SuperFX_debug("SuperFX: GSU state truncated");
		return -1;
	}
	gsu_set_debug(&h.dbg);
	gsu_irq_line = h.irq_line;
	SuperFX_debug("SuperFX: GSU state loaded");
	return 0;
}

void SuperFX_line(void)
{
	SuperFX_exec();
	if (gsu_irq_line && GoIRQ_GSU())
		st_irqs++;

	if (++st_lines >= (SNES.NTSC ? 262u : 312u) * 60u)
	{
		static char msg[200];

		uint32 now = SuperFX_clock();

		gsu_sync();
		CPU_pack();
		snprintf(msg, sizeof(msg),
		         /* melonDS cuts debug lines at 120 characters: short, positions first */
		         "SuperFX: %lu ms (gsu %lu ms) 65816 %02X:%04X P=%03X GSU %02X:%04X SFR=%04X %lu starts %lu busy %lu irq %lu nobus",
		         (unsigned long)((now - st_clk0) / 33514),
		         (unsigned long)(st_gsu_clk / 33514), CPU.PB, CPU.PC, CPU.P,
		         GSU_io[GSU_IO_PBR], GSU_io[30] | (GSU_io[31] << 8),
		         GSU_io[GSU_IO_SFR] | (GSU_io[GSU_IO_SFR + 1] << 8),
		         (unsigned long)st_starts, (unsigned long)st_busy_lines,
		         (unsigned long)st_irqs, (unsigned long)st_nobus);
		SuperFX_debug(msg);
		st_lines = st_busy_lines = st_steps = st_starts = st_irqs = st_nobus = 0;
		BG3SplitCount = 0;
		st_gsu_clk = 0;
		st_clk0 = SuperFX_clock();
	}
}
