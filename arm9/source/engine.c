/***********************************************************/
/* This source is part of SNEmulDS                         */
/* ------------------------------------------------------- */
/* (c) 1997-1999, 2006-2007 archeide, All rights reserved. */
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

#include "typedefsTGDS.h"
#include "dsregs.h"
#include "dsregs_asm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef WIN32
#include <allegro.h>
#endif

#include "dsregs.h"
#include "typedefsTGDS.h"
#include "opcodes.h"
#include "common.h"
#include "fs.h"
#include "snes.h"
#include "gfx.h"
#include "apu.h"
#include "cfg.h"
#include "superfx_glue.h"
#include "nwram.h"
#include "special_mpu_settings.h"
#include "core.h"
#include "engine.h"
#include "apu.h"
#include "ppu.h"
#include "main.h"
#include "conf.h"
#include "fs.h"
#include "snemulds_memmap.h"
#include "guiTGDS.h"
#include "opcodes.h"
#include "ipcfifoTGDSUser.h"
#include "nds_cp15_misc.h"
#include "fatfslayerTGDS.h"
#include "about.h"
#include "utilsTGDS.h"
#include "clockTGDS.h"
#include "c4.h"

//struct s_snes SNES;
//struct s_cfg CFG;

void writeSRAM(int offset, uint8* src, int size) {
        WAIT_CR &= ~0x0880;
        uint8* dest = DS_SRAM+offset;
        while (size--)
        {
                *dest++ = *src++; 
        }
        WAIT_CR |= 0x0880;
}

void readSRAM(int offset, uint8* dest, int size) {
        WAIT_CR &= ~0x0880;
        uint8* src = DS_SRAM+offset;
        while (size--)
        {
                *dest++ = *src++;
        }
        WAIT_CR |= 0x0880;
} 


int loadSRAM()
{
  char sramFile[100];
  	
  if (SNESC.SRAMMask > 0)
    {
    	strcpy(sramFile, CFG.ROMFile);
		strcpy(strrchr(sramFile, '.'), ".SRM");
    	FS_loadFileFatFS(sramFile, (char*)SNESC.SRAM, SNESC.SRAMMask+1);
    }	
	return 0;    
}


int saveSRAM()
{
	char sramFile[100];

	if (SNESC.SRAMMask > 0)
	{
		strcpy(sramFile, CFG.ROMFile);
		strcpy(strrchr(sramFile, '.'), ".SRM");		
		FS_saveFileFatFS(sramFile, (char*)SNESC.SRAM, SNESC.SRAMMask+1,false);	//force_file_creation == false here (we could destroy or corrupt saves..)
	}
	return 0;
}

unsigned char interrupted;
extern long Cycles;

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
bool	changeROM(char *ROM, int size){
  CFG.frame_rate = 1;
  CFG.CX4 = CFG.DSP1 = CFG.SuperFX = 0;
  CFG.InterleavedROM = CFG.InterleavedROM2 = 0;
  CFG.MouseXAddr = CFG.MouseYAddr = CFG.MouseMode = 0;
  CFG.SoundPortSync = 0;
  
  CFG.TilePriorityBG = -1; CFG.Debug2 = 0;
  
  CFG.SpritePr[0] = 3;
  CFG.SpritePr[1] = 2;
  CFG.SpritePr[2] = 1;
  CFG.SpritePr[3] = 1;
  
  #ifdef IN_EMULATOR
  CFG.Sound_output = 0;
  #endif

	// Write SRAM
  load_ROM(ROM, size);
  int i = 20;
  while (i >= 0 && SNES.ROM_info.title[i] == ' '){
    SNES.ROM_info.title[i--] = '\0';
  }
  
  //if the same pattern repeats, treat it as not snes file
  bool validSnesFile = false; //if debugging, set this to true
  i = 0;
  int romfilenameSize = strlen(SNES.ROM_info.title);
  while(i < romfilenameSize){
    if(SNES.ROM_info.title[(romfilenameSize-1) - i] != SNES.ROM_info.title[i]){
      validSnesFile = true;
    }
    i++;
  }
  /*
  if(validSnesFile == true){
    GUI_printf("VALID: %s", SNES.ROM_info.title);
  }
  else{
    GUI_printf("INVALID: %s", SNES.ROM_info.title);
  }
  while(1==1){}
  */
  if( (validSnesFile == true)){
    
    SNES.ROM_info.title[20] = '\0';
    GUI_showROMInfos(size);
    reset_SNES();	
    // Clear screen
    // Read SRAM
    loadSRAM();	
	  //Apply topScreen / bottomScreen setting
	  if(CFG.TopScreenEmu == 0){
		  //SnemulDSLCDSwap();
	  }
    return validSnesFile;
  }
  return false;
}

