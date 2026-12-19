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

#ifndef AUTOTEST_H
#define AUTOTEST_H

#include "common.h"

/* Debug feature: remove this line to build without it. Without the
   0:/autotest.txt file it does nothing anyway. */
#define SNEMULDS_AUTOTEST 1

extern int         autotest_init(void);   /* reads 0:/autotest.txt         */
extern const char *autotest_rom(void);    /* ROM to load, or NULL          */
extern void        autotest_frame(void);  /* once per SNES frame (V-blank) */
extern uint32      autotest_keys(void);   /* SNES joypad bits to add       */
extern void        autotest_input(uint32 pad); /* real joypad: recording */
extern void        autotest_idle(void);   /* between two frames: states    */
extern void        autotest_log(const char *fmt, ...); /* debug trace */

/* Sprite recorder timing: note the scanline of OAM / OBJ tile writes. */
#ifdef SNEMULDS_AUTOTEST
extern int  autotest_rec_on;
extern void autotest_note_oam(void);
extern void autotest_note_spr(void);
#define AT_NOTE_OAM() do { if (autotest_rec_on) autotest_note_oam(); } while (0)
#define AT_NOTE_SPR() do { if (autotest_rec_on) autotest_note_spr(); } while (0)
#else
#define AT_NOTE_OAM() do { } while (0)
#define AT_NOTE_SPR() do { } while (0)
#endif

#endif
