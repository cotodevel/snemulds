/***********************************************************/
/* This source is part of SNEmulDS                         */
/* ------------------------------------------------------- */
/* Scripted test runs: ROM autoload and joypad playback.   */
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
 * When 0:/autotest.txt exists, SNEmulDS loads the ROM it names and plays
 * back the joypad input it lists, frame by frame. Without the file nothing
 * changes. Used to run tests in an emulator without sending it keys.
 *
 *   # comment
 *   rom 0:/snes/YISLAND.SMC
 *   load 1              start from save state 1 (file YISLAND.sm1, next
 *                       to the ROM), loaded after 180 boot frames;
 *                       frames then count from the state
 *   600 START 10        at SNES frame 600, hold START for 10 frames
 *   900 A+RIGHT 30      several buttons with '+'
 *   1200 shot title     print "AUTOTEST shot title frame 1200" on the
 *                       no$gba debug output (the host takes a screenshot)
 *   1300 save 2         write save state 2
 *   1400 keys 0180      from frame 1400 the joypad is exactly 0180 (hex,
 *                       SNES bits: here A+RIGHT) until the next "keys"
 *                       line: replay of a recorded session
 *   reboots 40 130      reset the game every 130 frames, 40 times, each time
 *                       after a slightly longer wait: finds boots that hang
 *                       depending on the timing (ticket T014). A boot with
 *                       an empty VRAM gets three times longer. Prints
 *                       "REBOOT <n> frame <f> vram <sum> ..." before each
 *                       reset and
 *                       "AUTOTEST end" after the last one
 *   1500 end            print "AUTOTEST end" (the host stops the run)
 *
 * Recording: during any scripted run, each change of the real joypad is
 * printed as "INPUT <frame> <hex>" (tools/rec2script.py turns a log into a
 * replay script), and every 60 frames "HASH <frame> <wram> <vram>" gives
 * checksums of the SNES WRAM and VRAM, to find where a replay diverges.
 * A replay without shots matches the recorded session exactly (from a
 * save state, same build). A shot holds the 65816 for 3 DS seconds while
 * the SPC (ARM7) only pauses on a FIFO command: the replay stays close but
 * is not exact after the first shot.
 *
 * Frames are counted at each V-blank of the emulated SNES (update_joypads).
 * Events must be sorted by frame. Save states are read and written between
 * two frames (autotest_idle, from the main loop), like the GUI does.
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>

#include "typedefsTGDS.h"
#include "dsregs.h"
#include "common.h"
#include "snes.h"
#include "apu.h"
#include "ipcfifoTGDSUser.h"
#include "gfx.h"
#include "cfg.h"
#include "opcodes.h"
#include "ppu.h"
#include "core.h"
#include "snapshot.h"
#include "autotest.h"
#include "xmem.h"

#define AUTOTEST_MAX_EVENTS 128

enum { EV_KEYS, EV_SHOT, EV_SAVE, EV_END, EV_FREEZE };

typedef struct
{
	uint32 frame;
	uint8  type;
	uint8  slot;        /* EV_SAVE */
	uint32 duration;    /* EV_KEYS, in frames */
	uint32 keys;        /* EV_KEYS, SNES joypad bits */
	char   name[24];    /* EV_SHOT */
} autotest_event;

static autotest_event events[AUTOTEST_MAX_EVENTS];
static int    nb_events;
/* "keys" lines of a replay are read from the script while the game runs,
   not stored: a replay has thousands of them, and the heap and the static
   data must not grow, the ROM of most games is loaded at a fixed address
   ~500 KB after their end (ticket T002). */
static FILE  *pad_file;
static uint32 pad_frame, pad_keys;    /* next "keys" line */
static int    pad_ok;

