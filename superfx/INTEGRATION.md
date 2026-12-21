# Wiring the GSU core into SNEmulDS

This note was written before the core was plugged in: it describes what had
to be done. The result is `arm9/source/superfx_glue.c` and `gsu_ds.c`.

## 1. What the core needs

```c
#include "gsu.h"

gsu_config c;
c.io       = image;        /* 0x300 bytes: $3000-$32FF as the SNES sees them */
c.rom      = rom;          /* whole ROM image, contiguous, no copier header  */
c.rom_size = rom_size;
c.ram      = gsu_ram;      /* cartridge RAM                                  */
c.ram_size = 0x10000;      /* power of two, 32 KiB .. 256 KiB                */
gsu_reset(&c);             /* 0, or -1 if the configuration is unusable      */
```

- **ROM must be fully in memory and contiguous.** The core keeps pointers
  to 32 KiB windows of it, so a GSU game cannot use the ROM paging that
  SNEmulDS falls back on in NTR mode. GSU ROMs are 2 MiB at most: TWL mode
  has room for all of them; whether the smaller ones can be kept whole in
  NTR mode has to be checked in `snemulds_memmap.c` — but see section 5
  before spending time on NTR mode.
- **RAM**: 32 KiB or 64 KiB on real cartridges. Allocating 64 KiB for every
  game is the simple choice. On cartridges with a battery this RAM *is* the
  save RAM, so it is what the SRAM save code has to write to the card.
- **Build**: `arm9/Makefile` compiles every `.c` of the directories listed
  in `DIRS_ARM9_SRC`. Either copy `gsu.c` / `gsu.h` to `arm9/source/`, or
  add `../superfx/` to `DIRS_ARM9_SRC` and `DIRS_ARM9_HEADER` in the top
  `Makefile` (the tests live in a sub-directory and are not picked up).
  The file builds without warnings for `armv5te` / ARM946E-S with
  `-Os -marm -Wall -Wextra -Werror` (checked with clang, not with the TGDS
  toolchain): about 7 KiB of code, 1 KiB of data.
- **Fast memory**: define `GSU_CODE` and `GSU_DATA` on the command line to
  place `gsu_run` and the core's state, for instance
  `-DGSU_CODE='__attribute__((section(".itcm")))'` and
  `-DGSU_DATA='__attribute__((section(".dtcm")))'`. The ITCM is 32 KiB in
  total: check what is left.

## 2. SNES-side memory map of a GSU cartridge

| SNES address | Content |
|---|---|
| `00-3F`, `80-BF` : `3000-32FF` | GSU registers (the image) |
| `00-3F`, `80-BF` : `6000-7FFF` | first 8 KiB of the GSU RAM |
| `00-3F`, `80-BF` : `8000-FFFF` | ROM, 32 KiB per bank |
| `40-5F`, `C0-DF` : `0000-FFFF` | the same ROM, 64 KiB per bank |
| `70-71` : `0000-FFFF` | GSU RAM |

In `snemulds_memmap.c` the registers fall in the 8 KiB block that is
already `MAP_PPU` (`2000-3FFF`), so the hook belongs in the PPU port
read/write functions — exactly where the disabled code sits in `core.c`.
`6000-7FFF` and banks `70-71` point straight at the RAM buffer (a normal
memory mapping, no handler needed).

While the GSU runs with RON set the SNES cannot read the ROM (it gets fixed
dummy values); no known reason to emulate that for a first version.

## 3. Glue

The `#if 0` blocks in `arm9/source/snes.c` and `core.c` are the DOS glue.
The same logic against the new API:

```c
static uint8 *GSU_io;      /* GSU_IO_SIZE bytes */
static uint8 *GSU_ram;     /* 64 KiB            */

void reset_SuperFX(void)
{
    gsu_config c;

    c.io = GSU_io;  c.rom = SNES.ROM;  c.rom_size = SNES.ROMSize;
    c.ram = GSU_ram;  c.ram_size = 0x10000;
    gsu_reset(&c);
    GSU_io[GSU_IO_VCR] = 4;     /* 1: first chip, 4: GSU2 */
}

/* Called once per scan line, and right after the SNES sets GO. */
void SuperFXExec(void)
{
    if (!(GSU_io[GSU_IO_SFR] & GSU_SFR_G))
        return;
    if ((GSU_io[GSU_IO_SCMR] & 0x18) != 0x18)   /* GSU owns neither bus */
        return;

    gsu_run((GSU_io[GSU_IO_CLSR] & 1) ? 1330 : 650);

    if (!(GSU_io[GSU_IO_SFR] & GSU_SFR_G) && (GSU_io[GSU_IO_SFR + 1] & 0x80))
    {
        /* STOP reached with interrupts enabled: raise the SNES IRQ
           (CPU.IRQState |= IRQ_GSU ..., as in the disabled code) */
    }
}

uint8 SuperFX_read(uint32 address)              /* 3000..32FF */
{
    uint8 b = GSU_io[address - 0x3000];

    if (address == 0x3031)
        GSU_io[0x31] = b & 0x7F;                /* reading SFR acknowledges the IRQ */
    return b;
}

void SuperFX_write(uint32 address, uint8 value) /* 3000..32FF */
{
    switch (address)
    {
    case 0x301F:                                /* R15 high byte: starts the GSU */
        GSU_io[0x1F] = value;
        GSU_io[GSU_IO_SFR] |= GSU_SFR_G;
        SuperFXExec();
        break;

    case 0x3030:
    {
        uint8 old = GSU_io[0x30];

        GSU_io[0x30] = value;
        if ((old ^ value) & GSU_SFR_G)
        {
            if (value & GSU_SFR_G) SuperFXExec();
            else                   gsu_cache_flush();   /* after the store */
        }
        break;
    }

    case 0x3034:                                /* PBR   */
    case 0x3036:                                /* ROMBR */
        GSU_io[address - 0x3000] = value & 0x7F;
        break;

    case 0x303B:                                /* VCR: read only */
        break;

    default:
        GSU_io[address - 0x3000] = value;
        if (address >= 0x3100)
            gsu_cache_write(address);
        break;
    }
}
```

650 and 1330 steps are roughly what the chip executes during one scan line
at 10.7 and 21.4 MHz. The result of a GSU program does not depend on that
number (the unit and golden tests cut sessions at arbitrary points), only
how soon the SNES sees it finish.

The image is only out of date while `gsu_run` executes, so the SNES side
can read and write it directly at any other time.

### Save states

The complete state is: the image (0x300 bytes), the GSU RAM, and the
`gsu_debug` structure. Save with `gsu_get_debug`; to load, call
`gsu_reset`, copy the image and the RAM back, then `gsu_set_debug`.

## 4. Game detection

`CFG.SuperFX` exists but is never set. As commonly documented, the
cartridge type byte of the header (`$FFD6`, i.e. offset `$7FD6` of a LoROM
image) is `$13`, `$14`, `$15` or `$1A` for GSU cartridges, and all of them
are LoROM. Worth checking against the actual ROMs when wiring this.

## 5. CPU budget — the real obstacle

Not measured on a DS; orders of magnitude only.

- Demand: a GSU that never idles executes about 650 × 262 × 60 ≈ 10 million
  steps per second at 10.7 MHz, twice that at 21.4 MHz.
- Supply: on an x86-64 host this C core runs about 500 million steps per
  second, a handful of cycles per step on a wide out-of-order CPU. On the
  ARM946E-S expect several times more cycles per step — a few tens. Ten
  million steps per second would then cost several hundred MHz, against
  67 MHz (NTR) or 134 MHz (TWL), with the 65816 core already using almost
  all of the NTR budget.

So no interpreter, C or assembly, runs a busy GSU at full rate on this
hardware. What can work is giving the GSU fewer steps per scan line than
the real chip gets: games poll for the end of the GSU program (or wait for
its interrupt) before showing a frame, so a slower GSU lowers the 3D frame
rate rather than breaking the game. The number of steps per line becomes a
speed/smoothness setting. That, an ARM assembly version of `gsu_run`, and
TWL mode are the three levers; the C core is the reference the assembly
version will be tested against (same unit and golden tests, run under an
ARM user-mode emulator on the PC).

## 6. Check-list

1. Add the two files to the ARM9 build.
2. Allocate the image and the RAM; call `reset_SuperFX` from `reset_SNES`
   when `CFG.SuperFX` is set; set `CFG.SuperFX` from the header.
3. Map `6000-7FFF` and banks `70-71` to the GSU RAM; load the ROM without
   paging.
4. Route `3000-32FF` to `SuperFX_read` / `SuperFX_write`.
5. Call `SuperFXExec` once per scan line; raise the IRQ.
6. Save the GSU RAM as SRAM; add the GSU state to snapshots.
7. First ROM to try: a 1 MiB GSU-1 game, in TWL mode.