static bool firstTimeInit = true;

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif
#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
int initSNESEmpty(bool * firstTime, u32 inApuCacheSamples, bool inApuCacheSamplesTWLMode, u32 * inSavedROMForAPUCache){
	//First of all: ARM7 APU Core
	struct sIPCSharedTGDS * TGDSIPC = getsIPCSharedTGDS();
	uint32 * fifomsg = (uint32 *)&TGDSIPC->fifoMesaggingQueue[0];
	setValueSafe(&fifomsg[10], (uint32)SNEMULDS_SETUP_ARM7);
	setValueSafe(&fifomsg[11], (uint32)inApuCacheSamples);
	setValueSafe(&fifomsg[12], (uint32)inApuCacheSamplesTWLMode);
	setValueSafe(&fifomsg[13], (uint32)inSavedROMForAPUCache);
	SendFIFOWords(SNEMULDS_SETUP_ARM7, 0xFF);
	while((u32)getValueSafe(&fifomsg[10]) != (u32)0){
		swiDelay(1);
	}
	
	CFG.BG3Squish = 0;
	CFG.WaitVBlank = 0;
	CFG.YScroll = 0;
	CFG.Scaled = 0;
	CFG.LayersConf = 0;

	CFG.frame_rate = 1;
	CFG.DSP1 = CFG.SuperFX = 0;
	CFG.InterleavedROM = CFG.InterleavedROM2 = 0;
	CFG.Sound_output = 1;
	CFG.FastDMA = 1;
	CFG.Transparency = 1;
	if(firstTimeInit == true){
		/* The ARM7 has just opened the NWRAM of the DSi (SNEMULDS_SETUP_ARM7): the
		   memory protection again, with the NWRAM in the data cache if it answers. */
		if (__dsimode == true)
		{
			uint32 ime = REG_IME;

			REG_IME = 0;
			enterMPUConfig();
			setSnemulDSSpecial0xFFFF0000MPUSettings();
			leaveMPUConfig();
			REG_IME = ime;
		}
		memset(&SNES, 0, sizeof(SNES));
		memset(&SNESC, 0, sizeof(SNESC));
		/* allocate memory */
		SNESC.RAM = NWRAM_on ? NWRAM_SNES_RAM : (uchar *)SNES_RAM_ADDRESS;
		SNESC.VRAM = (uchar *)TGDSARM9Malloc(0x010000);
		SNESC.BSRAM = (uchar *)SNES_SRAM_ADDRESS;
		SNESC.C4RAM = (uchar *)CX4_RAM_ADDRESS;
		firstTimeInit = false;
	}
	init_GFX();
	GFX.Graph_enabled = 1;
	return 0;
}

/* The drawing takes up to 10 ms, during which the 65816 stands still. If it was
   talking with the SPC, the SPC has to wait as well: it would go on and replace
   an answer that the game has not read yet (Ultima VI). */
static __attribute__((noinline)) void draw_frame(void)
{
	if (APU_port_lines)
		SNEMULDS_IPC->APU_HOLD = 1;
	draw_screen();
	SNEMULDS_IPC->APU_HOLD = 0;
}

/* SuperFXFrameSkip = N (snemul.cfg): after a drawn SNES frame, the next N are
   not drawn at all, neither their lines nor the screen. A Star Fox 3D picture
   takes 3 SNES frames: it goes to VRAM in two DMAs of 10.5 KB on two frames,
   the third one has none. The drawing is put off while a frame has sent a lot
   to VRAM, so that a picture is never shown half sent: with N = 2 the drawn
   frame settles on the one without a DMA, and every picture is shown.
   That holds while a picture takes 3 frames. A game that shows each new
   picture by changing a BG tile base (Star Fox: $210B, from one place of
   VRAM to the other) is drawn on its terms instead: the frame after the
   change only, the first to show the new picture whole. Each picture is
   shown once, however many frames it took: with a fixed step, pictures of
   4 frames were shown 1 or 2 steps long, a jerky motion when the game
   slowed down. Back to the fixed step when no change came for 8 frames. */
IN_DTCM static int	FrameLines = 1;		/* the lines of this frame are drawn */

/* HDMA on a frame that is not drawn: left out when every channel writes a
   register that only sets the picture of the line (brightness, scrolls, window
   edges; Star Fox: $2100, $210F, $2126, $2127, a new value at every line).
   Other registers have effects that last (BG mode, tile and map bases:
   Yoshi's Island title), their HDMA always runs. */
IN_DTCM static int	HdmaRuns = 1;

static int hdma_display_only(void)
{
	static const uint8 span[8] = { 0, 1, 0, 1, 3, 1, 0, 1 };
	int	i, r, sel = DMA_PORT[0x0C];

	for (i = 0; i < 8; i++)
		if (sel & (1 << i))
		{
			int first = DMA_PORT[0x101+i*0x10];
			int last = first + span[DMA_PORT[0x100+i*0x10]&7];

			for (r = first; r <= last; r++)
				if (!(r == 0x00 || (r >= 0x0D && r <= 0x14) || (r >= 0x26 && r <= 0x29)))
					return 0;
		}
	return 1;
}

/* At the end of a frame, and when $420C changes the channels. */
void HDMA_frame_check(void)
{
	HdmaRuns = FrameLines || !hdma_display_only();
}
static int	FrameSkipLeft;	/* frames still not drawn */
static int	FrameDelays;	/* drawing put off since the last one */
IN_DTCM static uint32	FlipsSeen;		/* PPU_flips at the end of the last frame */
IN_DTCM static int	FlipAge = 255;	/* frames since the last change of a tile base */

/* Pace of the emulation: the delay of the game on the real time, counted in
   1/5 of a DS frame (1/60 s). A SNES frame is worth 5, or 6 for a PAL game
   (1/50 s). Above 0 the game is late, under 0 it is ahead: frame_wait() then
   waits for the DS frames it is ahead of. A delay of more than 4 DS frames is
   forgotten (slow scene, menu, state load).
   SuperFXFrameSkip = 4: frames are skipped as with 2, but only while the game
   is late. Skipping starts 2 DS frames late and ends once the delay is made
   up. A game that changes a tile base for each picture is drawn after each
   change even when not late: the frames between two changes may show a picture
   half sent. */
static int	PaceDelay, PaceLast;

static __attribute__((noinline)) int frame_late(void)
{
	static int	late;
	int	ds = GFX.DSFrame - PaceLast;

	if (ds < 0)		/* the counter restarts when a ROM is loaded */
		ds = 0;
	PaceDelay += ds * 5 - (SNES.NTSC ? 5 : 6);
	PaceLast = GFX.DSFrame;
	if (PaceDelay <= 0)
		late = 0;
	else if (PaceDelay >= 2 * 5)
		late = 1;
	if (PaceDelay > 4 * 5)
		PaceDelay = 4 * 5;
	if (PaceDelay < -6)
		PaceDelay = -6;
	return late;
}