static void pad_fetch(void)
{
	static char line[80];
	unsigned long n, d;

	pad_ok = 0;
	while (pad_file && fgets(line, sizeof(line), pad_file))
		if (sscanf(line, "%lu keys %lx", &n, &d) == 2)
		{
			pad_frame = n;
			pad_keys = d & 0xFFF0;
			pad_ok = 1;
			return;
		}
	if (pad_file)
		fclose(pad_file);
	pad_file = NULL;
}
static int    next_event;
static int    active;
static char   rom_path[256];
static int    load_slot = -1;     /* state to load after the game boot */
#define LOAD_AFTER_FRAMES 180
static int    save_slot = -1;     /* state to write at the next idle point */
static uint32 frame;
static uint32 held_keys, held_until;
static int    reboots, reboot_frames, reboot_count;

/*
 * Sprite flight recorder ("record" in the script). At each frame, a ring of
 * REC_SLOTS slots in unused TWL EWRAM gets the SNES sprite state (OAM, the
 * two OBJ name tables) and the DS one (OAM, OBJ tiles). DS L+R held
 * together freezes the emulation, so the last frames can be read with gdb
 * (tools/gdb_rec.gdb). Debug only: TWL mode, nothing else uses that RAM.
 */
#define REC_BASE   ((uint8 *)0x02D40000)
#define REC_SLOTS  32
#define REC_SIZE   0xC800
/* slot layout */
#define REC_HDR    0x0000   /* 16 words, see autotest_record() */
#define REC_SOAM   0x0040   /* 544 bytes: GFX.spr_info + spr_info_ext */
#define REC_SVRAM  0x0300   /* 16 KB: name table 1, then name table 2 */
#define REC_DOAM   0x4300   /* 1 KB */
#define REC_DOBJ   0x4700   /* 32 KB */
int           autotest_rec_on;
static uint32 rec_count;
/* write timing since the last record, as scanlines after the NMI line:
   (V_Count - 225) mod 312; 0..86 = PAL V-blank, draw_screen() at 86 */
static uint32 at_oam_min = ~0u, at_oam_max, at_oam_n;
static uint32 at_spr_min = ~0u, at_spr_max, at_spr_n;

static uint32 at_line(void)
{
	return (SNES.V_Count + 312 - 225) % 312;
}

void autotest_note_oam(void)
{
	uint32 k = at_line();
	if (k < at_oam_min) at_oam_min = k;
	if (k > at_oam_max) at_oam_max = k;
	at_oam_n++;
}

void autotest_note_spr(void)
{
	uint32 k = at_line();
	if (k < at_spr_min) at_spr_min = k;
	if (k > at_spr_max) at_spr_max = k;
	at_spr_n++;
}

static const struct { const char *name; uint32 bit; } key_names[] =
{
	{ "B", 0x8000 }, { "Y", 0x4000 }, { "SELECT", 0x2000 }, { "START", 0x1000 },
	{ "UP", 0x0800 }, { "DOWN", 0x0400 }, { "LEFT", 0x0200 }, { "RIGHT", 0x0100 },
	{ "A", 0x0080 }, { "X", 0x0040 }, { "L", 0x0020 }, { "R", 0x0010 },
};

static uint32 rom_sum(void);

static void autotest_print(const char *text)
{
	/* no$gba "String Out (with parameters, plus linefeed)"; melonDS prints
	   it on stdout. Nothing is mapped at that address on hardware. The text
	   must not be on the stack (DTCM): melonDS cannot read it there. */
	*(volatile uint32 *)0x04FFFA18 = (uint32)text;
}

/* Debug trace for other modules (formatted into a static buffer). */
void autotest_log(const char *fmt, ...)
{
	static char buf[200];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	autotest_print(buf);
}

static uint32 parse_keys(char *s)
{
	uint32 bits = 0;
	char *tok = strtok(s, "+");

	while (tok)
	{
		unsigned i;

		for (i = 0; i < sizeof(key_names) / sizeof(key_names[0]); i++)
			if (!strcmp(tok, key_names[i].name))
				bits |= key_names[i].bit;
		tok = strtok(NULL, "+");
	}
	return bits;
}

static int add_event(uint32 f, int type)
{
	if (nb_events >= AUTOTEST_MAX_EVENTS)
		return 0;
	memset(&events[nb_events], 0, sizeof(autotest_event));
	events[nb_events].frame = f;
	events[nb_events].type = type;
	return 1;
}

int autotest_init(void)
{
	FILE *f = fopen("0:/autotest.txt", "r");
	char line[300];

	active = 0;
	nb_events = next_event = 0;
	frame = held_keys = held_until = 0;
	load_slot = save_slot = -1;
	reboots = reboot_count = 0;
	autotest_rec_on = 0;
	rec_count = 0;
	rom_path[0] = 0;
	if (f == NULL)
		return 0;

	while (fgets(line, sizeof(line), f))
	{
		char a[260], b[64];
		unsigned long n, d;

		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '#' || line[0] == 0)
			continue;
		if (sscanf(line, "rom %259s", a) == 1)
		{
			strcpy(rom_path, a);
			continue;
		}
		if (sscanf(line, "load %lu", &n) == 1)
		{
			load_slot = (int)n;
			continue;
		}
		if (sscanf(line, "reboots %lu %lu", &n, &d) == 2)
		{
			reboots = (int)n;
			reboot_frames = (int)d;
			continue;
		}
		if (!strcmp(line, "record"))
		{
			autotest_rec_on = 1;
			continue;
		}
		if (sscanf(line, "%lu keys %lx", &n, &d) == 2)
			continue;   /* read during the run, see pad_fetch() */
		if (sscanf(line, "%lu shot %23s", &n, b) == 2)
		{
			if (!add_event(n, EV_SHOT))
				continue;
			strcpy(events[nb_events++].name, b);
		}
		else if (sscanf(line, "%lu save %lu", &n, &d) == 2)
		{
			if (!add_event(n, EV_SAVE))
				continue;
			events[nb_events++].slot = (uint8)d;
		}
		else if (sscanf(line, "%lu %63s", &n, b) == 2 && !strcmp(b, "freeze"))
		{
			if (add_event(n, EV_FREEZE))
				nb_events++;
		}
		else if (sscanf(line, "%lu %63s", &n, b) == 2 && !strcmp(b, "end"))
		{
			if (add_event(n, EV_END))
				nb_events++;
		}
		else if (sscanf(line, "%lu %63s %lu", &n, b, &d) == 3)
		{
			if (!add_event(n, EV_KEYS))
				continue;
			events[nb_events].duration = d;
			events[nb_events++].keys = parse_keys(b);
		}
	}
	fclose(f);
	if (pad_file)
		fclose(pad_file);
	pad_file = fopen("0:/autotest.txt", "r");
	pad_fetch();
	active = 1;
	autotest_print("AUTOTEST start");
	return 1;
}

const char *autotest_rom(void)
{
	return (active && rom_path[0]) ? rom_path : NULL;
}

static void rec_copy_vram(uint8 *dst, uint32 addr)
{
	/* 8 KB of SNES VRAM, wrapping at 64 KB */
	uint32 first = 0x10000 - (addr & 0xFFFF);

	addr &= 0xFFFF;
	if (first >= 0x2000)
		memcpy(dst, SNESC.VRAM + addr, 0x2000);
	else
	{
		memcpy(dst, SNESC.VRAM + addr, first);
		memcpy(dst + first, SNESC.VRAM, 0x2000 - first);
	}
}

static int freeze_now;