/* Speed limit, at the end of each SNES frame: a game that is ahead of the real
   time waits for the next DS frame, so that it never runs above 60 frames per
   second (50 for a PAL game: 5 SNES frames in 6 DS frames). Nothing limited
   the speed with "Vblank disabled" and "Vblank fast": a game light enough for
   the console ran faster than a SNES. A game that is late does not wait, unlike
   with "Vblank full", which waits for a DS frame at each picture.
   The SPC is not held: it runs on the real time.
   A picture that waited for the DS V-blank is drawn as soon as it comes, as
   go() does. GFX.v_blank stays set: go() then returns to the main loop.
   snemul.cfg SpeedLimit = 0: no limit (speed measures). */
static __attribute__((noinline)) void frame_wait(void)
{
	int	ds = GFX.DSFrame - PaceLast;	/* DS frames spent drawing ("Vblank full") */

	if (ds > 0)
	{
		PaceDelay += ds * 5;
		PaceLast = GFX.DSFrame;
	}
	if (!CFG.SpeedLimit)
	{
		if (PaceDelay < 0)
			PaceDelay = 0;
		return;
	}
	while (PaceDelay < 0)
	{
		while (GFX.DSFrame == PaceLast)
			HaltUntilIRQ();
		PaceDelay += (GFX.DSFrame - PaceLast) * 5;
		PaceLast = GFX.DSFrame;
		if (GFX.need_update)
		{
			PPU_deferred_draw = 1;
			draw_frame();
			PPU_deferred_draw = 0;
			GFX.need_update = 0;
		}
	}
}

static __attribute__((noinline)) int frame_skip_end(void)
{
	int	big = DMA_vram_bytes >= 4096;
	int	skip = CFG.SuperFX ? CFG.SuperFXFrameSkip : 0;
	int	flip = PPU_flips != FlipsSeen;
	int	late = frame_late() || skip != 4;	/* every game: frame_wait() needs the delay */

	FlipsSeen = PPU_flips;
	DMA_vram_bytes = 0;
	if (flip)
		FlipAge = 0;
	else if (FlipAge < 255)
		FlipAge++;
	if (skip && FlipAge <= 8)
	{
		int drawn = FrameLines;

		FrameLines = flip;	/* the next frame shows the new picture */
		FrameSkipLeft = 0;
		FrameDelays = 0;
		return drawn;
	}
	if (skip == 4)
		skip = late ? 2 : 0;
	if (!FrameLines)
	{
		if (--FrameSkipLeft <= 0)
			FrameLines = 1;
		return 0;
	}
	if (skip && big && FrameDelays < skip)
	{
		FrameDelays++;		/* the lines of the next frame are drawn instead */
		return 0;
	}
	FrameDelays = 0;
	FrameSkipLeft = skip;
	FrameLines = !skip;
	return 1;
}