static void autotest_record(void)
{
	static char msg[64];
	uint8  *s = REC_BASE + (rec_count % REC_SLOTS) * REC_SIZE;
	uint32 *h = (uint32 *)(s + REC_HDR);

	h[0] = 0x31434552;          /* "REC1" */
	h[1] = frame;
	h[2] = rec_count;
	h[3] = PPU_PORT[0x01];
	h[4] = GFX.spr_addr_base;
	h[5] = GFX.spr_addr_select;
	h[6] = GFX.spr_bank;
	h[7] = (uint32)(sint32)GFX.HighestSprite;
	h[8] = GFX.Sprites_table_dirty;
	h[9] = SNES.V_Count;
	h[10] = GFX.YScroll;
	h[11] = at_oam_min;
	h[12] = at_oam_max;
	h[13] = at_oam_n;
	h[14] = at_spr_min | (at_spr_max << 16);
	h[15] = at_spr_n;
	at_oam_min = at_spr_min = ~0u;
	at_oam_max = at_oam_n = at_spr_max = at_spr_n = 0;
	memcpy(s + REC_SOAM, GFX.spr_info, 512);
	memcpy(s + REC_SOAM + 512, GFX.spr_info_ext, 32);
	rec_copy_vram(s + REC_SVRAM, GFX.spr_addr_base);
	rec_copy_vram(s + REC_SVRAM + 0x2000, GFX.spr_addr_base + GFX.spr_addr_select + 0x2000);
	memcpy(s + REC_DOAM, (void *)0x07000000, 1024);
	memcpy(s + REC_DOBJ, (void *)0x06400000, 0x8000);
	rec_count++;

	if ((keysHeld() & (KEY_L | KEY_R)) == (KEY_L | KEY_R) || freeze_now)
	{
		snprintf(msg, sizeof(msg), "AUTOTEST freeze frame %lu count %lu",
		         (unsigned long)frame, (unsigned long)rec_count);
		autotest_print(msg);
		for (;;)
			;   /* stay here: attach gdb */
	}
}

/* melonDS's stdout is buffered: push the last lines out with padding. */
static void log_flush(void)
{
	static char pad[128];
	int i;

	memset(pad, '.', 100);
	pad[100] = 0;
	for (i = 0; i < 48; i++)
		autotest_print(pad);
}

/* The shot line reaches the host late, and the game ran on meanwhile:
   flush the log, then hold the emulation still for 3 DS seconds (the
   screens keep the last frame) so the host screenshot shows the requested
   frame. The SPC (ARM7) is paused too: running alone for 3 seconds it
   would get ahead of the 65816 and a replay would no longer match the
   recorded session. */
static void shot_hold(void)
{
	volatile uint16 *vcount = (volatile uint16 *)0x04000006;
	int i;

	log_flush();
	if (CFG.Sound_output)
		APU_pause();
	for (i = 0; i < 180; i++)
	{
		while (*vcount != 192) ;
		while (*vcount == 192) ;
	}
	if (CFG.Sound_output)
		APU_pause();
}

void autotest_frame(void)
{
	static char msg[64];

	if (!active)
		return;
	frame++;
	if (frame % 60 == 0)
		autotest_log("APU pc %04lX snes>spc %02X %02X %02X %02X spc>snes %02X %02X %02X %02X q %d",
		             (unsigned long)(SNEMULDS_IPC->APU_PROGRAM_COUNTER & 0xFFFF),
		             SNEMULDS_IPC->PORT_SNES_TO_SPC[0], SNEMULDS_IPC->PORT_SNES_TO_SPC[1],
		             SNEMULDS_IPC->PORT_SNES_TO_SPC[2], SNEMULDS_IPC->PORT_SNES_TO_SPC[3],
		             SNEMULDS_IPC->PORT_SPC_TO_SNES[0], SNEMULDS_IPC->PORT_SPC_TO_SNES[1],
		             SNEMULDS_IPC->PORT_SPC_TO_SNES[2], SNEMULDS_IPC->PORT_SPC_TO_SNES[3],
		             SNESC.RAM[0x57]);
	{
		/* Watch WRAM $0071: in a normal level only cutscene code writes it;
		   non-zero blocks message boxes (ticket T011). */
		static uint32 last71;
		uint32 v = SNESC.RAM[0x71] | (SNESC.RAM[0x72] << 8);
		if (v != last71)
		{
			uint8 *r = SNESC.RAM;
			/* melonDS cuts debug lines at 120 characters: two lines */
			autotest_log("WATCH $0071 %04lX -> %04lX frame %lu PC %02X:%04X D=%04X",
			             (unsigned long)last71, (unsigned long)v, (unsigned long)frame,
			             CPU.PB, CPU.PC, CPU.D);
			autotest_log("WATCH 68: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
			             r[0x68], r[0x69], r[0x6A], r[0x6B], r[0x6C], r[0x6D], r[0x6E], r[0x6F],
			             r[0x70], r[0x71], r[0x72], r[0x73], r[0x74], r[0x75], r[0x76], r[0x77]);
			last71 = v;
		}
	}
	/* A scripted load waits for the game boot (see autotest_idle()):
	   script frames count from the load. */
	if (load_slot >= 0)
		return;
	if (autotest_rec_on)
		autotest_record();
	while (next_event < nb_events && events[next_event].frame <= frame)
	{
		autotest_event *e = &events[next_event++];

		switch (e->type)
		{
		case EV_END:
			autotest_print("AUTOTEST end");
			log_flush();
			break;
		case EV_SHOT:
			snprintf(msg, sizeof(msg), "AUTOTEST shot %s frame %lu", e->name, (unsigned long)frame);
			autotest_print(msg);
			shot_hold();
			break;
		case EV_SAVE:
			save_slot = e->slot;
			break;
		case EV_FREEZE:
			freeze_now = 1;   /* at the next record */
			break;
		default:
			held_keys = e->keys;
			held_until = frame + e->duration;
			break;
		}
	}
	if (held_keys && frame >= held_until)
		held_keys = 0;
	while (pad_ok && pad_frame <= frame)
	{
		held_keys = pad_keys;
		held_until = 0xFFFFFFFF;
		pad_fetch();
	}
}

uint32 autotest_keys(void)
{
	return active ? held_keys : 0;
}

static uint32 sum_words(const uint32 *p, uint32 n)
{
	uint32 s = 0;

	while (n--)
		s = (s << 1 | s >> 31) ^ *p++;
	return s;
}

/* Called with the joypad the game gets (real keys + scripted ones), after
   autotest_frame(): logs input changes and checksums (see the top of the
   file). A replay prints the same INPUT lines as the recorded session, so
   the ARM9 does the same work in both and the SPC (ARM7, real time) stays
   in step. */
void autotest_input(uint32 pad)
{
	static uint32 last_pad;

	if (!active || load_slot >= 0)
		return;
	pad &= 0xFFF0;
	if (pad != last_pad)
	{
		autotest_log("INPUT %lu %04lX", (unsigned long)frame, (unsigned long)pad);
		last_pad = pad;
	}
	if (frame == 1)
	{
		extern unsigned char *xmem_blocks;
		extern unsigned int XMEM_BLOCKCOUNT;
		extern unsigned short XMEM_BLOCKSIZE;
		extern u32 __vma_stub_end__;
		autotest_log("BOOT xmem blocks %08lX count %lu size %lu total %lu stub_end %08lX",
		             (unsigned long)(uint32)xmem_blocks, (unsigned long)XMEM_BLOCKCOUNT,
		             (unsigned long)XMEM_BLOCKSIZE, (unsigned long)XMEMTOTALSIZE,
		             (unsigned long)(uint32)&__vma_stub_end__);
	}
	if (frame == 1 || frame == 60)
	{
		/* ticket T002: where the heap ends against the ROM */
		void *probe = malloc(16);
		autotest_log("BOOT frame %lu rom %08lX heap %08lX sum %08lX pc %02X:%04X xmem free %lu",
		             (unsigned long)frame, (unsigned long)(uint32)SNESC.ROM,
		             (unsigned long)(uint32)probe, (unsigned long)rom_sum(), CPU.PB, CPU.PC,
		             (unsigned long)XMEM_FreeMem());
		free(probe);
	}
	if (frame % 60 == 0)
		autotest_log("HASH %lu %08lX %08lX", (unsigned long)frame,
		             (unsigned long)sum_words((const uint32 *)SNESC.RAM, 0x20000 / 4),
		             (unsigned long)sum_words((const uint32 *)SNESC.VRAM, 0x10000 / 4));
}

/* Snapshot file name, as the GUI builds it: the ROM name with ".sml",
   whose last character read/write_snapshot replace by the slot number. */
static void state_file(char *out)
{
	char *dot;

	strcpy(out, CFG.ROMFile);
	dot = strrchr(out, '.');
	if (dot)
		strcpy(dot, ".sml");
	else
		strcat(out, ".sml");
}