__attribute__((section(".itcm")))
int go()
{
  SNEMULDS_IPC->APU_HOLD = 0;
  if (CPU.IsBreak) return 0;
	
  while (1)
  {	
	if (GFX.v_blank)
	{
    	if ( GFX.need_update )
    	{
			/* sprites were taken at the end of the SNES V-blank */
			PPU_deferred_draw = 1;
			draw_frame();
			PPU_deferred_draw = 0;
			GFX.need_update = 0;
    	}
		GFX.v_blank = 0;
		/* until the next call: the menu, the frame counter (0.5 ms)... stop
		   the 65816 as the drawing does */
		if (APU_port_lines)
			SNEMULDS_IPC->APU_HOLD = 1;
		return 0;
	}
	
	CPU.HCycles = SNES.UsedCycles;	
	if (DMA_stall_lines)
	{
		/* a general DMA still runs: the 65816 waits for this whole line; an IRQ is
		   taken once the DMA is over (GoIRQ only prepares the jump) */
		DMA_stall_lines--;
		if ((DMA_PORT[0x00]&0x10) && (!(DMA_PORT[0x00]&0x20) ||
		    SNES.V_Count == (DMA_PORT[0x09]&0xff)+((DMA_PORT[0x0A]&0xff)<<8)))
		{
			GoIRQ();
			DMA_PORT[0x11] = 0x80;
		}
	}
	else
	{
    if (DMA_PORT[0x00]&0x10) 
    {
      if (!(DMA_PORT[0x00]&0x20) ||
           SNES.V_Count == (DMA_PORT[0x09]&0xff)+((DMA_PORT[0x0A]&0xff)<<8)) 
      {
	    int H_cycles;
	    H_cycles = (DMA_PORT[0x07]+(DMA_PORT[0x08]<<8))/2;
		SET_WAITCYCLES(H_cycles);
		CPU.WaitAddress = -1;

		CPU_goto(H_cycles); 
		if (CPU.IsBreak) 
			return 0;
		CPU.HCycles += H_cycles;	
        GoIRQ();
        DMA_PORT[0x11] = 0x80;
      }
    } 

	SET_WAITCYCLES(NB_CYCLES-CPU.HCycles);
	CPU.WaitAddress = -1; 
    CPU_goto(NB_CYCLES-CPU.HCycles); 
    if (CPU.IsBreak) 
    	return 0;
	}
    CPU.HCycles = NB_CYCLES;

    if (CFG.SuperFX)
      SuperFX_line();

    SNES.UsedCycles = 0;
 
 	/* HBLANK Starts here */
 
	SNES.V_Count++;
	if (APU_port_lines)
		APU_port_lines--;
	if (SNES.V_Count > (SNES.NTSC ? 261 : 311))
	{
      SNES.V_Count = 0;
      //update_joypads();
	}
    if (SNES.V_Count < GFX.ScreenHeight) 
    {    
      /* HDMA also runs while the screen is blanked: Star Fox turns the
         screen on with a HDMA table for $2100 */
      if (HdmaRuns && DMA_PORT[0x0C] && CFG.BG_Layer&0x80)
        HDMA_write();
      SNES.HDMA_line++;

      // draw line
      if (!FrameLines)
    	  ;
      else if (CFG.Scaled)
    	  PPU_line_render_scaled();
      else
    	  PPU_line_render();
    }
    if ((DMA_PORT[0x00]&0x20) && !(DMA_PORT[0x00]&0x10) &&
      SNES.V_Count == (DMA_PORT[0x09]&0xff)+((DMA_PORT[0x0A]&0xff)<<8))
      GoIRQ();
    if (SNES.V_Count == (SNES.NTSC ? 261 : 311)) {
    	
      // V_blank
      SNES.v_blank = 0; DMA_PORT[0x10] = 0;
      int drawn = frame_skip_end();	/* sets FrameLines for the next frame */
      HDMA_frame_check();
      if (HdmaRuns && DMA_PORT[0x0C] && CFG.BG_Layer&0x80) {
        if (DMA_PORT[0x0C]&0x01) HDMA_transfert(0);
        if (DMA_PORT[0x0C]&0x02) HDMA_transfert(1);
        if (DMA_PORT[0x0C]&0x04) HDMA_transfert(2);
        if (DMA_PORT[0x0C]&0x08) HDMA_transfert(3);
        if (DMA_PORT[0x0C]&0x10) HDMA_transfert(4);
        if (DMA_PORT[0x0C]&0x20) HDMA_transfert(5);
        if (DMA_PORT[0x0C]&0x40) HDMA_transfert(6);
        if (DMA_PORT[0x0C]&0x80) HDMA_transfert(7);
      }
//      memset(GFX.tiles_ry,8,4);
/*      if (GFX.frame_d && (CFG.BG_Layer & 0x10))
        draw_sprites();*/
      if (drawn)
        draw_frame();
      PPU_scroll_flush();
      SNES.HDMA_line = 0;
      PPU_PORT[0x02] = GFX.Old_SpriteAddress;
      GFX.OAM_upper_byte = 0;
//      patch_memory();
	  GFX.brightness = PPU_PORT[0x00]&0xF;
	  frame_wait();
    }
    if (SNES.V_Count == GFX.ScreenHeight || SNES.DelayedNMI) {
      if (DMA_PORT[0x00]&0x80) GoNMI();
      SNES.HIRQ_ok = 1;
//      GFX.was_not_blanked = 0; 
      GFX.nb_frames++;
      
      if (GFX.nb_frames >= 100 && !GUI.log && !CFG.Debug)
      {
    	  /* 100: 60 frames per second, or 50 for a PAL game */
    	  GFX.speed = GFX.nb_frames * (SNES.NTSC ? 100 : 120) / (GFX.DSFrame - GFX.DSLastFrame);
    	  GFX.DSLastFrame = GFX.DSFrame;  
    	  if (CFG.ShowSpeed)
    		  GUI_showSpeed(GFX.speed);
//        GUI_console_printf(20, 23, "DBG=%d", CFG.Debug2),

		  //GUI_console_printf(26, 23, "%02d:%02d",
			  //(getTime()->tm_hour >= 40 ? getTime()->tm_hour - 40 : getTime()->tm_hour),
			  //getTime()->tm_min);		        	

          GFX.nb_frames = 0;
          
          if (CFG.EnableSRAM && SNES.SRAMWritten)
          {
        	  saveSRAM();
        	  GUI.printfy = 23;
			  GUI_printf("SRAM written");
			  SNES.SRAMWritten = 0;
          }
      }
      
            
      if (!CPU.NMIActive) DMA_PORT[0x10] |= 0x80;
      SNES.v_blank = 1; CPU.NMIActive = 0;
      update_joypads();
      SNES.DelayedNMI = 0;
	}
   }

	return 0;
}