/* Debug: checksum of the first 256 KB of the ROM image, to catch heap
   allocations that overlap it (ticket T002). */
static uint32 rom_sum(void)
{
	const uint32 *p = (const uint32 *)SNESC.ROM;
	uint32 s = 0, i;

	for (i = 0; i < 0x40000 / 4; i++)
		s = (s << 1 | s >> 31) ^ p[i];
	return s;
}

void autotest_idle(void)
{
	static char file[300];
	static char msg[64];

	if (!active)
		return;
	/* Load only after the game has sent its sound driver to the SPC (it
	   does it in its first frames, ~60 for Yoshi's Island): the SPC state
	   is not part of a save state (the ARM7 SaveSpc/LoadSpc commands are
	   disabled), a load at power-on leaves the SPC in its boot ROM and the
	   game never gets the sound echo it waits for (ticket T011). */
	if (load_slot >= 0 && frame >= LOAD_AFTER_FRAMES)
	{
		int ok;

		state_file(file);
		ok = read_snapshot(file, (uchar)load_slot);
		if (ok)
		{
			CPU_unpack();
			SNES_update();
			PPU_update();
		}
		/* read_snapshot() stops the SPC (SPCDISABLE) and the ARM7 LOADSPC
		   command does not start it again. The GUI load path does it with
		   APU_pause() (it paused the APU when the menu opened). Here the APU
		   was running: pause + unpause clears SPC_disable and restarts the
		   sound. Without it the game never gets the sound ID echo on $2143,
		   its sound queue ($0059) overflows over $0060-$0077 (ticket T011). */
		if (CFG.Sound_output)
		{
			APU_pause();
			APU_pause();
		}
		snprintf(msg, sizeof(msg), "AUTOTEST load %d %s", load_slot, ok ? "ok" : "FAILED");
		autotest_print(msg);
		load_slot = -1;
		frame = 0;
	}
	/* VRAM still empty: late or stuck? Three times longer to tell. */
	if (reboots && frame >= (uint32)reboot_frames &&
	    (frame >= 3 * (uint32)reboot_frames || sum_words((const uint32 *)SNESC.VRAM, 0x10000 / 4) != 0))
	{
		autotest_log("REBOOT %d frame %lu vram %08lX pc %04lX snes>spc %08lX spc>snes %08lX", reboot_count,
		             (unsigned long)frame,
		             (unsigned long)sum_words((const uint32 *)SNESC.VRAM, 0x10000 / 4),
		             (unsigned long)(SNEMULDS_IPC->APU_PROGRAM_COUNTER & 0xFFFF),
		             (unsigned long)*(uint32 *)SNEMULDS_IPC->PORT_SNES_TO_SPC,
		             (unsigned long)*(uint32 *)SNEMULDS_IPC->PORT_SPC_TO_SNES);
		frame = 0;
		if (++reboot_count >= reboots)
		{
			reboots = 0;
			autotest_print("AUTOTEST end");
			log_flush();
			return;
		}
		swiDelay(reboot_count * 211);	/* the ARM7 runs the SPC every ~60 us */
		reset_SNES();	/* as the GUI does */
		loadSRAM();
	}
	if (save_slot >= 0)
	{
		int ok;
		static char dbg[160];
		uint32 sum0, sum1;
		void *probe;

		state_file(file);
		CPU_pack();
		sum0 = rom_sum();
		ok = write_snapshot(file, (uint8)save_slot, "autotest");
		sum1 = rom_sum();
		probe = malloc(4096);
		snprintf(dbg, sizeof(dbg), "AUTOTEST rom %08lX sum %08lX -> %08lX, malloc(4096)=%08lX",
		         (unsigned long)(uint32)SNESC.ROM, (unsigned long)sum0,
		         (unsigned long)sum1, (unsigned long)(uint32)probe);
		free(probe);
		autotest_print(dbg);
		snprintf(msg, sizeof(msg), "AUTOTEST save %d frame %lu %s", save_slot,
		         (unsigned long)frame, ok ? "ok" : "FAILED");
		autotest_print(msg);
		save_slot = -1;
	}
}