void show_opcode(char *buf, unsigned char opcode, int pc, int pb, unsigned short flags)
{
  switch(opcode) {
    case 0xEA : sprintf(buf, "NOP"); break;
    case 0x14 : sprintf(buf, "TRB $%02X",mem_getbyte(pc+1,pb)); break;
    case 0x1C : sprintf(buf, "TRB $%04X", mem_getword(pc+1,pb)); break;
    case 0x04 : sprintf(buf, "TSB $%02X",mem_getbyte(pc+1,pb)); break;
    case 0x0C : sprintf(buf, "TSB $%04X", mem_getword(pc+1,pb)); break;
    case 0x29 :
if (flags&P_M)  sprintf(buf, "AND #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "AND #%04X", mem_getword(pc+1,pb)); break;
    case 0x21 : sprintf(buf, "AND ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0x31 : sprintf(buf, "AND ($%02X),Y", mem_getbyte(pc+1,pb)); break;
    case 0x32 : sprintf(buf, "AND ($%02X)", mem_getbyte(pc+1,pb)); break;
    case 0x33 : sprintf(buf, "AND ($%02X,S),Y", mem_getbyte(pc+1,pb)); break;
    case 0x27 : sprintf(buf, "AND [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0x37 : sprintf(buf, "AND [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0x23 : sprintf(buf, "AND $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0x25 : sprintf(buf, "AND $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x35 : sprintf(buf, "AND $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0x3D : sprintf(buf, "AND $%04X,X", mem_getword(pc+1,pb)); break;
    case 0x39 : sprintf(buf, "AND $%04X,Y", mem_getword(pc+1,pb)); break;
    case 0x2D : sprintf(buf, "AND $%04X", mem_getword(pc+1,pb)); break;
    case 0x2F : sprintf(buf, "AND $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x3F : sprintf(buf, "AND $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x09 :
if (flags&P_M)  sprintf(buf, "ORA #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "ORA #%04X", mem_getword(pc+1,pb)); break;
    case 0x01 : sprintf(buf, "ORA ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0x13 : sprintf(buf, "ORA ($%02X,S),Y", mem_getbyte(pc+1,pb)); break;
    case 0x07 : sprintf(buf, "ORA [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0x17 : sprintf(buf, "ORA [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0x03 : sprintf(buf, "ORA $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0x05 : sprintf(buf, "ORA $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x15 : sprintf(buf, "ORA $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0x1D : sprintf(buf, "ORA $%04X,X", mem_getword(pc+1,pb)); break;
    case 0x19 : sprintf(buf, "ORA $%04X,Y", mem_getword(pc+1,pb)); break;
    case 0x0D : sprintf(buf, "ORA $%04X", mem_getword(pc+1,pb)); break;
    case 0x0F : sprintf(buf, "ORA $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x1F : sprintf(buf, "ORA $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x49 :
if (flags&P_M)  sprintf(buf, "EOR #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "EOR #%04X", mem_getword(pc+1,pb)); break;
    case 0x41 : sprintf(buf, "EOR ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0x53 : sprintf(buf, "EOR ($%02X,S),Y", mem_getbyte(pc+1,pb)); break;
    case 0x45 : sprintf(buf, "EOR $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x47 : sprintf(buf, "EOR [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0x43 : sprintf(buf, "EOR $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0x57 : sprintf(buf, "EOR [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0x55 : sprintf(buf, "EOR $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0x4D : sprintf(buf, "EOR $%04X", mem_getbyte(pc+1,pb)); break;
    case 0x5D : sprintf(buf, "EOR $%04X,X", mem_getbyte(pc+1,pb)); break;
    case 0x59 : sprintf(buf, "EOR $%04X,Y", mem_getbyte(pc+1,pb)); break;
    case 0x5F : sprintf(buf, "EOR $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x06 : sprintf(buf, "ASL $%02X", mem_getbyte(pc+1, pb)); break;
    case 0x16 : sprintf(buf, "ASL $%02X,X", mem_getbyte(pc+1, pb)); break;
    case 0x0E : sprintf(buf, "ASL $%04X", mem_getword(pc+1, pb)); break;
    case 0x1E : sprintf(buf, "ASL $%04X,X", mem_getword(pc+1, pb)); break;
    case 0x0A : sprintf(buf, "ASL A"); break;
    case 0x46 : sprintf(buf, "LSR $%02X", mem_getbyte(pc+1, pb)); break;
    case 0x56 : sprintf(buf, "LSR $%02X,X", mem_getbyte(pc+1, pb)); break;
    case 0x4E : sprintf(buf, "LSR $%04X", mem_getword(pc+1, pb)); break;
    case 0x5E : sprintf(buf, "LSR $%04X,X", mem_getword(pc+1, pb)); break;
    case 0x4A : sprintf(buf, "LSR A"); break;
    case 0xE6 : sprintf(buf, "INC $%02X", mem_getbyte(pc+1, pb)); break;
    case 0xF6 : sprintf(buf, "INC $%02X,X", mem_getbyte(pc+1, pb)); break;
    case 0xEE : sprintf(buf, "INC $%04X", mem_getword(pc+1, pb)); break;
    case 0xFE : sprintf(buf, "INC $%04X,X", mem_getword(pc+1, pb)); break;
    case 0x1A : sprintf(buf, "INC A"); break;
    case 0xE8 : sprintf(buf, "INX"); break;
    case 0xC8 : sprintf(buf, "INY"); break;
    case 0xC6 : sprintf(buf, "DEC $%02X", mem_getbyte(pc+1, pb)); break;
    case 0xD6 : sprintf(buf, "DEC $%02X,X", mem_getbyte(pc+1, pb)); break;
    case 0xCE : sprintf(buf, "DEC $%04X", mem_getword(pc+1, pb)); break;
    case 0xDE : sprintf(buf, "DEC $%04X,X", mem_getword(pc+1, pb)); break;
    case 0x3A : sprintf(buf, "DEC A"); break;
    case 0xCA : sprintf(buf, "DEX"); break;
    case 0x88 : sprintf(buf, "DEY"); break;
    case 0x89 :
if (flags&P_M)  sprintf(buf, "BIT #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "BIT #%04X", mem_getword(pc+1,pb)); break;
    case 0x24 : sprintf(buf, "BIT $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x34 : sprintf(buf, "BIT $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0x2C : sprintf(buf, "BIT $%04X", mem_getword(pc+1,pb)); break;
    case 0x3C : sprintf(buf, "BIT $%04X,X", mem_getword(pc+1,pb)); break;
    case 0x26 : sprintf(buf, "ROL $%02X", mem_getbyte(pc+1, pb)); break;
    case 0x36 : sprintf(buf, "ROL $%02X,X", mem_getbyte(pc+1, pb)); break;
    case 0x2E : sprintf(buf, "ROL $%04X", mem_getword(pc+1, pb)); break;
    case 0x3E : sprintf(buf, "ROL $%04X,X", mem_getword(pc+1, pb)); break;
    case 0x2A : sprintf(buf, "ROL A"); break;
    case 0x66 : sprintf(buf, "ROR $%02X", mem_getbyte(pc+1, pb)); break;
    case 0x76 : sprintf(buf, "ROR $%02X,X", mem_getbyte(pc+1, pb)); break;
    case 0x6E : sprintf(buf, "ROR $%04X", mem_getword(pc+1, pb)); break;
    case 0x7E : sprintf(buf, "ROR $%04X,X", mem_getword(pc+1, pb)); break;
    case 0x6A : sprintf(buf, "ROR A"); break;
    case 0x64 : sprintf(buf, "STZ $%02X", mem_getbyte(pc+1, pb)); break;
    case 0x74 : sprintf(buf, "STZ $%02X,X", mem_getbyte(pc+1, pb)); break;
    case 0x9C : sprintf(buf, "STZ $%04X", mem_getword(pc+1, pb)); break;
    case 0x9E : sprintf(buf, "STZ $%04X,X", mem_getword(pc+1, pb)); break;
    case 0x69 :
if (flags&P_M)  sprintf(buf, "ADC #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "ADC #%04X", mem_getword(pc+1,pb)); break;
    case 0x61 : sprintf(buf, "ADC ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0x71 : sprintf(buf, "ADC ($%02X),Y", mem_getbyte(pc+1,pb)); break;
    case 0x72 : sprintf(buf, "ADC ($%02X)", mem_getbyte(pc+1,pb)); break;
    case 0x73 : sprintf(buf, "ADC ($%02X,S),Y", mem_getbyte(pc+1,pb)); break;
    case 0x67 : sprintf(buf, "ADC [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0x77 : sprintf(buf, "ADC [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0x63 : sprintf(buf, "ADC $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0x65 : sprintf(buf, "ADC $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x75 : sprintf(buf, "ADC $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0x7D : sprintf(buf, "ADC $%04X,X", mem_getword(pc+1,pb)); break;
    case 0x79 : sprintf(buf, "ADC $%04X,Y", mem_getword(pc+1,pb)); break;
    case 0x6D : sprintf(buf, "ADC $%04X", mem_getword(pc+1,pb)); break;
    case 0x6F : sprintf(buf, "ADC $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x7F : sprintf(buf, "ADC $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0xE9 :
if (flags&P_M)  sprintf(buf, "SBC #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "SBC #%04X", mem_getword(pc+1,pb)); break;
    case 0xE1 : sprintf(buf, "SBC ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0xF1 : sprintf(buf, "SBC ($%02X),Y", mem_getbyte(pc+1,pb)); break;
    case 0xF2 : sprintf(buf, "SBC ($%02X)", mem_getbyte(pc+1,pb)); break;
    case 0xF3 : sprintf(buf, "SBC ($%02X,S),Y", mem_getbyte(pc+1,pb)); break;
    case 0xE7 : sprintf(buf, "SBC [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0xF7 : sprintf(buf, "SBC [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0xE3 : sprintf(buf, "SBC $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0xE5 : sprintf(buf, "SBC $%02X", mem_getbyte(pc+1,pb)); break;
    case 0xF5 : sprintf(buf, "SBC $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0xFD : sprintf(buf, "SBC $%04X,X", mem_getword(pc+1,pb)); break;
    case 0xF9 : sprintf(buf, "SBC $%04X,Y", mem_getword(pc+1,pb)); break;
    case 0xED : sprintf(buf, "SBC $%04X", mem_getword(pc+1,pb)); break;
    case 0xEF : sprintf(buf, "SBC $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0xFF : sprintf(buf, "SBC $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x81 : sprintf(buf, "STA ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0x91 : sprintf(buf, "STA ($%02X),Y", mem_getbyte(pc+1,pb)); break;
    case 0x92 : sprintf(buf, "STA ($%02X)", mem_getbyte(pc+1,pb)); break;
    case 0x87 : sprintf(buf, "STA [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0x97 : sprintf(buf, "STA [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0x83 : sprintf(buf, "STA $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0x85 : sprintf(buf, "STA $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x95 : sprintf(buf, "STA $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0x9D : sprintf(buf, "STA $%04X,X", mem_getword(pc+1,pb)); break;
    case 0x99 : sprintf(buf, "STA $%04X,Y", mem_getword(pc+1,pb)); break;
    case 0x8D : sprintf(buf, "STA $%04X", mem_getword(pc+1,pb)); break;
    case 0x8F : sprintf(buf, "STA $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x9F : sprintf(buf, "STA $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0x84 : sprintf(buf, "STY $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x94 : sprintf(buf, "STY $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0x8C : sprintf(buf, "STY $%04X", mem_getword(pc+1,pb)); break;
    case 0x86 : sprintf(buf, "STX $%02X", mem_getbyte(pc+1,pb)); break;
    case 0x96 : sprintf(buf, "STX $%02X,Y", mem_getbyte(pc+1,pb)); break;
    case 0x8E : sprintf(buf, "STX $%04X", mem_getword(pc+1,pb)); break;
    case 0xA9 :
if (flags&P_M)  sprintf(buf, "LDA #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "LDA #%04X", mem_getword(pc+1,pb)); break;
    case 0xA1 : sprintf(buf, "LDA ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0xB1 : sprintf(buf, "LDA ($%02X),Y", mem_getbyte(pc+1,pb)); break;
    case 0xB2 : sprintf(buf, "LDA ($%02X)", mem_getbyte(pc+1,pb)); break;
    case 0xA7 : sprintf(buf, "LDA [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0xB7 : sprintf(buf, "LDA [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0xA3 : sprintf(buf, "LDA $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0xA5 : sprintf(buf, "LDA $%02X", mem_getbyte(pc+1,pb)); break;
    case 0xB5 : sprintf(buf, "LDA $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0xBD : sprintf(buf, "LDA $%04X,X", mem_getword(pc+1,pb)); break;
    case 0xB9 : sprintf(buf, "LDA $%04X,Y", mem_getword(pc+1,pb)); break;
    case 0xAD : sprintf(buf, "LDA $%04X", mem_getword(pc+1,pb)); break;
    case 0xAF : sprintf(buf, "LDA $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0xBF : sprintf(buf, "LDA $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0xA0 :
if (flags&P_X)  sprintf(buf, "LDY #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "LDY #%04X", mem_getword(pc+1,pb)); break;
    case 0xA4 : sprintf(buf, "LDY $%02X", mem_getbyte(pc+1,pb)); break;
    case 0xB4 : sprintf(buf, "LDY $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0xAC : sprintf(buf, "LDY $%04X", mem_getword(pc+1,pb)); break;
    case 0xBC : sprintf(buf, "LDY $%04X,X", mem_getword(pc+1,pb)); break;
    case 0xA2 :
if (flags&P_X)  sprintf(buf, "LDX #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "LDX #%04X", mem_getword(pc+1,pb)); break;
    case 0xA6 : sprintf(buf, "LDX $%02X", mem_getbyte(pc+1,pb)); break;
    case 0xB6 : sprintf(buf, "LDX $%02X,Y", mem_getbyte(pc+1,pb)); break;
    case 0xAE : sprintf(buf, "LDX $%04X", mem_getword(pc+1,pb)); break;
    case 0xC9 :
if (flags&P_M)  sprintf(buf, "CMP #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "CMP #%04X", mem_getword(pc+1,pb)); break;
    case 0xC1 : sprintf(buf, "CMP ($%02X,X)", mem_getbyte(pc+1,pb)); break;
    case 0xD1 : sprintf(buf, "CMP ($%02X),Y", mem_getbyte(pc+1,pb)); break;
    case 0xD2 : sprintf(buf, "CMP ($%02X)", mem_getbyte(pc+1,pb)); break;
    case 0xC7 : sprintf(buf, "CMP [$%02X]", mem_getbyte(pc+1,pb)); break;
    case 0xD7 : sprintf(buf, "CMP [$%02X],Y", mem_getbyte(pc+1,pb)); break;
    case 0xC3 : sprintf(buf, "CMP $%02X,S", mem_getbyte(pc+1, pb)); break;
    case 0xC5 : sprintf(buf, "CMP $%02X", mem_getbyte(pc+1,pb)); break;
    case 0xD5 : sprintf(buf, "CMP $%02X,X", mem_getbyte(pc+1,pb)); break;
    case 0xDD : sprintf(buf, "CMP $%04X,X", mem_getword(pc+1,pb)); break;
    case 0xD9 : sprintf(buf, "CMP $%04X,Y", mem_getword(pc+1,pb)); break;
    case 0xCD : sprintf(buf, "CMP $%04X", mem_getword(pc+1,pb)); break;
    case 0xCF : sprintf(buf, "CMP $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0xDF : sprintf(buf, "CMP $%02X:%04X,X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1,pb)); break;
    case 0xC0 :
if (flags&P_X)  sprintf(buf, "CPY #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "CPY #%04X", mem_getword(pc+1,pb)); break;
    case 0xC4 : sprintf(buf, "CPY $%02X", mem_getbyte(pc+1,pb)); break;
    case 0xCC : sprintf(buf, "CPY $%04X", mem_getword(pc+1,pb)); break;
    case 0xE0 :
if (flags&P_X)  sprintf(buf, "CPX #%02X", mem_getbyte(pc+1,pb));
           else sprintf(buf, "CPX #%04X", mem_getword(pc+1,pb)); break;
    case 0xE4 : sprintf(buf, "CPX $%02X", mem_getbyte(pc+1,pb)); break;
    case 0xEC : sprintf(buf, "CPX $%04X", mem_getword(pc+1,pb)); break;
    case 0xC2 : sprintf(buf, "REP #%02X", mem_getbyte(pc+1,pb)); break;
    case 0xE2 : sprintf(buf, "SEP #%02X", mem_getbyte(pc+1,pb)); break;
    case 0xD0 : sprintf(buf, "BNE %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0xF0 : sprintf(buf, "BEQ %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0x10 : sprintf(buf, "BPL %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0x30 : sprintf(buf, "BMI %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0x90 : sprintf(buf, "BCC %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0xB0 : sprintf(buf, "BCS %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0x80 : sprintf(buf, "BRA %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0x70 : sprintf(buf, "BVS %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0x82 : sprintf(buf, "BRL %04X", pc+1+(short)mem_getword(pc+1, pb)+2); break;
    case 0x08 : sprintf(buf, "PHP"); break;
    case 0x48 : sprintf(buf, "PHA"); break;
    case 0xDA : sprintf(buf, "PHX"); break;
    case 0x5A : sprintf(buf, "PHY"); break;
    case 0x4B : sprintf(buf, "PHK"); break;
    case 0x68 : sprintf(buf, "PLA"); break;
    case 0xFA : sprintf(buf, "PLX"); break;
    case 0x7A : sprintf(buf, "PLY"); break;
    case 0xAB : sprintf(buf, "PLB"); break;
    case 0x28 : sprintf(buf, "PLP"); break;
    case 0xEB : sprintf(buf, "XBA"); break;
    case 0x22 : sprintf(buf, "JSL $%02X:%04X", mem_getbyte(pc+1+2, pb), mem_getword(pc+1, pb)); break;
    case 0x20 : sprintf(buf, "JSR $%04X", mem_getword(pc+1, pb)); break;
    case 0x40 : sprintf(buf, "RTI"); break;
    case 0x60 : sprintf(buf, "RTS"); break;
    case 0x6B : sprintf(buf, "RTL"); break;
    case 0x7B : sprintf(buf, "TDC"); break;
    case 0x98 : sprintf(buf, "TYA"); break;
    case 0x9A : sprintf(buf, "TXS"); break;
    case 0xA8 : sprintf(buf, "TAY"); break;
    case 0xAA : sprintf(buf, "TAX"); break;
    case 0xBA : sprintf(buf, "TSX"); break;
    case 0x8A : sprintf(buf, "TXA"); break;
    case 0x38 : sprintf(buf, "SEC"); break;
    case 0x78 : sprintf(buf, "SEI"); break;
    case 0x18 : sprintf(buf, "CLC"); break;
    case 0x58 : sprintf(buf, "CLI"); break;
    case 0xB8 : sprintf(buf, "CLV"); break;
	case 0xD8 : sprintf(buf, "CLD"); break;    
    case 0xFB : sprintf(buf, "XCE"); break;
    case 0x8B : sprintf(buf, "PHB"); break;
    case 0x0B : sprintf(buf, "PHD"); break;
    case 0x2B : sprintf(buf, "PLD"); break;
    case 0x1B : sprintf(buf, "TCS"); break;
    case 0x3B : sprintf(buf, "TSC"); break;
    case 0x5B : sprintf(buf, "TCD"); break;
    case 0xF8 : sprintf(buf, "SED"); break;    
    case 0xF4 : sprintf(buf, "PEA #%04X", mem_getword(pc+1, pb)); break;
    case 0xD4 : sprintf(buf, "PEI $%02X", mem_getbyte(pc+1, pb)); break;
    case 0x4C : sprintf(buf, "JMP $%04X", mem_getword(pc+1, pb)); break;
    case 0x5C : sprintf(buf, "JMP $%02X:%04X", mem_getbyte(pc+1+2,pb), mem_getword(pc+1, pb)); break;
    case 0x6C : sprintf(buf, "JMP ($%04X)", mem_getword(pc+1, pb)); break;
    case 0x7C : sprintf(buf, "JMP ($%04X,X)", mem_getword(pc+1, pb)); break;
    case 0xDC : sprintf(buf, "JML (%X)", mem_getword(pc+1, pb)); break;
    case 0xFC : sprintf(buf, "JSR ($%04X,X)", mem_getword(pc+1, pb)); break;
    case 0x54 : sprintf(buf, "MVN %X:%X->%X:%X %x", mem_getbyte(pc+1+1, pb),
                          CPU.X, mem_getbyte(pc+1, pb), CPU.Y, CPU.A); break;
    case 0x44 : sprintf(buf, "MVP %X:%X->%X:%X %x", mem_getbyte(pc+1+1, pb),
                          CPU.X, mem_getbyte(pc+1, pb), CPU.Y, CPU.A); break;
    case 0x00 : sprintf(buf, "BRK $%04X", CPU.BRK); break;
    case 0x02 : sprintf(buf, "COP $%04X", CPU.COP); break;
	case 0x50 : sprintf(buf, "BVC %04X", pc+1+(char)mem_getbyte(pc+1, pb)+1); break;
    case 0xCB : sprintf(buf, "WAI"); break;
    default :   sprintf(buf, "\?\?(%02X)",opcode);
  }
}

#if 0
uint32	addrbuf[100025];
uint32	addri = 0;
#endif

int trace_CPU()
{
  char	buf[64];
  char	buf2[256];

/*
#if 0
	if (addri != 0)
	{
		addrbuf[addri++] = 0xFFFFFFFF;
		FILE *f = fopen("addr.log", "w");
		fwrite(addrbuf, 1, 100025*4, f);
		fclose(f);
		addri = 0;
	}
#endif
*/

  Cycles = -((sint32)SaveR8 >> 14);
  
  if (Cycles <= 0)
  	return 0;
	
  CPU.packed = 0;	
  CPU_pack();
  P = CPU.P;

//trace code
#if 0
  show_opcode(buf, mem_getbyte(CPU.PC, CPU.PB), CPU.PC, CPU.PB, P);
  sprintf(buf2,
          "A:%04X X:%04X Y:%04X S:%04X D:%02X/%04X VC:%03d ?:%08x/%04x/%04x %d%d%d%d%d%d%d%d %02X:%04X %s\n",
          CPU.A, CPU.X, CPU.Y, CPU.S, CPU.DB, CPU.D, SNES.V_Count, 
          Cycles, HCYCLES, CPU.HCycles, 
//          &BRKaddress, BRKaddress, CPU.BRK,
          (P>>7)&1,(P>>6)&1,(P>>5)&1,(P>>4)&1,(P/8)&1,(P/4)&1,(P/2)&1,P&1,
          CPU.PB, CPU.PC, buf);
  FS_printlog(buf2);
  
/*  sprintf(buf2,
          "r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x r8=%08x r9=%08x r10=%08x r11=%08x\n",
          AsmDebug[0],AsmDebug[1],AsmDebug[2],AsmDebug[3],
          AsmDebug[4],AsmDebug[5],AsmDebug[6],AsmDebug[7],
          AsmDebug[8],AsmDebug[9],AsmDebug[10],AsmDebug[11] );*/
/* sprintf(buf2,
          "r0=%08x r1=%08x r2=%08x r3=%08x / r0=%08x r1=%08x r2=%08x r3=%08x / r0=%08x r1=%08x r2=%08x r3=%08x\n",
          AsmDebug[0],AsmDebug[1],AsmDebug[2],AsmDebug[3],
          AsmDebug[4],AsmDebug[5],AsmDebug[6],AsmDebug[7],
          AsmDebug[8],AsmDebug[9],AsmDebug[10],AsmDebug[11] );
        
  FS_printlog(buf2);*/  
  
//#else
  sprintf(buf2,"%02X:%04X ; ", CPU.PB, CPU.PC);
  printf("%s", buf2);
  //swiDelay(10000000);
#endif          


	if (CPU.PB == 0 && CPU.PC == 0x8F15)
		CPU_log = 0;
  
  return 0; 
}


void trace_CPUFast()
{
	uint32 PC = ((S&0xFFFF) << 16)|
				(uint32)((sint32)PCptr+(sint32)SnesPCOffset);
	/*if (PC == 0xCD3B92)
		CPU_log = 1; */
	/*if (mem_getbyte(0xA234, 0xB5) == 0)
		CPU_log = 1;*/

	if (PC == 0x008ECE)
		CPU_log = 1;
	if (PC == 0x008F15)
		CPU_log = 0;

#if 0
	addrbuf[addri++] = PC;
	if (addri == 100024)
		addri = 1;
#endif		
  /*char	buf2[256];	
	sprintf(buf2,"%02X:%04X ",
		S&0xFFFF, 
		(uint32)((sint32)PCptr+(sint32)SnesPCOffset)
		);
	FS_printlogBufOnly(buf2);*/
}
