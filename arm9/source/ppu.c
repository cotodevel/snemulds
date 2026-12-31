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
#include <malloc.h>
#include <string.h>
#include "common.h"
#include "gfx.h"
#include "snes.h"
#include "cfg.h"
#include "apu.h"
#include "ppu.h"
#include "autotest.h"
#include "opcodes.h"
#include "core.h"
#include "consoleTGDS.h"
#include "guiTGDS.h"
#include "dmaTGDS.h"
#include "engine.h"

__attribute__((section(".dtcm")))
uint32 bittab[256];
//__attribute__((section(".dtcm")))
uint32 bittab8[16];

void    init_render()
{
  int  PixelOdd = 1;
  int   h;
  int   i;

/* 2/4 bits in planar mode to 4 bits converter */
    for (i = 0; i < 256; i++)
    {
      h = 0;
      
      if (i & 128) h |= PixelOdd;
      if (i & 64) h |= PixelOdd << 4;
      if (i & 32) h |= PixelOdd << 8;
      if (i & 16) h |= PixelOdd << 12; 
      
      if (i & 8) h |= PixelOdd << 16;
      if (i & 4) h |= PixelOdd << 20;
      if (i & 2) h |= PixelOdd << 24;
      if (i & 1) h |= PixelOdd << 28;
      bittab[i] = h;
    }
    
/* 8 bits in planar mode to 8 bits converter */    
  for (i = 0;i < 16; i++)
    {
      h = 0;
      if (i & 8) h |= PixelOdd;
      if (i & 4) h |= PixelOdd << 8;
      if (i & 2) h |= PixelOdd << 16;
      if (i & 1) h |= PixelOdd << 24;
      bittab8[i] = h;
    }    
}

void check_sprite_addr()
{ 	
	if (GFX.spr_addr_base+GFX.spr_addr_select == GFX.spr_addr[0])
	{
		GFX.spr_bank = 0;
		GFX.spr_addr_vcount[GFX.spr_bank] = SNES.V_Count;
	} else
	if (GFX.spr_addr_base+GFX.spr_addr_select == GFX.spr_addr[1])
	{
		GFX.spr_bank = 1;
		GFX.spr_addr_vcount[GFX.spr_bank] = SNES.V_Count;
	} else
	{
		GFX.spr_bank ^= 1;
		GFX.spr_addr[GFX.spr_bank] = GFX.spr_addr_base+GFX.spr_addr_select;
		GFX.spr_addr_vcount[GFX.spr_bank] = SNES.V_Count;		
	}	
//	GFX.tiles_dirty = 1;	
//	GFX.Sprites_table_dirty = 1;
//    if (GFX.Sprites_table_dirty)
/*    {
  	  draw_sprites();
//      GFX.Sprites_table_dirty = 0;  	
    }*/
}

void check_tile_addr()
{
//	GFX.tiles_dirty = 1;	
}

int			NeedUpdate2b;
int			NeedUpdate4b;
int			NeedFlush2b;
int			NeedFlush4b;

/*
 * First 64 ko are for MAP
 * 192 ko are allocatable (192 / 32ko = 6)
 */

t_TileZone	TileZones[8];
IN_DTCM static int	ZoneEnd = 8;	/* zones from this one on are reserved (see Tilt) */
static void	Tilt_reset(void);
uint32		Mode7TileZone;

// Each tile block of SNES RAM (64 / 8ko = 8) 
// points to three DS Tile Zone, one for each depth
 
t_TileZone	*SNESToDS_TileAddress[8*4];

/* Tile definition flag of tile n of the current BG: the character base
   plus the tile number wraps around the 64 KiB of VRAM, as on the SNES. */
#define TILE_DEF(n) (tiles_def[(def_base + (n)) & def_mask] & zone_bit)

/* GFX.tiles2b/4b/8b_def, one byte per SNES tile: bit z-2 is set when the tile
   is converted in DS tile zone z (2..7), bit 7 when it waits for
   PPU_updateCache(). Several zones can hold the same SNES tile (two BGs with
   overlapping character bases, a BG that changed its base): one flag for all
   of them left the old contents of a zone on screen. */
#define ZONE_BIT(vram_addr) (1 << ((((uint32)(vram_addr) - 0x06000000) >> 15) - 2))

/* Mode 1, BG3 priority bit ($2105.3): only the high priority tiles of BG3
   go in front of everything. When the BG3 map has none, BG3 stays behind.
   Updated whenever BG3 map is converted (draw_plane). */
IN_DTCM int		BG3HasHighPriorityTiles = 1;

/* Mode 1: every visible BG1 tile has the priority bit (menus, frames).
   BG1 then goes in front of the priority 2 sprites, as on the SNES
   (OBJ3 > BG1H > BG2H > OBJ2 > ...), and the priority 3 sprites move up
   with it. With the BG3 priority bit, BG3 has DS priority 0: BG1 stays at 1
   and the priority 2 sprites go down to 2, with BG2 (draw_sprites).
   Updated whenever the BG1 map is converted (draw_plane). */
int		BG1AllHigh = 0;

/* Mode 0: the BG2 tiles shown all have the priority bit, and the BG1 tiles
   shown have none (Yoshi's Island title: logo on BG2, sky on BG1). BG2
   then goes in front of BG1, as on the SNES (BG1H > BG2H > BG1L > BG2L),
   with the priority 3 sprites (draw_sprites). Set by renderMode1() from
   the map rows that the mode 0 lines show (mode0_rows_line). */
IN_DTCM int		BG2Front = 0;
static uint32	Mode0Rows[2][2], Mode0RowsLast[2][2];	/* [bg][rows 0-31, 32-63] */

/* BG modes of the lines (bit n: mode n), this frame and the last one */
IN_DTCM static uint32	ModesNow, ModesLast;

/* Mode 0: BG1 takes the DS palettes 8-15 (see PPU_set_layout), unless the
   frame has lines of modes 1-6 too: they show the same BG1 map with the
   palettes 0-7 (Yoshi's Island, Nintendo screen: mode 1 between mode 0
   lines). The map is then drawn as for mode 1 whatever the mode of the
   draw. */
static inline int BG1_pal8(int bg, int bg_mode)
{
	return (bg == 0 && bg_mode == 2 && !((ModesNow | ModesLast) & 0x7E)) ? 8 : 0;
}

/* DS map that draw_plane_body fills, when not the BG's own map (BG3 split). */
static uint16 *BG3DrawTarget = NULL;

/* Tiles changed since the last drawing, one entry each (flag 0x80 of the
   tile): room for every tile of the 64 KB of VRAM, so that the queue never
   overflows. It held 100: Star Fox changes about 670 tiles per picture, the
   overflow cleared their marks and the plane was drawn again (its 1024 map
   entries, and the tiles again). */
uint16		ToUpdate2b[0x10000/16];
uint16		ToUpdate4b[0x10000/32];

int	PPU_get_bgmode(int mode, int bg)
{
  if (mode == 0)	/* four BGs with 4 colors */
  	return 2;
  if (bg == 0)
  {
  	if (mode == 1 || mode == 2 || mode == 5 || mode == 6)
  		return 4;
  	else
  		return 8;
  }
  else if (bg == 1)
  {
  	if (mode == 1 || mode == 2 || mode == 3)
  		return 4;
  	else if (mode == 2 || mode == 4  || mode == 5)
  		return 2;
  	else
  		return 0;
  }
  else if (bg == 2)
  {
  	if (mode <= 1)
  		return 2;
  	else
  		return 0;
  }	
  return 0;
}

int	PPU_get_tile_address(int tile_address, int bg_mode)
{
	int	i;
	for (i = 2; i < 8; i++)
	{
		if (TileZones[i].base == tile_address &&
			TileZones[i].depth == bg_mode)
		{
			return i;
		}
	} 
	return -1;
}

/*
int	PPU_find_tile_address(int tile_address, int bg_mode)
{
	int	i;
	for (i = 2; i < 8; i++)
	{
		if (TileZones[i].depth == bg_mode &&
		    tile_address >= (TileZones[i].base<<13) && 
			tile_address <  (TileZones[i].base<<13)+bg_mode*8192)
		{
			return i;
		}
	} 
	return -1;
}
*/

int	PPU_allocate_tilezone()
{
	int	i;
	int	less_used = 2;
	
	for (i = 2; i < ZoneEnd; i++)
	{
		if (TileZones[i].used < TileZones[less_used].used)
		{
			less_used = i;
		}
	}	
	return less_used; 	
}

int	PPU_get_most_used()
{
	int	i;
	int	most_used = 0;
	
	for (i = 2; i < 8; i++)
	{
		if (TileZones[i].used > most_used)
		{
			most_used = TileZones[i].used;
		}
	}	
	return most_used; 	
}


int	PPU_allocate_tilezone2()
{
	int	i;
	int	less_used = 2;
	
	for (i = 2; i < ZoneEnd-1; i++)
	{
		if (TileZones[i].used+TileZones[i+1].used < 
			TileZones[less_used].used+TileZones[less_used+1].used)
		{
			less_used = i;
		}
	}	
	return less_used; 	
}

/* DS tile zone z gets another SNES character base: nothing is converted in it. */
static void PPU_clear_tilezone(int z)
{
	uint32	mask = ~((1 << (z-2)) * 0x01010101u);
	uint32	*p;
	int		i;

	for (p = (uint32 *)GFX.tiles2b_def, i = 0; i < 4096/4; i++) p[i] &= mask;
	for (p = (uint32 *)GFX.tiles4b_def, i = 0; i < 2048/4; i++) p[i] &= mask;
	for (p = (uint32 *)GFX.tiles8b_def, i = 0; i < 1024/4; i++) p[i] &= mask;
}

void	PPU_add_tile_address(int bg)
{
  int 		tile_zone = (GFX.tile_address[bg]>>13);
  int		ds_tile_zone;
  int		mode = PPU_PORT[0x05] & 7;
  int		bg_mode;
  int		i;
   	
  bg_mode = PPU_get_bgmode(mode, bg);
  
  if (!bg_mode || !(CFG.BG_Layer & (1 << bg)))
  	return;  
  ds_tile_zone = PPU_get_tile_address(GFX.tile_address[bg], bg_mode);
  if (ds_tile_zone == -1)
  { 
	  // FIXME : 256 colors should allocate two tile zones
	  if (bg_mode == 8 && mode != 7)
	  	ds_tile_zone = PPU_allocate_tilezone2();
	  else
	  	ds_tile_zone = PPU_allocate_tilezone();  
	  // Clear previous linked zone
	  for (i = 0; i < 4*8; i++)
	  	if (SNESToDS_TileAddress[i] == &TileZones[ds_tile_zone]) 
	  	{
	  		SNESToDS_TileAddress[i] = NULL;
	  	}
	  	
	  PPU_clear_tilezone(ds_tile_zone);
	  if (bg_mode == 8 && mode != 7)
	  	PPU_clear_tilezone(ds_tile_zone+1);
	  GFX.tiles_def[tile_zone] &= 0xF0;	// the planes with this base are drawn again

	  int most_used = PPU_get_most_used();
	 
	  TileZones[ds_tile_zone].base = GFX.tile_address[bg];
	  TileZones[ds_tile_zone].depth = bg_mode;
	  TileZones[ds_tile_zone].used = most_used;
	  TileZones[ds_tile_zone].DSVRAMAddress = (uint16 *)(0x06000000+0x8000*ds_tile_zone);
	  if (bg_mode == 8 && mode != 7)
	  {
	  	
	  for (i = 0; i < 4*8; i++)
	  	if (SNESToDS_TileAddress[i] == &TileZones[ds_tile_zone+1]) 
	  	{
	  		SNESToDS_TileAddress[i] = NULL;
	  	}
	 
	  TileZones[ds_tile_zone+1].base = GFX.tile_address[bg];
	  TileZones[ds_tile_zone+1].depth = bg_mode;
	  TileZones[ds_tile_zone+1].used = most_used;
	  TileZones[ds_tile_zone+1].DSVRAMAddress = (uint16 *)(0x06000000+0x8000*ds_tile_zone);
	  	  	
	  }
  }
  
  TileZones[ds_tile_zone].used++;
  if (bg_mode == 8 && mode != 7)
  	TileZones[ds_tile_zone+1].used++;
  GFX.tile_slot[bg] = ds_tile_zone*2;  
  if (mode == 7)
  	return;
  
  switch (bg_mode) {
  	case 2 :
  		SNESToDS_TileAddress[(tile_zone*4)+bg] = &TileZones[ds_tile_zone];
  		SNESToDS_TileAddress[(((tile_zone+1)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		break;
  	case 4 :
  		SNESToDS_TileAddress[(tile_zone*4)+bg] = &TileZones[ds_tile_zone];
  		SNESToDS_TileAddress[(((tile_zone+1)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		SNESToDS_TileAddress[(((tile_zone+2)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		SNESToDS_TileAddress[(((tile_zone+3)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		break;
  	case 8 :
  		SNESToDS_TileAddress[(tile_zone*4)+bg] = &TileZones[ds_tile_zone];
  		SNESToDS_TileAddress[(((tile_zone+1)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		SNESToDS_TileAddress[(((tile_zone+2)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		SNESToDS_TileAddress[(((tile_zone+3)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		if (mode != 7)
  		SNESToDS_TileAddress[(((tile_zone+4)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		if (mode != 7)
  		SNESToDS_TileAddress[(((tile_zone+5)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		if (mode != 7)
  		SNESToDS_TileAddress[(((tile_zone+6)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		if (mode != 7)
		SNESToDS_TileAddress[(((tile_zone+7)&7)*4)+bg] = &TileZones[ds_tile_zone];
  		break;
  }
}

void     add_tile_2(int tile_addr_base, uint16 *vram_addr, int tilenb)
{
  int		k;
  uint8		*tile_ptr;
  uint32	tile_addr;
  uint32	*VRAM_ptr;

  tile_addr = (tile_addr_base+tilenb*16) & 0xFFFF;
  //VRAM_ptr = ((uint16 *)0x06010000)+tile_addr_base+tilenb*16;
  VRAM_ptr = (uint32*)(vram_addr+tilenb*16);
  tile_ptr = SNESC.VRAM+tile_addr;    

  for (k=0;k<8;k++,tile_ptr+=2)
    {
	  uint32	c;
      c =  bittab[tile_ptr[0x00]];
      c |= bittab[tile_ptr[0x01]]<<1;
	  *VRAM_ptr++ = c;            
    }
    
//  GFX.tiles2b_def[tile_addr/16] = (tile_addr_base>>13)+1;        
  GFX.tiles2b_def[tile_addr/16] |= ZONE_BIT(vram_addr);
}

void     add_tile_4(int tile_addr_base, uint16 *vram_addr, int tilenb)
{
  int		k;
  uint8		*tile_ptr;
  uint32	tile_addr;  
  uint32	*VRAM_ptr;

  tile_addr = (tile_addr_base+tilenb*32) & 0xFFFF;
  tile_ptr = SNESC.VRAM+tile_addr;    
  //VRAM_ptr = ((uint16 *)0x06010000)+tile_addr_base+tilenb*16;
  VRAM_ptr = (uint32*)(vram_addr+(tilenb*16));
  
  for (k=0;k<8;k++,tile_ptr+=2)
    {
	  uint32	c;
      c =  bittab[tile_ptr[0x00]];
      c |= bittab[tile_ptr[0x01]]<<1;
      c |= bittab[tile_ptr[0x10]]<<2;
      c |= bittab[tile_ptr[0x11]]<<3;
	  *VRAM_ptr++ = c;            
    }
  //GFX.tiles4b_def[tile_addr/32] = (tile_addr_base>>13)+1;  
  GFX.tiles4b_def[tile_addr/32] |= ZONE_BIT(vram_addr);     
}


void     add_tile_8(int tile_addr_base, uint16 *vram_addr, int tilenb)
{
  int		a;
  int		k;
  uint32	c1,c2;
  uint8		*tile_ptr;
  uint32	tile_addr;  
  uint32	*VRAM_ptr;

  tile_addr = (tile_addr_base+tilenb*64) & 0xFFFF;
  tile_ptr = SNESC.VRAM+tile_addr;    
  //VRAM_ptr = ((uint16 *)0x06010000)+tile_addr_base+tilenb*32;
  VRAM_ptr = (uint32*)(vram_addr+(tilenb*32));    

  for (k=0;k<8;k++,tile_ptr+=2)
    {
      c1 = c2 = 0;
      if ((a = tile_ptr[0x00]))
        {
          c1 |= bittab8[(a>>4)];
          c2 |= bittab8[(a&0xf)];
        }
      if ((a = tile_ptr[0x01]))
        {
          c1 |= bittab8[(a>>4)]<<1;
          c2 |= bittab8[(a&0xf)]<<1;
        }
      if ((a = tile_ptr[0x10]))
        {
          c1 |= bittab8[(a>>4)]<<2;
          c2 |= bittab8[(a&0xf)]<<2;
        }
      if ((a = tile_ptr[0x11]))
        {
          c1 |= bittab8[(a>>4)]<<3;
          c2 |= bittab8[(a&0xf)]<<3;
        }
      if ((a = tile_ptr[0x20]))
        {
          c1 |= bittab8[(a>>4)]<<4;
          c2 |= bittab8[(a&0xf)]<<4;
        }
      if ((a = tile_ptr[0x21]))
        {
          c1 |= bittab8[(a>>4)]<<5;
          c2 |= bittab8[(a&0xf)]<<5;
        }
      if ((a = tile_ptr[0x30]))
        {
          c1 |= bittab8[(a>>4)]<<6;
          c2 |= bittab8[(a&0xf)]<<6;
        }
      if ((a = tile_ptr[0x31]))
        {
          c1 |= bittab8[(a>>4)]<<7;
          c2 |= bittab8[(a&0xf)]<<7;
        }

		*VRAM_ptr++ = c1;      
		*VRAM_ptr++ = c2;
    }
  //GFX.tiles8b_def[tile_addr/64] = (tile_addr_base>>13)+1;
  GFX.tiles8b_def[tile_addr/64] |= ZONE_BIT(vram_addr);    
}


int		PPU_AddTile2InCache(t_TileZone *tilezone, int addr)
{	
  	if (!NeedFlush2b)
  	{  	
  	  	if (!(GFX.tiles2b_def[addr/16] & 0x80))
  	  	{
  	  		ToUpdate2b[NeedUpdate2b] = addr/16;
  	  		GFX.tiles2b_def[addr/16] |= 0x80;
	  	  	if (++NeedUpdate2b >= (int)(sizeof(ToUpdate2b)/sizeof(ToUpdate2b[0])))
	  	  	{
  		  		GFX.tiles_def[addr/8192] = 0; // Flush all
  		  		NeedFlush2b = 1;
	  	  	}	
  	  	}
  	  	return 1;
  	}
  	return 0;
}

int		PPU_AddTile4InCache(t_TileZone *tilezone, int addr)
{	
  	if (!NeedFlush4b)
  	{		
  	  	//add_tile_4(TileZones[tilezone].base, (addr-TileZones[tilezone].base)/32);
  	  	if (!(GFX.tiles4b_def[addr/32] & 0x80))
  	  	{
  	  		ToUpdate4b[NeedUpdate4b] = addr/32;
  	  		GFX.tiles4b_def[addr/32] |= 0x80;
	  	  	if (++NeedUpdate4b >= (int)(sizeof(ToUpdate4b)/sizeof(ToUpdate4b[0])))
	  	  	{
  		  		GFX.tiles_def[addr/8192] = 0; // Flush all
  		  		NeedFlush4b = 1;
	  	  	}
  	  	}
  	  	return 1; 	  	
  	}
  	return 0; 	
}


__attribute__((section(".itcm")))
void check_tile()
{
  int		addr = (PPU_PORT[0x16]<<1)&0xFFFF;
  GFX.map_def[addr/2048] = 0;
  /* Sprite tiles are converted by draw_sprites(), which runs only when
     the sprite table is dirty. Games that animate a sprite by rewriting its
     tiles in VRAM (same OAM entries) need it too: OBJ name table 1
     (spr_addr_base, 8 KB) and table 2 (8 KB at base + 8 KB + select, as
     add_sprite_tile_4() reads it). */
  if ((uint32)((addr - GFX.spr_addr_base) & 0xFFFF) < 0x2000 ||
      (uint32)((addr - GFX.spr_addr_base - GFX.spr_addr_select - 0x2000) & 0xFFFF) < 0x2000)
  {
  	GFX.Sprites_table_dirty = 1;
  	AT_NOTE_SPR();
  }
  // Check tile zone
/*  if (GFX.tiles2b_def[addr/16])
  {
  	int tilebase = (GFX.tiles2b_def[addr/16] - 1) << 13;
  	add_tile_2(tilebase, (addr-tilebase)/16);
  	return;  	
  }
  if (GFX.tiles4b_def[addr/32])
  {
  	int tilebase = (GFX.tiles4b_def[addr/32] - 1) << 13;
  	add_tile_4(tilebase, (addr-tilebase)/32);
  	return;  	
  }*/
  /* The tile is queued for PPU_updateCache(), which converts it in every DS
     zone that holds it, whatever its depth (mode 0 has four 2 bit BGs, a zone
     can stay from an earlier mode or base). The zones are found by their
     range, not by the slots of the block, one per BG: Star Fox shows its 3D
     picture from $0000 or from $6000 by turns, both zones hold the 8 KB at
     $6000, and the slots name only the last one. The flags may stay only when
     the tile is queued. */
  if ((GFX.tiles_def[addr/8192]>>4) != 0)
  {
  	int		need2 = 0, need4 = 0, leave = 1, k;

  	for (k = 2; k < 8; k++)
  	{
  		t_TileZone *tz = &TileZones[k];

  		if (!tz->depth || (uint32)((addr - tz->base) & 0xFFFF) >= (uint32)tz->depth * 8192)
  			continue;
  		if (tz->depth == 2)
  			need2 = 1;
  		else if (tz->depth == 4)
  			need4 = 1;
  		else
  			leave = 0;	/* 256 colors: not queued, converted again when drawn */
  	}
  	if (need2)
  		leave &= PPU_AddTile2InCache(NULL, addr);
  	if (need4)
  		leave &= PPU_AddTile4InCache(NULL, addr);
  	if ((need2 | need4) && leave)
  		return;
  }
  GFX.tiles2b_def[addr/16] = 0;
  GFX.tiles4b_def[addr/32] = 0;
  GFX.tiles8b_def[addr/64] = 0;
  GFX.tiles_def[addr/8192] = 0;
}

void	PPU_updateCache()
{
	int i;
	
	if (NeedFlush4b)
	{
		for (i = 0; i < NeedUpdate4b; i++)
		{
			GFX.tiles4b_def[ToUpdate4b[i]] = 0;
		}
		NeedFlush4b = NeedUpdate4b = 0;
	}
	
	if (NeedFlush2b)
	{
		for (i = 0; i < NeedUpdate2b; i++)
		{
			GFX.tiles2b_def[ToUpdate2b[i]] = 0;
		}
		NeedFlush2b = NeedUpdate2b = 0;
	}

	/* in every zone that holds the tile, as check_tile() queues it */
	for (i = 0; i < NeedUpdate4b; i++)
	{
		int addr = ToUpdate4b[i]*32, k;

		GFX.tiles4b_def[ToUpdate4b[i]] = 0;
		for (k = 2; k < 8; k++)
		{
			t_TileZone *tz = &TileZones[k];
			uint32 n = ((addr - tz->base) & 0xFFFF) / 32;

			if (tz->depth == 4 && n < 1024)
				add_tile_4(tz->base, tz->DSVRAMAddress, n);
		}
	}
	for (i = 0; i < NeedUpdate2b; i++)
	{
		int addr = ToUpdate2b[i]*16, k;

		GFX.tiles2b_def[ToUpdate2b[i]] = 0;
		for (k = 2; k < 8; k++)
		{
			t_TileZone *tz = &TileZones[k];
			uint32 n = ((addr - tz->base) & 0xFFFF) / 16;

			if (tz->depth == 2 && n < 1024)
				add_tile_2(tz->base, tz->DSVRAMAddress, n);
		}
	}
	
	NeedUpdate4b = 0;
	NeedUpdate2b = 0;	
	
//	memset(&TileZones, 0, sizeof(TileZones));
	PPU_add_tile_address(0);
	PPU_add_tile_address(1);
	PPU_add_tile_address(2);
	PPU_add_tile_address(3);
}


void	PPU_setMap(int i, int j, int tilenb, int bg, int p, int f)
{
  uint16 *map_addr = GFX.DSMapAddress;
  
  if (bg == 2)
  {
/*  if ((PPU_PORT[0x05]&7) == 0)
  	p += bg*2;*/

  	// FIXME : 2 bits palettes here
    p += 8; 
    int mapblock = ((i >> 5) << 10) + ((j >> 5) << 11);  	
    *(map_addr + (i&31) + (j&31)*32 + mapblock) = (tilenb) | (f << 10) | (p << 12);
  }
  else
  {
    if (GFX.map_size[bg] == BG_32x32)
    {
    	*(map_addr + i + j*32) = (tilenb) | (f << 10) | (p << 12);
    }
    else if (GFX.map_size[bg] == BG_32x64)
    {
    	int mapblock = ((j >> 5) << 10);
    	*(map_addr + (i&31) + (j&31)*32 + mapblock) = (tilenb) | (f << 10) | (p << 12);
    }
    else
    {
    	int mapblock = ((i >> 5) << 10) + ((j >> 5) << 11);
    	*(map_addr + (i&31) + (j&31)*32 + mapblock) = (tilenb) | (f << 10) | (p << 12);
    }
  }
}


#define DRAW_TILE(I, J, TILENB, BG, P, F) \
	PPU_setMap(I, J, (TILENB)&1023, BG, P, F) 

/*\
 if (tiles[TILENB][BG][P][F] != NULL) { \
   draw_rle_sprite(buf_screen, tiles[TILENB][BG][P][F], X, Y); \
   if (X > 0xf8 && Y > 0xf8) \
     draw_rle_sprite(buf_screen, tiles[TILENB][BG][P][F], X-0x100, Y-0x100); \
   if (X > 0xf8) draw_rle_sprite(buf_screen, tiles[TILENB][BG][P][F], X-0x100, Y); \
   if (Y > 0xf8) draw_rle_sprite(buf_screen, tiles[TILENB][BG][P][F], X, Y-0x100); \
 }
*/

/* //ori
void update_scroll()
{
   BG0_X0 = PPU_PORT[(0x0D)+(0<<1)];
   BG0_Y0 = PPU_PORT[(0x0E)+(0<<1)]+GFX.YScroll;
   BG1_X0 = PPU_PORT[(0x0D)+(1<<1)];
   BG1_Y0 = PPU_PORT[(0x0E)+(1<<1)]+GFX.YScroll;
   BG2_X0 = PPU_PORT[(0x0D)+(2<<1)];
   BG2_Y0 = PPU_PORT[(0x0E)+(2<<1)]+GFX.BG3YScroll;
   BG3_X0 = PPU_PORT[(0x0D)+(3<<1)];
   BG3_Y0 = PPU_PORT[(0x0E)+(3<<1)]+GFX.BG3YScroll;
}
*/

void update_scroll()
{
   BG0HOFS = PPU_PORT[(0x0D)+(0<<1)];
   BG0VOFS = PPU_PORT[(0x0E)+(0<<1)]+GFX.YScroll;
   BG1HOFS = PPU_PORT[(0x0D)+(1<<1)];
   BG1VOFS = PPU_PORT[(0x0E)+(1<<1)]+GFX.YScroll;
   BG2HOFS = PPU_PORT[(0x0D)+(2<<1)];
   BG2VOFS = PPU_PORT[(0x0E)+(2<<1)]+GFX.BG3YScroll;
   BG3HOFS = PPU_PORT[(0x0D)+(3<<1)];
   BG3VOFS = PPU_PORT[(0x0E)+(3<<1)]+GFX.BG3YScroll;
}

#define ADD_TILE(TILE_BASE, TILENB, BG_MODE) \
  switch (BG_MODE) { \
    case 2 : if (!(GFX.tiles2b_def[TILE_BASE/16+(TILENB)] & 2)) \
  			    add_tile_2(TILE_BASE, TILENB); break; \
    case 4 : if (!GFX.tiles4b_def[TILE_BASE/32+(TILENB)]) \
    			add_tile_4(TILE_BASE, TILENB); break; \
    case 8 : if (!GFX.tiles8b_def[TILE_BASE/64+(TILENB)]) \
    			add_tile_8(TILE_BASE, TILENB); break; \
  }



/*
 * 16x16 tiles: a 64-row (or 64-column) SNES map is 1024 px high (wide), a
 * DS text BG is at most 512 px. Only a 32x32 tile window is drawn; it is
 * moved when the visible area (192 lines, 256 px) gets out of it.
 * Tile16Row/Col: first SNES row/column of the window, per BG.
 */
static int	Tile16Row[4], Tile16Col[4];

/*
 * Scroll range of each BG over the visible lines of the last frame. The
 * scroll registers can change within a frame (IRQ, HDMA), and the plane is
 * often drawn late (deferred draw_screen(), any line of the next frame):
 * the register value at draw time may not be the one shown.
 */
static int	ScrollMin[3][2], ScrollMax[3][2];	/* current frame, [bg][x/y] */
static int	ScrollLMin[3][2], ScrollLMax[3][2];	/* last frame */
IN_DTCM static int	ScrollValid;		/* ScrollL* hold a frame */

static void scroll_range_frame(void)
{
	int bg, k;

	if (ScrollMin[0][0] <= ScrollMax[0][0])	/* something seen */
	{
		memcpy(ScrollLMin, ScrollMin, sizeof(ScrollMin));
		memcpy(ScrollLMax, ScrollMax, sizeof(ScrollMax));
		ScrollValid = 1;
	}
	for (bg = 0; bg < 3; bg++)
		for (k = 0; k < 2; k++)
		{
			ScrollMin[bg][k] = 0x7FFF;
			ScrollMax[bg][k] = -1;
		}
}

static inline void scroll_range_line(void)
{
	int bg;

	for (bg = 0; bg < 3; bg++)
	{
		int x = PPU_PORT[0x0D + 2*bg] & 0x3FF, y = PPU_PORT[0x0E + 2*bg] & 0x3FF;
		if (x < ScrollMin[bg][0]) ScrollMin[bg][0] = x;
		if (x > ScrollMax[bg][0]) ScrollMax[bg][0] = x;
		if (y < ScrollMin[bg][1]) ScrollMin[bg][1] = y;
		if (y > ScrollMax[bg][1]) ScrollMax[bg][1] = y;
	}
}

/* Places a window of 32 cells (16 px) so that it holds cells lo..hi
   (mod 64); returns 1 if it moved. */
static int tile16_fit(int *base, int lo, int hi)
{
	int need = ((hi - lo) & 63) + 1;

	if (need > 32)		/* cannot hold it all: keep the first part */
		need = 32;
	if (((lo - *base) & 63) + need - 1 <= 31)
		return 0;
	*base = (lo - (32 - need) / 2) & 63;
	return 1;
}

static int tile16_window(int bg);

/*
 * The "map already drawn" test of draw_plane_*() does not look at the tile
 * size, and in 16x16 mode it does not set the DS map slot and size back.
 * A game that switches a BG between 8x8 and 16x16 tiles (Yoshi's Island
 * pause screen, BG2) kept a DS map drawn for the other size. Returns 1
 * when the plane must be drawn again.
 */
IN_DTCM static int	Tile16Last[4] = { -1, -1, -1, -1 };

static int plane_check(int bg)
{
	int t16 = (PPU_PORT[0x05] & (0x10 << bg)) != 0;
	int moved = 0;

	if (t16 != Tile16Last[bg])
	{
		Tile16Last[bg] = t16;
		moved = 1;
	}
	if (t16)
	{
		/* 16x16 tiles are shown from a 64x64 copy (map_duplicate4()).
		   W2107-W210A put the plain SNES map back when BGnSC is written
		   while the BG has 8x8 tiles, and the BG may not be drawn then. */
		int ds = GFX.map_slot_ds[bg];
		if (GFX.map_size[bg] != BG_64x64 || ds < 8 ||
		    GFX.map_def[ds] != ((GFX.map_slot[bg] << 3) | 7))
			moved = 1;
		moved |= tile16_window(bg);
	}
	return moved;
}

/* Returns 1 when the window moved: the plane must be drawn again. */
static int tile16_window(int bg)
{
	int sc = PPU_PORT[0x07+bg] & 3;
	int moved = 0;
	int ranged = ScrollValid && bg < 3;

	if (sc & 2)
	{
		int yscroll = (bg == 2) ? GFX.BG3YScroll : GFX.YScroll;
		int y0 = ranged ? ScrollLMin[bg][1] : PPU_PORT[0x0E + 2*bg];
		int y1 = ranged ? ScrollLMax[bg][1] : PPU_PORT[0x0E + 2*bg];
		/* visible rows: 192 lines from the scroll, +yscroll */
		moved |= tile16_fit(&Tile16Row[bg], (y0 + yscroll) >> 4,
		                    (y1 + yscroll + 191) >> 4);
	}
	else if (Tile16Row[bg] != 0)
	{
		Tile16Row[bg] = 0;
		moved = 1;
	}
	if (sc & 1)
	{
		int x0 = ranged ? ScrollLMin[bg][0] : PPU_PORT[0x0D + 2*bg];
		int x1 = ranged ? ScrollLMax[bg][0] : PPU_PORT[0x0D + 2*bg];
		moved |= tile16_fit(&Tile16Col[bg], x0 >> 4, (x1 + 255) >> 4);
	}
	else if (Tile16Col[bg] != 0)
	{
		Tile16Col[bg] = 0;
		moved = 1;
	}
	return moved;
}

/* DS address of the tiles of a BG, NULL when it has no tile zone. The zone is
   missing when the BG was off (CFG.BG_Layer) at the last change of its base. */
static uint16 *PPU_plane_tiles(int bg)
{
  int	z = (GFX.tile_address[bg]>>11)+bg;

  if (SNESToDS_TileAddress[z] == NULL)
  	PPU_add_tile_address(bg);
  return SNESToDS_TileAddress[z] ? SNESToDS_TileAddress[z]->DSVRAMAddress : NULL;
}

//__attribute__((section(".itcm")))
static void	draw_plane_body(int bg, int bg_mode, int nb_tilex, int nb_tiley, int tile_size)
{
  /* mode 0: BG1 takes the DS palettes 8-15, see PPU_set_layout() */
  int		pal1 = BG1_pal8(bg, bg_mode);
  int		i, j, map_address;
  int		tilenb, f, p;  	
  uint16	*map_ptr;
  uint8		*tiles_def = NULL;
  int		def_base = 0, def_mask = 0;
  void	 	(*add_tile)(int tilebase, uint16 *vram_addr, int tilenb) = NULL;
  int 		tile_zone = (GFX.tile_address[bg]>>13);
	
  map_address  = GFX.map_slot[bg]<<11;
  GFX.DSMapAddress = BG3DrawTarget ? BG3DrawTarget : (uint16 *)BG_MAP_RAM(GFX.map_slot_ds[bg]);

  switch (bg_mode) {
  	case 2 :
  		tiles_def = GFX.tiles2b_def; def_base = GFX.tile_address[bg]/16; def_mask = 4095;
  		add_tile = add_tile_2;

	    GFX.tiles_def[(tile_zone+0)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+0)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		GFX.tiles_def[(tile_zone+1)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+1)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		break;
  	case 4 :
  		tiles_def = GFX.tiles4b_def; def_base = GFX.tile_address[bg]/32; def_mask = 2047;
  		add_tile = add_tile_4;

	    GFX.tiles_def[(tile_zone+0)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+0)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		GFX.tiles_def[(tile_zone+1)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+1)&7] |= ((tile_zone+1)<<4)|(1 << bg);
	    GFX.tiles_def[(tile_zone+2)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+2)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		GFX.tiles_def[(tile_zone+3)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+3)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		break;
  	case 8 :
  		tiles_def = GFX.tiles8b_def; def_base = GFX.tile_address[bg]/64; def_mask = 1023;
  		add_tile = add_tile_8;
  		break;
  }

  uint16 *vram_addr = PPU_plane_tiles(bg);
  if (vram_addr == NULL)
  	return;
  uint8 zone_bit = ZONE_BIT(vram_addr);

  if (tile_size == 3)
  {
  	/* 8 px tile mode */
  	map_ptr = (uint16 *)(SNESC.VRAM+map_address);
  	// This look a stupid optimization, but it really speed up this loop

	if (CFG.BG3TilePriority && bg == 2)
	{
		memset(GFX.BG3TilePriority, 0, 32);
	}

  	if (nb_tilex == 32 && nb_tiley == 32)
  	{
  	for (i = 0; i < 32*32; i++)
  	{
  		//tilenb = *map_ptr++;
  		tilenb = map_ptr[i];
  		p = ((tilenb&0x1c00) >> 10) + pal1; f = (tilenb&0xc000) >> 14;
  		if (bg == 2)
  		{
  			if ((tilenb&0x3ff) != 0)
  			{
  			if (tilenb & 0x2000) // priority tile
  				GFX.BG3TilePriority[i/32]++;
  			else
  				GFX.BG3TilePriority[i/32]--;
  			}
  			p += 8; // FIXME: this should be made for all 2 colors bg
  		}
  		tilenb &= 0x3ff;

  		if (!TILE_DEF(tilenb))
  			add_tile(GFX.tile_address[bg], vram_addr, tilenb);
  			
  		//*ds_map_ptr++ = (p << 12)|(f << 10)|tilenb;
  		GFX.DSMapAddress[i] = (p << 12)|(f << 10)|tilenb;
   	}  	
  	} else if (nb_tilex == 64 && nb_tiley == 64)
  	
  	{  		
  	for (i = 0; i < 64*64; i++)
  	{
  		tilenb = map_ptr[i];
  		p = ((tilenb&0x1c00) >> 10) + pal1; f = (tilenb&0xc000) >> 14; tilenb &= 0x3ff;
  		if (!TILE_DEF(tilenb))
  		{ 		
  			add_tile(GFX.tile_address[bg], vram_addr, tilenb);
  		}
  		if (bg == 2)
  			p += 8; // FIXME: 2 colors palette
  		GFX.DSMapAddress[i] = (p << 12)|(f << 10)|tilenb;
  	}
  	}
	
	else if (nb_tilex == 64 && nb_tiley == 32)
  	{
  	for (i = 0; i < 64*32; i++)
  	{
  		tilenb = map_ptr[i];
  		p = ((tilenb&0x1c00) >> 10) + pal1; f = (tilenb&0xc000) >> 14;
  		if (bg == 2)
  		{
  			if ((tilenb&0x3ff) != 0)
  			{  			
  			if (tilenb & 0x2000) // priority tile
  				GFX.BG3TilePriority[i/32]++;
  			else
  				GFX.BG3TilePriority[i/32]--;
  			}
  			p += 8; // FIXME: this should be made for all 2 colors bg
  		}
        tilenb &= 0x3ff;  		
  		if (!TILE_DEF(tilenb))
  			add_tile(GFX.tile_address[bg], vram_addr, tilenb);
  		GFX.DSMapAddress[i] = (p << 12)|(f << 10)|tilenb;
  	}

  	}
	
  	else
  	{
  	for (i = 0; i < 32*64; i++)
  	{
  		tilenb = map_ptr[i];
  		p = ((tilenb&0x1c00) >> 10) + pal1; f = (tilenb&0xc000) >> 14;
  		if (bg == 2)
  		{
  			if ((tilenb&0x3ff) != 0)
  			{  			
  			if (tilenb & 0x2000) // priority tile
  				GFX.BG3TilePriority[i/32]++;
  			else
  				GFX.BG3TilePriority[i/32]--;
  			}
  			p += 8; // FIXME: this should be made for all 2 colors bg
  		}  			
        tilenb &= 0x3ff;   		
  		if (!TILE_DEF(tilenb))
  			add_tile(GFX.tile_address[bg], vram_addr, tilenb);
  		GFX.DSMapAddress[i] = (p << 12)|(f << 10)|tilenb;
  	}

  	}
  }
  else
  {
    /* infamous 16 px tile mode */
    /* The SNES plane can be 1024 px high or wide, the DS one is 512 px:
       draw the 32x32 window chosen by tile16_window(). SNES row/column n
       goes to DS row/column n&31, so the DS wrap shows the right one. */
    int sc = PPU_PORT[0x07+bg] & 3;
    int jj, ii;
    for (jj=0; jj<nb_tiley; jj++) {
      int mapblock;
      j = (jj + Tile16Row[bg]) & 63;
      mapblock = (j >> 5) * ((sc & 1) ? 0x1000 : 0x800);
  	  map_ptr = (uint16 *)(SNESC.VRAM+map_address+(j&31)*64+mapblock);
      j &= 31;
      for (ii=0; ii<nb_tilex; ii++) {
        i = (ii + Tile16Col[bg]) & 63;
        tilenb = map_ptr[(i&31)+((i >> 5) << 10)];
        i &= 31;
        
        p = ((tilenb&0x1c00) >> 10) + pal1; f = (tilenb&0xc000) >> 14; tilenb &= 0x3ff;
        
        /* Each of the four 8x8 tiles is checked: a VRAM write can
           invalidate one of them alone. */
        if (!TILE_DEF(tilenb))
        	add_tile(GFX.tile_address[bg], vram_addr, tilenb);
        if (!TILE_DEF((tilenb+1)&1023))
        	add_tile(GFX.tile_address[bg], vram_addr, (tilenb+1)&1023);
        if (!TILE_DEF((tilenb+16)&1023))
        	add_tile(GFX.tile_address[bg], vram_addr, (tilenb+16)&1023);
        if (!TILE_DEF((tilenb+17)&1023))
        	add_tile(GFX.tile_address[bg], vram_addr, (tilenb+17)&1023);
        
        if (f == 0) 
        {
        	DRAW_TILE(i*2,   j*2,   tilenb,    bg, p, f);
        	DRAW_TILE(i*2+1, j*2,   tilenb+1,  bg, p, f);
        	DRAW_TILE(i*2,   j*2+1, tilenb+16, bg, p, f);
        	DRAW_TILE(i*2+1, j*2+1, tilenb+17, bg, p, f);
        }
        else if (f == 1) // Horizontal 
        {
        	DRAW_TILE(i*2,   j*2,   tilenb+1,    bg, p, f);
        	DRAW_TILE(i*2+1, j*2,   tilenb,  bg, p, f);
        	DRAW_TILE(i*2,   j*2+1, tilenb+17, bg, p, f);
        	DRAW_TILE(i*2+1, j*2+1, tilenb+16, bg, p, f);
        }
        else if (f == 2) // Vertical
        {
        	DRAW_TILE(i*2,   j*2,   tilenb+16,    bg, p, f);
        	DRAW_TILE(i*2+1, j*2,   tilenb+17,  bg, p, f);
        	DRAW_TILE(i*2,   j*2+1, tilenb, bg, p, f);
        	DRAW_TILE(i*2+1, j*2+1, tilenb+1, bg, p, f);
        }
        else // H/V
        {
        	DRAW_TILE(i*2,   j*2,   tilenb+17,    bg, p, f);
        	DRAW_TILE(i*2+1, j*2,   tilenb+16,  bg, p, f);
        	DRAW_TILE(i*2,   j*2+1, tilenb+1, bg, p, f);
        	DRAW_TILE(i*2+1, j*2+1, tilenb, bg, p, f);
        }  
      }
    }
  }
}

/*
 * BG3 priority per tile (mode 1 with $2105 bit 3).
 *
 * On the SNES, that bit puts only the *high* priority tiles of BG3 in front
 * of everything; its low priority tiles stay at the very back. A DS layer
 * has one priority, so when the BG3 map mixes both kinds, the map is split:
 * high tiles stay on the BG3 layer (DS BG2, front), low tiles go to a copy
 * shown by the free DS BG3 layer at the back. Each map keeps a transparent
 * tile where the other one has a tile.
 */
IN_DTCM int		BG3Split = 0;			/* at least one map is split */
IN_DTCM int		BG3SplitCount = 0;		/* splits done (statistics) */
#define BG3_BACK_MARK 0xFE		/* map_def value of the back map blocks */

/* The last BG3 maps drawn. A game can show two of them in one frame by
   writing $2109 between lines (Chrono Trigger: room lighting above, dialog
   box below), so each one has its own back map, and each line takes the
   back map of the BG3 map it shows. */
typedef struct
{
	uint8	used;
	uint8	sc;			/* $2109: map block and size */
	uint8	high;		/* the map has high priority tiles */
	uint8	split;		/* its front and back maps are in use */
	uint8	slot;		/* DS map slot of the back map */
	uint8	blocks;		/* its size, in 2 KiB blocks (0: none) */
} t_BG3Map;

#define BG3_MAPS 2
static t_BG3Map	BG3Maps[BG3_MAPS];
static int		BG3LastMap = 0;		/* entry drawn last, the other one is reused */

#define BG3_MAP_BLOCK(m) (((m)->sc & 0x7C) >> 2)

/* Entry of the BG3 map that $2109 selects now, or NULL. */
static inline t_BG3Map *BG3_map(void)
{
	int sc = PPU_PORT[0x09] & 0x7F, i;

	for (i = 0; i < BG3_MAPS; i++)
		if (BG3Maps[i].used && BG3Maps[i].sc == sc)
			return &BG3Maps[i];
	return NULL;
}

/* Same, when this map is split in two. */
static inline t_BG3Map *BG3_split_map(void)
{
	t_BG3Map *m = (BG3Split && CFG.TilePriorityBG == -1) ? BG3_map() : NULL;

	return (m && m->split) ? m : NULL;
}

static inline int BG3_has_high(void)
{
	t_BG3Map *m = BG3_map();

	return m ? m->high : BG3HasHighPriorityTiles;
}

/* Is the 2 KiB map block 'slot' a map of BG1..BG3, as the SNES map or as
   a duplicate (map_duplicate*)? */
static int BG3_slot_is_map(int slot)
{
	static const uint8 nb[4] = { 1, 2, 2, 4 };
	int bg;

	for (bg = 0; bg < 3; bg++)
	{
		int base = GFX.map_slot[bg], n = nb[PPU_PORT[0x07+bg]&3];

		if (slot >= base && slot < base + n)
			return 1;
		base = GFX.map_slot_ds[bg];
		if (base != GFX.map_slot[bg] && slot >= base && slot < base + 4)
			return 1;
	}
	/* the BG3 maps that $2109 does not select at the moment */
	for (bg = 0; bg < BG3_MAPS; bg++)
	{
		int base = BG3_MAP_BLOCK(&BG3Maps[bg]);

		if (BG3Maps[bg].used && slot >= base && slot < base + nb[BG3Maps[bg].sc&3])
			return 1;
	}
	return 0;
}

/* The back map stays usable while no BG map takes its blocks. A VRAM write
   in a block clears its map_def entry (check_tile), as the SNES can put
   tiles there: that does not touch the DS map, so the mark is put back. */
static int BG3_back_valid(t_BG3Map *m)
{
	int k;

	if (!m->blocks)
		return 0;
	for (k = 0; k < m->blocks; k++)
	{
		int v = GFX.map_def[m->slot+k];

		if ((v != BG3_BACK_MARK && v != 0) || BG3_slot_is_map(m->slot+k))
			return 0;
	}
	for (k = 0; k < m->blocks; k++)
		GFX.map_def[m->slot+k] = BG3_BACK_MARK;
	return 1;
}

static void BG3_back_release(t_BG3Map *m)
{
	int k;

	for (k = 0; k < m->blocks; k++)
		if (GFX.map_def[m->slot+k] == BG3_BACK_MARK)
			GFX.map_def[m->slot+k] = 0;
	m->blocks = 0;
	m->split = 0;
	BG3Split = 0;
	for (k = 0; k < BG3_MAPS; k++)
		BG3Split |= BG3Maps[k].split;
}

/* Forgets a map. If it was split, its front map misses the low priority
   tiles: it is drawn again when it is shown. */
static void BG3_map_drop(t_BG3Map *m)
{
	if (m->split)
		GFX.map_def[BG3_MAP_BLOCK(m)] &= ~(1<<2);
	BG3_back_release(m);
	m->used = 0;
}

/* Before the planes are drawn: drops the split maps that are not usable
   any more, and has BG3 drawn again if nothing is known of its map. */
static void BG3_maps_check(void)
{
	int i;

	if (CFG.TilePriorityBG != -1)
		return;
	for (i = 0; i < BG3_MAPS; i++)
		if (BG3Maps[i].split && ((PPU_PORT[0x05]&7) != 1 || !BG3_back_valid(&BG3Maps[i])))
			BG3_map_drop(&BG3Maps[i]);
	if ((PPU_PORT[0x05]&0x0F) == 0x09 && !BG3_map())
		GFX.map_def[GFX.map_slot[2]] &= ~(1<<2);
}

/* BG3 is about to be drawn: entry of its map, a new one if needed. */
static t_BG3Map *BG3_map_get(void)
{
	t_BG3Map *m = BG3_map();
	int i;

	if (!m)
	{
		/* the same map with another size shares the front map */
		for (i = 0; i < BG3_MAPS; i++)
			if (BG3Maps[i].used && BG3_MAP_BLOCK(&BG3Maps[i]) == GFX.map_slot[2])
			{
				BG3_back_release(&BG3Maps[i]);
				BG3Maps[i].used = 0;
			}
		m = &BG3Maps[(BG3LastMap+1) % BG3_MAPS];
		for (i = 0; i < BG3_MAPS; i++)
			if (!BG3Maps[i].used)
				m = &BG3Maps[i];
		if (m->used)
			BG3_map_drop(m);
		m->used = 1;
		m->sc = PPU_PORT[0x09] & 0x7F;
	}
	BG3LastMap = m - BG3Maps;
	return m;
}

static int BG3_back_alloc(t_BG3Map *m, int blocks)
{
	int i, k;

	if (m->blocks == blocks && BG3_back_valid(m))
		return 1;
	BG3_back_release(m);
	for (i = 8; i + blocks <= 32; i++)
	{
		for (k = 0; k < blocks; k++)
			if (GFX.map_def[i+k] != 0 || BG3_slot_is_map(i+k))
				break;
		if (k == blocks)
		{
			for (k = 0; k < blocks; k++)
				GFX.map_def[i+k] = BG3_BACK_MARK;
			m->slot = i;
			m->blocks = blocks;
			return 1;
		}
	}
	return 0;
}

/* A 2bpp tile of BG3 with no pixel set, converted for the DS; -1 if none. */
static int BG3_blank_tile(uint16 *vram_addr)
{
	int t, k;

	for (t = 0; t < 1024; t++)
	{
		const uint8 *b = SNESC.VRAM + ((GFX.tile_address[2] + t*16) & 0xFFFF);

		for (k = 0; k < 16 && !b[k]; k++)
			;
		if (k == 16)
		{
			add_tile_2(GFX.tile_address[2], vram_addr, t);
			return t;
		}
	}
	return -1;
}

static int     BG3Blank;

/* Before BG3 is drawn: does its map need the split? If so, the back map is
   ready and BG3 is drawn into it (BG3_split_finish moves the high tiles
   to the front map). */
static int BG3_split_prepare(t_BG3Map *m, int nb_tilex, int nb_tiley, int tile_size)
{
	const uint16 *vr = (const uint16 *)SNESC.VRAM;
	int w = (GFX.map_slot[2]<<11)/2;
	int n = nb_tilex*nb_tiley, i, high = 0, low = 0;
	t_TileZone *zone;

	for (i = 0; i < n && !(high && low); i++)
	{
		if (vr[(w + i) & 0x7FFF] & 0x2000) high = 1; else low = 1;
	}
	BG3HasHighPriorityTiles = m->high = high;

	zone = SNESToDS_TileAddress[(GFX.tile_address[2]>>11)+2];
	if ((PPU_PORT[0x05]&0x0F) != 0x09 || !high || !low ||
	    CFG.TilePriorityBG != -1 || zone == NULL ||
	    (tile_size != 3 && (nb_tilex != 32 || nb_tiley != 32)))
		return 0;
	BG3Blank = BG3_blank_tile(zone->DSVRAMAddress);
	if (BG3Blank < 0 || !BG3_back_alloc(m, tile_size == 3 ? n/1024 : 4))
		return 0;
	BG3Blank |= 8 << 12;
	return 1;
}

/* BG3 has been drawn into the back map. Each entry ends up in one map,
   with the blank tile in the other. The front map only ever receives its
   final values: the low tiles never show in front, even for a moment. */
static void BG3_split_finish(t_BG3Map *m, int nb_tilex, int nb_tiley, int tile_size)
{
	const uint16 *vr = (const uint16 *)SNESC.VRAM;
	int w = (GFX.map_slot[2]<<11)/2;
	int n = nb_tilex*nb_tiley, i, j;
	uint16 *front = (uint16 *)BG_MAP_RAM(GFX.map_slot_ds[2]);
	uint16 *back = (uint16 *)BG_MAP_RAM(m->slot);
	uint16 blank = BG3Blank;

	if (tile_size == 3)
	{
		/* 8 px tiles: the DS map has the layout of the SNES map */
		for (i = 0; i < n; i++)
		{
			if (vr[(w + i) & 0x7FFF] & 0x2000)
			{
				front[i] = back[i];
				back[i] = blank;
			}
			else
				front[i] = blank;
		}
	}
	else
	{
		/* 16 px tiles: each SNES entry gives 2x2 entries of a 64x64 DS map
		   (see PPU_setMap) */
		for (j = 0; j < 32; j++)
			for (i = 0; i < 32; i++)
			{
				int hi = vr[(w + j*32 + i) & 0x7FFF] & 0x2000;
				int y, x;

				for (y = j*2; y < j*2+2; y++)
					for (x = i*2; x < i*2+2; x++)
					{
						int d = (x&31) + (y&31)*32 + ((x>>5)<<10) + ((y>>5)<<11);

						if (hi)
						{
							front[d] = back[d];
							back[d] = blank;
						}
						else
							front[d] = blank;
					}
			}
	}
	m->split = 1;
	BG3Split = 1;
	BG3SplitCount++;
}

/* Is a tile of BG1 all transparent? (bpp = 2, 4 or 8) */
static int BG1_tile_empty(int tilenb, int bpp)
{
	const uint32 *t = (const uint32 *)(SNESC.VRAM +
		((GFX.tile_address[0] + (tilenb & 1023)*8*bpp) & 0xFFFF));
	int k;

	for (k = 0; k < 2*bpp; k++)
		if (t[k])
			return 0;
	return 1;
}

/* Sets BG1AllHigh: BG1 has high priority tiles and no visible low one. */
static void BG1_scan_priority(int bg_mode, int nb_tilex, int nb_tiley, int tile_size)
{
	const uint16 *vr = (const uint16 *)SNESC.VRAM;
	int w = (GFX.map_slot[0]<<11)/2;
	int n = nb_tilex*nb_tiley, i, high = 0;

	BG1AllHigh = 0;
	for (i = 0; i < n; i++)
	{
		int e = vr[(w + i) & 0x7FFF], t = e & 0x3FF;

		if (e & 0x2000)
		{
			high = 1;
			continue;
		}
		if (!BG1_tile_empty(t, bg_mode))
			return;
		if (tile_size != 3 && (!BG1_tile_empty(t+1, bg_mode) ||
		    !BG1_tile_empty(t+16, bg_mode) || !BG1_tile_empty(t+17, bg_mode)))
			return;
	}
	BG1AllHigh = high;
}

void	draw_plane(int bg, int bg_mode, int nb_tilex, int nb_tiley, int tile_size)
{
  t_BG3Map *m;

  if (bg != 2)
  {
    if (bg == 0)
    {
      int old = BG1AllHigh;

      BG1_scan_priority(bg_mode, nb_tilex, nb_tiley, tile_size);
      if (BG1AllHigh != old)
        GFX.Sprites_table_dirty = 1;	/* their priority depends on it */
    }
    draw_plane_body(bg, bg_mode, nb_tilex, nb_tiley, tile_size);
    return;
  }
  m = BG3_map_get();
  if (BG3_split_prepare(m, nb_tilex, nb_tiley, tile_size))
  {
    BG3DrawTarget = (uint16 *)BG_MAP_RAM(m->slot);
    draw_plane_body(bg, bg_mode, nb_tilex, nb_tiley, tile_size);
    BG3DrawTarget = NULL;
    BG3_split_finish(m, nb_tilex, nb_tiley, tile_size);
  }
  else
  {
    BG3_back_release(m);
    draw_plane_body(bg, bg_mode, nb_tilex, nb_tiley, tile_size);
  }
}

void	draw_plane_withpriority(int bg, int bg_mode, int nb_tilex, int nb_tiley, int tile_size)
{
  int		pal1 = BG1_pal8(bg, bg_mode);
  int		i, map_address;
  int		tilenb, f, p, pr;  	
  uint16	*map_ptr;
  uint16	*ds_map_ptr1, *ds_map_ptr2;
  uint8		*tiles_def = NULL;
  int		def_base = 0, def_mask = 0;
  void	 	(*add_tile)(int tilebase, uint16 *vram_addr, int tilenb) = NULL;
  int 		tile_zone = (GFX.tile_address[bg]>>13);
	
  map_address  = GFX.map_slot[bg]<<11;
  ds_map_ptr1 = (uint16 *)BG_MAP_RAM(GFX.map_slot_ds[bg]); // main layer for high priority tile
  ds_map_ptr2 = (uint16 *)BG_MAP_RAM(GFX.map_slot_ds[3]); // back layer for low priority tile
  
  switch (bg_mode) {
  	case 2 : 
  		tiles_def = GFX.tiles2b_def; def_base = GFX.tile_address[bg]/16; def_mask = 4095;
  		add_tile = add_tile_2;

	    GFX.tiles_def[(tile_zone+0)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+0)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		GFX.tiles_def[(tile_zone+1)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+1)&7] |= ((tile_zone+1)<<4)|(1 << bg);  
  		break;
  	case 4 : 
  		tiles_def = GFX.tiles4b_def; def_base = GFX.tile_address[bg]/32; def_mask = 2047;
  		add_tile = add_tile_4;

	    GFX.tiles_def[(tile_zone+0)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+0)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		GFX.tiles_def[(tile_zone+1)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+1)&7] |= ((tile_zone+1)<<4)|(1 << bg);  
	    GFX.tiles_def[(tile_zone+2)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+2)&7] |= ((tile_zone+1)<<4)|(1 << bg);
  		GFX.tiles_def[(tile_zone+3)&7] &= 0xF;
  		GFX.tiles_def[(tile_zone+3)&7] |= ((tile_zone+1)<<4)|(1 << bg);  
  		break;
  	case 8 : 
  		tiles_def = GFX.tiles8b_def; def_base = GFX.tile_address[bg]/64; def_mask = 1023;
  		add_tile = add_tile_8;		
  		break;
  }

  uint16 *vram_addr = PPU_plane_tiles(bg);
  if (vram_addr == NULL)
  	return;
  uint8 zone_bit = ZONE_BIT(vram_addr);
  		
  if (tile_size != 3)
  	return;
	
	//discard any VRAM writes that aren't handled correctly by the emu
	if(isValidMap((uint32)(uint16 *)vram_addr) == false){
		return;
	}
	
  	/* 8 px tile mode */
  	map_ptr = (uint16 *)(SNESC.VRAM+map_address);

  	for (i = nb_tilex*nb_tiley; i >= 0; i--)
  	{
  		tilenb = map_ptr[i];
  		p = ((tilenb&0x1c00) >> 10) + pal1; f = (tilenb&0xc000) >> 14;
  		pr = (tilenb&0x2000);
  	    tilenb &= 0x3ff;
  		if (!TILE_DEF(tilenb))
  			add_tile(GFX.tile_address[bg], vram_addr, tilenb);
  			
  		if (pr) // High priority
  		{
  			// Put in the regular layer
  			ds_map_ptr1[i] = (p << 12)|(f << 10)|tilenb;
  			ds_map_ptr2[i] = CFG.Debug2; // FIXME: replace by the empty tile
  		} else // Low priority
  		{
  			// Put in the back layer
  			ds_map_ptr2[i] = (p << 12)|(f << 10)|tilenb;
  			ds_map_ptr1[i] = CFG.Debug2; // FIXME: replace by the empty tile
  		}
   	}  	
}



int		map_duplicate(int snes_block)
{
	int	i;
	for (i = 8; i < 32; i++)
	{
		if (GFX.map_def[i] == ((snes_block<<3) | 7))
			return i;
	}
	for (i = 8; i < 32; i++)
	{
		if (GFX.map_def[i] == 0)
		{
			GFX.map_def[i] = ((snes_block<<3) | 7);  
			return i;		
		}
	}
	return 0;
}

int		map_duplicate2(int snes_block)
{
	int	i;
	for (i = 8; i < 32; i++)
	{
		if (GFX.map_def[i+0] == ((snes_block<<3) | 7))
			return i;
	}
	for (i = 8; i < 32; i++)
	{
		if (GFX.map_def[i+0] == 0 && GFX.map_def[i+1] == 0)
		{
			GFX.map_def[i+0] = GFX.map_def[i+1] = ((snes_block<<3) | 7);  
			return i;		
		}
	}
	return 0;	    
}

/*
 * Get 4 empty blocks in MAP VRAM for this infamous 16 pixels tile  mode
 */
int		map_duplicate4(int snes_block)
{
	int	i;
	for (i = 8; i < 32; i++)
	{
		if (GFX.map_def[i+0] == ((snes_block<<3) | 7))
			return i;
	}
	for (i = 8; i < 32; i++)
	{
		if (GFX.map_def[i+0] == 0 && GFX.map_def[i+1] == 0 &&
		    GFX.map_def[i+2] == 0 && GFX.map_def[i+3] == 0)
		{
			GFX.map_def[i+0] = GFX.map_def[i+1] = GFX.map_def[i+2] = GFX.map_def[i+3] =
				((snes_block<<3) | 7);  
			return i;		
		}
	}
	return 0;
}


/* Were the tiles of the plane converted since they last changed?
   draw_plane_body() marks every 8 KB block of the base (two of them for 4
   colors, four for 16) and check_tile() clears the mark of a block whose
   tile changed, when the tile is not queued. Only the first block was
   checked: Star Fox sends its 21 KB picture to three blocks, more tiles than
   the queue holds, and those of the other blocks were not converted. */
static inline int plane_tiles_drawn(int bg, int bg_mode)
{
	int	z = GFX.tile_address[bg] >> 13;
	int	n = bg_mode == 4 ? 4 : bg_mode == 2 ? 2 : 1;
	int	k;

	for (k = 0; k < n; k++)
		if (!(GFX.tiles_def[(z + k) & 7] & (1 << bg)))
			return 0;
	return 1;
}

void draw_plane_32_30(unsigned char bg, unsigned char bg_mode)
{
  int nb_tilex, nb_tiley;
  int tile_size;
  int moved = plane_check(bg);
  if (!moved && (GFX.map_def[GFX.map_slot[bg]] & (1<<bg)) &&
  	  plane_tiles_drawn(bg, bg_mode))
  {
  	if (!(PPU_PORT[0x05]&(0x10 << bg)))
  	{
#if 0  		
  	if (bg == 2 /*&& 
  		(GFX.map_slot[2] == GFX.map_slot[0] || GFX.map_slot[1] == GFX.map_slot[0])*/)
  	{
  		GFX.map_slot_ds[bg] = map_duplicate(GFX.map_slot[bg]);
  	}
  	else
#endif  	
  		GFX.map_slot_ds[bg] = GFX.map_slot[bg];
  		GFX.map_size[bg] = BG_32x32;
  	}   		
  	return;
  }
  GFX.map_def[GFX.map_slot[bg]] |= (1 << bg);
  
/*  int tile_zone = (GFX.tile_address[bg]>>13);
  GFX.tiles_def[(tile_zone+0)&7] &= 0xF;
  GFX.tiles_def[(tile_zone+0)&7] |= (GFX.tile_address[bg]>>9)|(1 << bg);
  GFX.tiles_def[(tile_zone+1)&7] &= 0xF;
  GFX.tiles_def[(tile_zone+1)&7] |= (GFX.tile_address[bg]>>9)|(1 << bg);*/
  
  if (PPU_PORT[0x05]&(0x10 << bg)) {
  	GFX.map_slot_ds[bg] = map_duplicate4(GFX.map_slot[bg]);
  	GFX.map_size[bg] = BG_64x64;
  	nb_tilex = 32; nb_tiley = 32;
    tile_size = 4;
  } else {
#if 0  	
  	if (bg == 2 /*&& 
  		(GFX.map_slot[2] == GFX.map_slot[0] || GFX.map_slot[1] == GFX.map_slot[0])*/)
  	{
  		GFX.map_slot_ds[bg] = map_duplicate(GFX.map_slot[bg]);
  	}
  	else	
#endif
	GFX.map_slot_ds[bg] = GFX.map_slot[bg];
  	if (CFG.TilePriorityBG == bg)
  		GFX.map_slot_ds[3] = map_duplicate2(GFX.map_slot[bg]);  		
  	GFX.map_size[bg] = BG_32x32;
  	nb_tilex = 32; nb_tiley = 32;
    tile_size = 3;
  }

  if (CFG.TilePriorityBG == bg)
  	draw_plane_withpriority(bg, bg_mode, nb_tilex, nb_tiley, tile_size);
  else
  draw_plane(bg, bg_mode, nb_tilex, nb_tiley, tile_size); 
}

void draw_plane_64_30(unsigned char bg, unsigned char bg_mode)
{
  int 	nb_tilex, nb_tiley;
  int	tile_size;
  int moved = plane_check(bg);
  if (!moved && (GFX.map_def[GFX.map_slot[bg]]   & (1<<bg)) &&
  	  (GFX.map_def[GFX.map_slot[bg]+1] & (1<<bg)) &&
  	  plane_tiles_drawn(bg, bg_mode))
  {
  	if (!(PPU_PORT[0x05]&(0x10 << bg)))
  	{
  		GFX.map_slot_ds[bg] = GFX.map_slot[bg];  		
  		GFX.map_size[bg] = BG_64x32;
  	}
  	return;
  }
  GFX.map_def[GFX.map_slot[bg]] |= (1 << bg);
  GFX.map_def[GFX.map_slot[bg]+1] |= (1 << bg);
  
  //GFX.tiles_def[GFX.tile_address[bg]>>13] |= (1 << bg);
/*  int tile_zone = (GFX.tile_address[bg]>>13);
  GFX.tiles_def[(tile_zone+0)&7] &= 0xF;
  GFX.tiles_def[(tile_zone+0)&7] |= (GFX.tile_address[bg]>>9)|(1 << bg);
  GFX.tiles_def[(tile_zone+1)&7] &= 0xF;
  GFX.tiles_def[(tile_zone+1)&7] |= (GFX.tile_address[bg]>>9)|(1 << bg);*/
  
  if (PPU_PORT[0x05]&(0x10 << bg)) {
  	GFX.map_slot_ds[bg] = map_duplicate4(GFX.map_slot[bg]);
  	GFX.map_size[bg] = BG_64x64;
  	nb_tilex = 32; nb_tiley = 32;
    tile_size = 4; 
  } else {
  	GFX.map_slot_ds[bg] = GFX.map_slot[bg];
  	if (CFG.TilePriorityBG == bg)
  		GFX.map_slot_ds[3] = map_duplicate2(GFX.map_slot[bg]);
  	GFX.map_size[bg] = BG_64x32;
  	nb_tilex = 64; nb_tiley = 32;
    tile_size = 3;
  }  
  
  
  if (CFG.TilePriorityBG == bg)
  	draw_plane_withpriority(bg, bg_mode, nb_tilex, nb_tiley, tile_size);
  else
  	draw_plane(bg, bg_mode, nb_tilex, nb_tiley, tile_size); 
}

void draw_plane_32_60(unsigned char bg, unsigned char bg_mode)
{
  int 	nb_tilex, nb_tiley;
  int	tile_size;
  int moved = plane_check(bg);

  if (!moved && (GFX.map_def[GFX.map_slot[bg]]   & (1<<bg)) &&
  	  (GFX.map_def[GFX.map_slot[bg]+1] & (1<<bg)) && 
  	  plane_tiles_drawn(bg, bg_mode))
  {
  	if (!(PPU_PORT[0x05]&(0x10 << bg)))
  	{
  		GFX.map_slot_ds[bg] = GFX.map_slot[bg];
  		GFX.map_size[bg] = BG_32x64;
  	}
  	return;
  }
  GFX.map_def[GFX.map_slot[bg]] |= (1 << bg);
  GFX.map_def[GFX.map_slot[bg]+1] |= (1 << bg);
  
/*  int tile_zone = (GFX.tile_address[bg]>>13);
  GFX.tiles_def[(tile_zone+0)&7] &= 0xF;
  GFX.tiles_def[(tile_zone+0)&7] |= (GFX.tile_address[bg]>>9)|(1 << bg);
  GFX.tiles_def[(tile_zone+1)&7] &= 0xF;
  GFX.tiles_def[(tile_zone+1)&7] |= (GFX.tile_address[bg]>>9)|(1 << bg);*/  
  //GFX.tiles_def[GFX.tile_address[bg]>>13] |= (1 << bg);

  if (PPU_PORT[0x05]&(0x10 << bg)) {
  	GFX.map_slot_ds[bg] = map_duplicate4(GFX.map_slot[bg]);
  	GFX.map_size[bg] = BG_64x64;
  	nb_tilex = 32; nb_tiley = 32;
    tile_size = 4; 
  } else {
  	GFX.map_slot_ds[bg] = GFX.map_slot[bg];
  	GFX.map_size[bg] = BG_32x64;
  	nb_tilex = 32; nb_tiley = 64;
    tile_size = 3;
  }  
  
  draw_plane(bg, bg_mode, nb_tilex, nb_tiley, tile_size); 
}

void draw_plane_64_60(unsigned char bg, unsigned char bg_mode)
{
  int 	nb_tilex, nb_tiley;
  int	tile_size;
  int moved = plane_check(bg);

  if (!moved && (GFX.map_def[GFX.map_slot[bg]]   & (1<<bg)) &&
  	  (GFX.map_def[GFX.map_slot[bg]+1] & (1<<bg)) && 
  	  (GFX.map_def[GFX.map_slot[bg]+2] & (1<<bg)) &&
  	  (GFX.map_def[GFX.map_slot[bg]+3] & (1<<bg)) &&
  	  plane_tiles_drawn(bg, bg_mode))
  {
  	if (!(PPU_PORT[0x05]&(0x10 << bg)))
  	{
  		GFX.map_slot_ds[bg] = GFX.map_slot[bg];
  		GFX.map_size[bg] = BG_64x64;
  	}
  	return;
  }
  
  GFX.map_def[GFX.map_slot[bg]] |= (1 << bg);
  GFX.map_def[GFX.map_slot[bg]+1] |= (1 << bg);
  GFX.map_def[GFX.map_slot[bg]+2] |= (1 << bg);
  GFX.map_def[GFX.map_slot[bg]+3] |= (1 << bg);

  if (GFX.map_slot[bg] > 28)
  {
  	// BG overflow
  	return;	
  }


//  GFX.tiles_def[GFX.tile_address[bg]>>13] |= (1 << bg);  

  if (PPU_PORT[0x05]&(0x10 << bg)) {
  	GFX.map_slot_ds[bg] = map_duplicate4(GFX.map_slot[bg]);
  	GFX.map_size[bg] = BG_64x64;
  	nb_tilex = 32; nb_tiley = 32;
    tile_size = 4; 
  } else {
  	GFX.map_slot_ds[bg] = GFX.map_slot[bg];
  	GFX.map_size[bg] = BG_64x64;
  	nb_tilex = 64; nb_tiley = 64;
    tile_size = 3;
  }  
  
  draw_plane(bg, bg_mode, nb_tilex, nb_tiley, tile_size);  
}

void PPU_set_sprites_bank(int bank)
{
	int	i;
	if (bank == 1)
	{
		for (i = 0; i < 128; i++)
			OAM[i*4+2] |= (1<<4);
	} else
	{
		for (i = 0; i < 128; i++)
			OAM[i*4+2] &= ~(1<<4);
	}
}

void draw_sprites(/*unsigned char pf*/)
{
	int i, x, y;
	int spr_size;
	t_OAM_entry sprite;

	//  memset(GFX.spr_cnt, 0, 240); 

	if (GFX.HighestSprite == 0)
		i = 127;
	else
		i = GFX.HighestSprite-1;

	((uint32 *)&sprite)[0] = 0;
	((uint32 *)&sprite)[1] = 0;
	while (1)
	{
		if ((GFX.spr_info[i].pos_y < 224 || GFX.spr_info[i].pos_y > 240) &&
			((uint32 *)GFX.spr_info)[i])
		 /*(GFX.spr_info[i].pos_x || GFX.spr_info[i].pos_y || GFX.spr_info[i].fst_tile
		 || GFX.spr_info[i].palette || GFX.spr_info[i].flip))*/
		{
			sprite.X = GFX.spr_info[i].pos_x+SPRITE_ADD_X(i);
			if (CFG.Scaled)
			{
				if (CFG.Scaled == 2) // Full screen
				{
					sprite.rot_data = 1;
					sprite.rot_data2 = GFX.spr_info[i].flip;					
					sprite.Y = GFX.spr_info[i].pos_y*192/224; // doesn't seem okay
				}
				else // Half scaling : no sprite squishing
				{
					sprite.flip = GFX.spr_info[i].flip;
					sprite.Y = (GFX.spr_info[i].pos_y-8)*192/208; // doesn't seem okay
				}
			}
			else
			{
				sprite.flip = GFX.spr_info[i].flip;
				sprite.Y = GFX.spr_info[i].pos_y-GFX.YScroll+1; // +1 seems okay
			}
			sprite.tile_index = CONVERT_SPR_TILE(GFX.spr_info[i].fst_tile)+(GFX.spr_bank<<4);
			
			sprite.palette = GFX.spr_info[i].palette;
			sprite.pr = CFG.SpritePr[GFX.spr_info[i].pf_priority];
			/* BG1 moved to DS priority 0 (BG1AllHigh): the priority 3
			   sprites stay in front of it */
			if (GFX.spr_info[i].pf_priority == 3 && BG1AllHigh &&
			    CFG.LayersConf == 0 && CFG.TilePriorityBG == -1 &&
			    !(PPU_PORT[0x05]&8))
				sprite.pr = 0;
			/* BG2 moved to DS priority 0 (BG2Front): the same */
			if (GFX.spr_info[i].pf_priority == 3 && BG2Front &&
			    CFG.LayersConf == 0 && CFG.TilePriorityBG == -1)
				sprite.pr = 0;
			/* BG3 in front of everything (BG3H > OBJ3 > BG1H > BG2H >
			   OBJ2): BG1 cannot move up, the priority 2 sprites go
			   behind it (fence of Super Castlevania IV, level 1) */
			if (GFX.spr_info[i].pf_priority == 2 && BG1AllHigh && sprite.pr == 1 &&
			    CFG.LayersConf == 0 && CFG.TilePriorityBG == -1 &&
			    (PPU_PORT[0x05]&0x0F) == 0x09)
				sprite.pr = 2;

			spr_size = GFX.spr_info_ext[i>>2]&(1<<((i&0x3)<<1)+1);

			switch (PPU_PORT[0x01]>>5)
			{
			case 0x00:
				if (spr_size)
				{
					sprite.size = 1;
					for (y = 0; y < 2; y++)
						for (x = 0; x < 2; x++)
							draw_tile_sprite(i, x, y, 8);
				}
				else
				{
					sprite.size = 0;
					draw_tile_sprite(i, 0, 0, 0);
				}
				break;
			case 0x01:
				if (spr_size)
				{
					sprite.size = 2;
					for (y = 0; y < 4; y++)
						for (x = 0; x < 4; x++)
							draw_tile_sprite(i, x, y, 24);
				}
				else
				{
					sprite.size = 0;
					draw_tile_sprite(i, 0, 0, 0);
				}
				break;
			case 0x02:
				if (spr_size)
				{
					sprite.size = 3;
					for (y = 0; y < 8; y++)
						for (x = 0; x < 8; x++)
							draw_tile_sprite(i, x, y, 56);
				}
				else
				{
					sprite.size = 0;
					draw_tile_sprite(i, 0, 0, 0);
				}
				break;
			case 0x03:
				if (spr_size)
				{
					sprite.size = 2;
					for (y = 0; y < 4; y++)
						for (x = 0; x < 4; x++)
							draw_tile_sprite(i, x, y, 24);
				}
				else
				{
					sprite.size = 1;
					for (y = 0; y < 2; y++)
						for (x = 0; x < 2; x++)
							draw_tile_sprite(i, x, y, 8);
				}
				break;
			case 0x04:
				if (spr_size)
				{
					sprite.size = 3;
					for (y = 0; y < 8; y++)
						for (x = 0; x < 8; x++)
							draw_tile_sprite(i, x, y, 56);
				}
				else
				{
					sprite.size = 1;
					for (y = 0; y < 2; y++)
						for (x = 0; x < 2; x++)
							draw_tile_sprite(i, x, y, 8);
				}
				break;
			case 0x05:
				if (spr_size)
				{
					sprite.size = 3;
					for (y = 0; y < 8; y++)
						for (x = 0; x < 8; x++)
							draw_tile_sprite(i, x, y, 56);
				}
				else
				{
					sprite.size = 2;
					for (y = 0; y < 4; y++)
						for (x = 0; x < 4; x++)
							draw_tile_sprite(i, x, y, 24);
				}
				break;
			}
			((uint32 *)OAM)[i*2] = ((uint32 *)&sprite)[0];
			((uint32 *)OAM)[i*2+1] = ((uint32 *)&sprite)[1];

		}
		else
		{
			((uint32 *)OAM)[i*2] = 0x0200;
			((uint32 *)OAM)[i*2+1] = 0;
		}
	
		i--;
		if (i == GFX.HighestSprite-1)
			break;
		if (i == -1)
			i = 127;
	}
	
	// Set scaling matrix
	if (CFG.Scaled == 1) // Half scaling
	{
		// Pa (X scale)
		OAM[3] = 0x0100;
		// Pd (Y scale) : 192/224
		//OAM[15] = 0x012A;
		OAM[15] = 0x0110;
		// H FLIP
		OAM[16+3] = 0xFF01;
		//OAM[16+15] = 0x012A;
		OAM[16+15] = 0x0110;
		// V FLIP
		OAM[32+3] = 0x0100;
		//OAM[32+15] = 0xFED6;
		OAM[32+15] = 0xFEF1;
		// H + V FLIP
		OAM[48+3] = 0xFF01;
		//OAM[48+15] = 0xFED6;
		OAM[48+15] = 0xFEF1;
	}
	else // Full scaling
	{
		// Pa (X scale)
		OAM[3] = 0x0100;
		// Pd (Y scale) : 192/224
		//OAM[15] = 0x012A;
		OAM[15] = 0x0120;
		// H FLIP
		OAM[16+3] = 0xFF01;
		//OAM[16+15] = 0x012A;
		OAM[16+15] = 0x0120;
		// V FLIP
		OAM[32+3] = 0x0100;
		//OAM[32+15] = 0xFED6;
		OAM[32+15] = 0xFEE0;
		// H + V FLIP
		OAM[48+3] = 0xFF01;
		//OAM[48+15] = 0xFED6;
		OAM[48+15] = 0xFEE0;
	}
}

#define DRAW_PLANE(BG, BG_MODE) \
  switch(PPU_PORT[0x07+BG]&3) { \
    case 0: { draw_plane_32_30(BG, BG_MODE); } break; \
    case 1: { draw_plane_64_30(BG, BG_MODE); } break; \
    case 2: { draw_plane_32_60(BG, BG_MODE); } break; \
    case 3: { draw_plane_64_60(BG, BG_MODE); } break; \
  }

/* BGs shown on at least one line of the frame, $212C | $212D. The drawing can
   start at any line: a BG that the game shows on a part of the screen only
   (Donkey Kong Country, player menu) was not converted when the drawing always
   started outside of this part, and kept its old picture. */
IN_DTCM static uint8	LayersNow, LayersBefore;	/* this frame so far, last frame */

static inline void Layers_line(void)
{
	static int	last;

	if (SNES.V_Count < last)
	{
		LayersBefore = LayersNow;
		LayersNow = 0;
	}
	last = SNES.V_Count;
	LayersNow |= PPU_PORT[0x2C] | PPU_PORT[0x2D];
}

/* Map rows of BG1 and BG2 shown on the mode 0 lines, see BG2Front */
static inline void mode0_rows_line(void)
{
	static int	last;
	int			bg;

	if (SNES.V_Count < last)
	{
		memcpy(Mode0RowsLast, Mode0Rows, sizeof(Mode0Rows));
		memset(Mode0Rows, 0, sizeof(Mode0Rows));
		ModesLast = ModesNow;
		ModesNow = 0;
	}
	last = SNES.V_Count;
	ModesNow |= 1 << (PPU_PORT[0x05]&7);
	if ((PPU_PORT[0x05]&7) != 0)
		return;
	for (bg = 0; bg < 2; bg++)
		if ((PPU_PORT[0x2C] | PPU_PORT[0x2D]) & (1<<bg))
		{
			int sh = (PPU_PORT[0x05] & (0x10<<bg)) ? 4 : 3;
			int row = ((SNES.V_Count + PPU_PORT[0x0E + 2*bg]) >> sh) &
					  ((PPU_PORT[0x07+bg] & 2) ? 63 : 31);

			Mode0Rows[bg][row>>5] |= 1u << (row&31);
		}
}

/* Is a 2bpp tile of a BG all transparent? */
static int tile2_empty(int bg, int t)
{
	const uint32 *p = (const uint32 *)(SNESC.VRAM +
		((GFX.tile_address[bg] + (t & 1023)*16) & 0xFFFF));

	return !(p[0] | p[1] | p[2] | p[3]);
}

/* Mode 0: the tiles on the given map rows of a BG. Bit 0: a visible tile
   with the priority bit, bit 1: a visible tile without it. */
static int mode0_rows_tiles(int bg, const uint32 *rows)
{
	const uint8	*vr = SNESC.VRAM;
	int			sc = PPU_PORT[0x07+bg] & 3, t16 = (PPU_PORT[0x05] & (0x10<<bg)) != 0;
	int			base = GFX.map_slot[bg] << 11, row, col, found = 0;

	for (row = 0; row < 64; row++)
	{
		if (!(rows[row>>5] & (1u << (row&31))))
			continue;
		for (col = 0; col < ((sc & 1) ? 64 : 32); col++)
		{
			int a = base + (row&31)*64 + (col&31)*2 + ((col>>5) ? 0x800 : 0) +
					((row>>5) ? ((sc & 1) ? 0x1000 : 0x800) : 0);
			int e = vr[a & 0xFFFF] | (vr[(a+1) & 0xFFFF] << 8), t = e & 0x3FF;
			int bit = (e & 0x2000) ? 1 : 2;

			if (found & bit)
				continue;
			if (!tile2_empty(bg, t) || (t16 && (!tile2_empty(bg, t+1) ||
				!tile2_empty(bg, t+16) || !tile2_empty(bg, t+17))))
			{
				found |= bit;
				if (found == 3)
					return 3;
			}
		}
	}
	return found;
}

static void BG2Front_update(void)
{
	int	old = BG2Front;

	BG2Front = 0;
	if ((PPU_PORT[0x05]&7) == 0)
	{
		uint32 r1[2], r2[2];
		int k;

		for (k = 0; k < 2; k++)
		{
			r1[k] = Mode0Rows[0][k] | Mode0RowsLast[0][k];
			r2[k] = Mode0Rows[1][k] | Mode0RowsLast[1][k];
		}
		BG2Front = !(mode0_rows_tiles(0, r1) & 1) && mode0_rows_tiles(1, r2) == 1;
	}
	if (BG2Front != old)
		GFX.Sprites_table_dirty = 1;	/* their priority depends on it */
}

static inline uint32 Layers_shown(void)
{
	return LayersBefore | LayersNow | PPU_PORT[0x2C] | PPU_PORT[0x2D];
}

void renderMode1(NB_BG, MODE_1, MODE_2, MODE_3, MODE_4)
{
   uint32 SB;

   BG3_maps_check();
   if (CFG.LayersConf == 0 && CFG.TilePriorityBG == -1)
     BG2Front_update();
   {
     /* the palettes of the BG1 map change (BG1_pal8): draw it again */
     static int pal8;
     int now = BG1_pal8(0, PPU_get_bgmode(PPU_PORT[0x05]&7, 0));

     if (now != pal8)
       GFX.map_def[GFX.map_slot[0]] &= ~1;
     pal8 = now;
   }

   SB = Layers_shown()&CFG.BG_Layer&((1<<NB_BG)-1);
   
   if ((SB&0x08)) {
    DRAW_PLANE(3, MODE_4);
  }
  if ((SB&0x04)) {
    DRAW_PLANE(2, MODE_3);
  }
  if ((SB&0x02)) {
    DRAW_PLANE(1, MODE_2);
  }
  if ((SB&0x01)) {
    DRAW_PLANE(0, MODE_1);
  }  	
}

void renderMode3(MODE_1, MODE_2)
{
  uint32 SB = Layers_shown()&CFG.BG_Layer&((1<<2)-1);

  if ((SB&0x02)) {
    DRAW_PLANE(1, MODE_2);
  }
  if ((SB&0x01)) {
    DRAW_PLANE(0, MODE_1);
  }
}

// FIXME: in mode 0 each BG should have its own palettes
void PPU_RenderLineMode1(uint32 NB_BG, uint32 MODE_1, uint32 MODE_2, uint32 MODE_3, uint32 MODE_4, 
						 t_GFX_lineInfo *l)
{
  uint32 	order[4] = { 3, 3, 3, 3 };
  uint32	SB;
  t_BG3Map	*split = BG3_split_map();
  
  if (CFG.LayersConf == 0)
  {
  int BG3TilePriority = 1;  	 
  if (CFG.BG3TilePriority)
  {
  	if (GFX.map_size[2] == BG_32x32)
   		BG3TilePriority = GFX.BG3TilePriority[((SNES.V_Count+PPU_PORT[0x12])/8)&31];
   	else
  	if (GFX.map_size[2] == BG_64x32)
   		BG3TilePriority = GFX.BG3TilePriority[(((SNES.V_Count+PPU_PORT[0x12])/8)&31)
   											  /*+((PPU_PORT[0x11]/8)&32)*/];
   	else
  	if (GFX.map_size[2] == BG_32x64)
   		BG3TilePriority = GFX.BG3TilePriority[((SNES.V_Count+PPU_PORT[0x12])/8)&63];
		
  }

   
  SB = PPU_PORT[0x2C]&CFG.BG_Layer&0xF;
  //SB = (PPU_PORT[0x2C]&~PPU_PORT[0x2D])&CFG.BG_Layer&0xF;
  //if (SB&0x08) order[3]=3;
  //if (SB&0x04) order[2]=3;
  //if ((SB&0x04) && !(PPU_PORT[0x05]&8)) order[2] = 2;
  /* SPRITE MAINSCREEN : 3 2 */
  /* 3=1 1=2 0=0 */ 
  if ((PPU_PORT[0x2D]&CFG.BG_Layer&0xF) && (SB&0x04)) order[2] = 2;
  if (CFG.TilePriorityBG == -1)
  {
  	if (SB&0x02) order[1]=2;
  	if (SB&0x01) order[0]=1;
  } else
  if (CFG.TilePriorityBG == 1)
  {
  	// BG2 is split in two layers, BG1 is between both
//  	if (SB&0x02) order[3] = 2; // BG2 low
  	if (SB&0x01) order[0] = 2; // BG1 
  	if (SB&0x02) order[1] = 1; // BG2 high
  } else
  if (CFG.TilePriorityBG == 0)
  {
  	// BG1 is split in two layers, BG2 is between both
//  	if (SB&0x01) order[3] = 3; // BG1 low
  	if (SB&0x02) order[1] = 2; // BG2 Z
  	if (SB&0x01) order[0] = 1; // BG1 high
  } 

  /* BG1 made of high priority tiles only: in front of the priority 2
     sprites (they are at DS priority 1); see BG1AllHigh */
  if (CFG.TilePriorityBG == -1 && (SB&0x01) && BG1AllHigh && !(PPU_PORT[0x05]&8)) order[0] = 0;

  /* BG2 in front of BG1, see BG2Front */
  if (CFG.TilePriorityBG == -1 && BG2Front && (SB&0x02) && (PPU_PORT[0x05]&7) == 0)
  {
  	order[1] = 0;
  	if (order[0] == 0)
  		order[0] = 1;
  }

  /* SPRITE MAINSCREEN : 1 0 */
  if ((SB&0x04) && (PPU_PORT[0x05]&8) && BG3TilePriority > 0 && BG3_has_high()) order[2] = 0;

  }
  else
  {
  order[0] = CFG.LayerPr[0];
  order[1] = CFG.LayerPr[1];
  order[2] = CFG.LayerPr[2];
  order[3] = CFG.LayerPr[3];
  }
  
  SB = (PPU_PORT[0x2D]|PPU_PORT[0x2C])&CFG.BG_Layer&0x17/*0x1f*/;
  
  if (CFG.TilePriorityBG != -1)
  {
  	// Use BG3 for duplicate of main layer
  	SB |= 0x08;
  	GFX.map_slot_ds[3] = map_duplicate2(GFX.map_slot[CFG.TilePriorityBG]);
  	l->lBG3_CR = BG_MOSAIC_ON | BG_COLOR_16 | order[3] | (GFX.map_slot_ds[3]<<8) | 
  				(GFX.tile_slot[CFG.TilePriorityBG]<<2) | GFX.map_size[CFG.TilePriorityBG];
  	
  } else
  	l->lBG3_CR = BG_MOSAIC_ON |0;

  if (split && (SB & 0x04) && (PPU_PORT[0x05]&7) == 1)
  {
  	/* low priority tiles of BG3, behind everything (see BG3_split) */
  	SB |= 0x08;
  	l->lBG3_CR = BG_MOSAIC_ON | BG_COLOR_16 | (order[2] == 0 ? 3 : order[2]) |
  		(split->slot<<8) | (GFX.tile_slot[2]<<2) | GFX.map_size[2];
  }
  
  // FIXME: should block interrupt here
  l->lDISPLAY_CR = MODE_0_2D | DISPLAY_SPR_2D | (SB << 8);
  l->lBG0_CR = BG_MOSAIC_ON |BG_COLOR_16 | order[0] | (GFX.tile_slot[0]<<2)  | (GFX.map_slot_ds[0]<<8) | GFX.map_size[0];
  l->lBG1_CR = BG_MOSAIC_ON |BG_COLOR_16 | order[1] | (GFX.tile_slot[1]<<2)  | (GFX.map_slot_ds[1]<<8) | GFX.map_size[1];
  if (CFG.Scaled != 0 || (GFX.YScroll == 16 && CFG.BG3Squish == 0))
  l->lBG2_CR = BG_MOSAIC_ON |BG_COLOR_16 | order[2] | (GFX.tile_slot[2]<<2)  | (GFX.map_slot_ds[2]<<8) | GFX.map_size[2];

  /* Transparency */
  if (CFG.Transparency && (PPU_PORT[0x30]&0x02) && (PPU_PORT[0x31] != 0))
  {
  	int AB;
  	if (PPU_PORT[0x31]&0x40) // Half blending
  		AB = 0x0808;
  	else 
  		AB = 0x0F0F;

  	// Destination is sub screen
  	// Source is main screen
  	int source = PPU_PORT[0x2C]&PPU_PORT[0x31]&0x1F;
  	int destination = PPU_PORT[0x2D]&0x1F;
  	
  	if (split)
  	{
  		if (source & 0x04) source |= 0x08;
  		if (destination & 0x04) destination |= 0x08;
  	}
  	if (CFG.TilePriorityBG != -1)
  	{
  		if (source & (CFG.TilePriorityBG+1)) source |= 0x08;
  		if (destination & (CFG.TilePriorityBG+1)) destination |= 0x08;
  	}
  		
  	l->lBLEND = BLEND_ALPHA | (destination << 8) | (source) | (AB << 16);
  }
  else
  {
  	l->lBLEND = BLEND_NONE;
  }

}

void PPU_RenderLineMode3(uint32 MODE_1, uint32 MODE_2, t_GFX_lineInfo *l)
{
   uint32 	order[2];
   uint32	SB;

  SB = PPU_PORT[0x2D]&CFG.BG_Layer&((1<<2)-1);
  if (SB&0x02) order[1]=3;
  if (SB&0x01) order[0]=3;
  SB = PPU_PORT[0x2C]&CFG.BG_Layer&((1<<2)-1);
  if (SB&0x02) order[1]=1;
  if (SB&0x01) order[0]=0;

  SB = (PPU_PORT[0x2D]|PPU_PORT[0x2C])&CFG.BG_Layer&0x13;

  // FIXME: should block interrupt here
  l->lDISPLAY_CR = MODE_0_2D | DISPLAY_SPR_2D | (SB << 8);
  l->lBG0_CR = BG_MOSAIC_ON | BG_COLOR_256 | order[0] | (GFX.tile_slot[0]<<2)  | (GFX.map_slot_ds[0]<<8) | GFX.map_size[0];
  l->lBG1_CR = BG_MOSAIC_ON | BG_COLOR_16 | order[1] | (GFX.tile_slot[1]<<2)  | (GFX.map_slot_ds[1]<<8) | GFX.map_size[1];
  l->lBG2_CR = l->lBG3_CR = BG_MOSAIC_ON | 0;
  // FIXME
}

void PPU_RenderLineMode7(t_GFX_lineInfo *l)
{
	int SB = (CFG.BG_Layer&0x10)|((CFG.BG_Layer & 0x1) << 3);
	
	l->lDISPLAY_CR = MODE_2_2D | DISPLAY_SPR_2D | (SB << 8);
  	l->lBG0_CR = BG_MOSAIC_ON | 0; l->lBG1_CR = BG_MOSAIC_ON | 0; l->lBG2_CR = BG_MOSAIC_ON | 0;
  	if (!SNES.Mode7Repeat)
	  	l->lBG3_CR = BG_MOSAIC_ON | BG_COLOR_256 | (GFX.tile_slot[0]<<2)| BG_RS_128x128 | BG_PRIORITY(3) | BG_WRAP_ON;
	else
		l->lBG3_CR = BG_MOSAIC_ON | BG_COLOR_256 | (GFX.tile_slot[0]<<2) | BG_RS_128x128 | BG_PRIORITY(3) ;


	int X0 = (int)PPU_PORT[0x1F] << 19; X0 >>= 19;
	int Y0 = (int)PPU_PORT[0x20] << 19; Y0 >>= 19;
	int HOffset = (int)PPU_PORT[0x0D] << 19; HOffset >>= 19;
	int VOffset = (int)PPU_PORT[0x0E] << 19; VOffset >>= 19;
	 
	l->A = PPU_PORT[0x1B];
	l->B = PPU_PORT[0x1C];
	l->C = PPU_PORT[0x1D];
	l->D = PPU_PORT[0x1E];
	l->CX = l->A*(-X0+HOffset)+l->B*(SNES.V_Count-Y0+VOffset)+(X0<<8);
	l->CY = l->C*(-X0+HOffset)+l->D*(SNES.V_Count-Y0+VOffset)+(Y0<<8);
}

__attribute__((section(".itcm")))
void renderMode7(){
	static int Mode7FrameSkip = 0;

	if (!(CFG.BG_Layer & 0x1))
		return;
		
	// Update one frame on 4
	// FIXME : find a better method to speed up MODE 7
	if ((Mode7FrameSkip++ & 3) == 0)
		return;

    // Copy map
	uint16	*map_addr = (uint16*)BG_MAP_RAM(0);
	uint8	*VRAM = SNESC.VRAM;
	uint8	*VRAM1 = SNESC.VRAM+1;
	int		i, j;
	for (i = 0, j = 0; i < 128*128*2; i+=4, j++){
		uint16	t;
		t = VRAM[i]+(VRAM[i+2]<<8); 
		map_addr[j] = t;
	}
	// Copy tile data
	uint16	*tile_addr = (uint16*)BG_TILE_RAM(GFX.tile_slot[0]);
	for (i = 0, j = 0; i < 128*128*2; i+=4, j++){
		uint16	t;
		t = VRAM1[i]+(VRAM1[i+2]<<8); 
		tile_addr[j] = t;
	}
}

void PPU_reset()
{
  int i;
	
  DISPCNT &= 0xffff00ff;

  for (i = 0; i < 128; i++)
  {  
	((uint32 *)OAM)[i*2] = 0x0200;
	((uint32 *)OAM)[i*2+1] = 0;
  }
  GFX.brightness = 0;  
  memset((void*)0x6000000,0,256*1024);
  memset((void*)0x6400000,0,64*1024);
  
  GFX.DSFrame = 0;
/*  memset(tiles_def, 0, 4*1024);
  memset(sprite_tiles_def, 0, 1024);*/
  memset(GFX.tiles2b_def, 0, 4096);
  memset(GFX.tiles4b_def, 0, 2048);
  memset(GFX.tiles8b_def, 0, 1024);
  	
  memset(GFX.map_def, 0, 32);
  memset(GFX.tiles_def, 0, 8);
  /* BG3 split (see BG3_split): map_def marks are gone with the memset */
  BG3Split = 0;
  memset(BG3Maps, 0, sizeof(BG3Maps));
  
  // Testing stuff to move to GFX someday
  memset(TileZones, 0, sizeof(TileZones));
  memset(SNESToDS_TileAddress, 0, sizeof(SNESToDS_TileAddress));
  Mode7TileZone = 0;
  Tilt_reset();
  
  NeedUpdate2b = NeedUpdate4b = NeedFlush2b = NeedFlush4b = 0;

  memset(ToUpdate2b, 0, sizeof(ToUpdate2b));
  memset(ToUpdate4b, 0, sizeof(ToUpdate4b));
  
  GFX.spr_bank = 0;	

  /* The DS palette may hold the colors of the game played before: W2122
     writes a color only when it changes. */
  for (i = 0; i < 256; i++)
    PPU_setPalette(i, GFX.SNESPal[i]);
}

inline void	PPU_setBackColor(uint rgb)
{
    BG_PALETTE[0] = rgb;
}

#if 0
void	update_scrolly(int bg)
{
  int delta;

  if (GFX.tiles_ry[bg] != 8 && PPU_PORT[(0x0E)+bg*2] != GFX.old_scrolly[bg]) {
    delta = GFX.tiles_ry[bg] + PPU_PORT[(0x0E)+bg*2]-GFX.old_scrolly[bg];
    if (delta >= 0 && delta < 8)
      GFX.tiles_ry[bg] = delta;
    else
      GFX.tiles_ry[bg] = 8;
  }
}

void	update_scrollx(int bg)
{
  int i, delta;

  if (GFX.tiles_ry[bg] != 8 && PPU_PORT[(0x0D)+bg*2] != GFX.old_scrollx[bg]) {
    delta = PPU_PORT[(0x0D)+bg*2]-GFX.old_scrollx[bg];

    if (delta < -7 || delta > 7)
      GFX.tiles_ry[bg] = 8;
    else {
      for (i = 0; i < GFX.tiles_cnt[bg*2]; i++)
        GFX.tiles_x[bg*2][i] -= delta;
      for (i = 0; i < GFX.tiles_cnt[bg*2+1]; i++)
        GFX.tiles_x[bg*2+1][i] -= delta;
    }
  }
}
#endif


/*
 * Colors 0-3 of the 16 DS BG palettes, by SNES mode of the line (the other
 * colors are always DS color n = SNES color n):
 *   mode 0  four BGs with 4 colors: DS palettes 0-7 hold the BG2 palettes
 *           (SNES colors 32-63), 8-15 the BG1 ones (SNES 0-31). BG3 and BG4
 *           do not have their own yet.
 *   mode 1  DS palettes 0-7 are the SNES ones (BG1, BG2), 8-15 hold the
 *           BG3 palettes (SNES 0-31).
 *   others  DS color n = SNES color n.
 * A frame can mix modes (Yoshi's Island title: mode 0 above, mode 7 below):
 * PPU_updateGFX() changes the layout between the lines.
 */
IN_DTCM static volatile int	PalLayout = 2;

static inline int pal_source(int layout, int q, int c)
{
	if (q >= 8 && layout != 2)
		return ((q-8)<<2) + c;
	if (q < 8 && layout == 0)
		return 32 + (q<<2) + c;
	return (q<<4) + c;
}

static void PPU_set_layout(int layout)
{
	int	q, c;

	for (q = 0; q < 16; q++)
		for (c = (q == 0); c < 4; c++)	/* DS color 0 is the back color */
			BG_PALETTE[(q<<4)+c] = GFX.SNESPal[pal_source(layout, q, c)];
	PalLayout = layout;
}

//__attribute__((section(".itcm"))) //if in ITCM, causes crashes after beating DKC3 1st boss
/*
 * The DS shows LineShown: the H-blank interrupt sets the registers of each
 * line from it. The emulation writes GFX.lineInfo while it runs a SNES frame,
 * and draw_screen() converts the tiles and maps of the frame only at its end,
 * or later at the DS V-blank. The lines of the next frame may already use
 * other tiles: Star Fox draws its 3D picture in two places of VRAM by turns
 * and shows one or the other with $210B. Read as they were written, they
 * showed an older picture or garbage for a DS frame or two. The lines go to
 * the other buffer at the end of the frame (LineDone), shown once drawn.
 */
static t_GFX_lineInfo LineBuf[2][192];
IN_DTCM static t_GFX_lineInfo *LineShown = LineBuf[0];
#define LineDone	(LineShown == LineBuf[0] ? LineBuf[1] : LineBuf[0])

/*
 * Line DMA. The H-blank interrupt costs about 6 % of the ARM9 time, most of it
 * to enter and leave it 263 times per DS frame. The DMA channels of the DS can
 * do the same work: started at each H-blank of lines 0-191, each one copies the
 * next row of a table to a group of registers.
 *
 * The registers are in five groups (columns). linedma_build() computes what
 * the interrupt would leave in them after each line; a column whose value
 * changes inside the frame gets a table and a DMA channel, the others are
 * written once per frame. The tables are in the free part of VRAM banks H and
 * I (LCDC mode, 32 KB after the memory maps of the 65816): fast memory outside
 * the caches, which a DMA does not see.
 *
 * Not done by DMA, the interrupt stays for the frame (LineTab.ok = 0): a
 * change of sprite bank below line 0, the bilinear filter of the scaled
 * modes, five columns that change (the DS has four channels), more than
 * LAY_MAX palette layouts.
 *
 * A frame with several palette layouts (mode 1 above mode 7, ...) keeps two
 * interrupts for each change, see linelay_sync(): the palette has to change
 * in the H-blank of one line, and the H-blank interrupt cannot be asked for
 * one line only. The V-count interrupt comes at the start of that line and
 * lets one H-blank interrupt through.
 */
enum { LC_BG, LC_AFF, LC_DCR, LC_BLD, LC_BACK, LC_NB };
#define LR_NB	13		/* words of registers: 6 + 4 + 1 + 1 + 1 */
#define LAY_MAX	6		/* palette layouts in a frame */

#define LDMA_BUF(b)		(0x0689C000 + (b) * 0x4000)
#define LDMA_GO			(0x80000000u | (2 << 27) | (1 << 25))	/* on, at each H-blank, repeat */
#define LDMA_32			(1 << 26)
#define LDMA_DST_FIXED	(2 << 21)
#define LDMA_DST_RELOAD	(3 << 21)	/* goes up, back to the start at each H-blank */

static const struct {
	uint8	first, words;	/* in the LR_NB words */
	uint16	offset;			/* of the table in a buffer */
	uint16	size;			/* of a row, bytes */
	uint32	dest;
	uint32	control;
} LineCol[LC_NB] = {
	{  0, 6, 0x0000, 24, 0x04000008, LDMA_32 | LDMA_DST_RELOAD | 6 },	/* BGnCNT, scrolls */
	{  6, 4, 0x1200, 16, 0x04000030, LDMA_32 | LDMA_DST_RELOAD | 4 },	/* affine BG3 */
	{ 10, 1, 0x1E00,  4, 0x04000000, LDMA_32 | LDMA_DST_FIXED | 1 },	/* DISPCNT */
	{ 11, 1, 0x2100,  4, 0x04000050, LDMA_32 | LDMA_DST_FIXED | 1 },	/* BLDCNT, BLDALPHA */
	{ 12, 1, 0x2400,  2, 0x05000000, LDMA_DST_FIXED | 1 },				/* back color, 16 bits */
};

typedef struct {
	uint32	row0[LR_NB];	/* registers of line 0 */
	uint8	ok;				/* shown by DMA */
	uint8	vary;			/* columns with a table */
	uint8	set;			/* columns that a line writes */
	uint8	nlay;			/* palette layouts, 0: every line is blank */
	uint8	lay[LAY_MAX];
	uint8	layline[LAY_MAX];	/* first line of each, 0 for the first one */
	signed char	bank;	/* sprite bank set at line 0, -1: none (sint8 is not signed here) */
} t_LineTab;

static t_LineTab LineTab[2];			/* as LineBuf */
static uint32 LineRegsEnd[LR_NB];		/* registers after line 191 of the last table built */
IN_DTCM static t_LineTab * volatile LineDmaOn;	/* table the DMA channels read */
IN_DTCM static t_LineTab * volatile LineDmaNew;	/* table to start at the next H-blank */
IN_DTCM static int LineDmaChans;
IN_DTCM volatile int PPU_line_dma;		/* the H-blank interrupt does not set the lines */

typedef uint32 __attribute__((may_alias)) uint32_alias;
typedef char t_GFX_lineInfo_check[(sizeof(t_GFX_lineInfo) == 56 &&
	__builtin_offsetof(t_GFX_lineInfo, lDISPLAY_CR) == 12 &&
	__builtin_offsetof(t_GFX_lineInfo, lBACK_color) == 32 &&
	__builtin_offsetof(t_GFX_lineInfo, lBLEND) == 36 &&
	__builtin_offsetof(t_GFX_lineInfo, CY) == 52) ? 1 : -1];

#ifdef LINE_DMA_STATS
static uint32 LineStat[16];	/* 0 built, 1 by DMA, 2-5 why not, 6 columns seen, 7 several layouts, 8-12 by channels */
#define LINE_STAT(i)	(LineStat[i]++)
#else
#define LINE_STAT(i)
#endif

static inline void linecol_put(int c, uint32 base, int y, const uint32 *regs)
{
	const uint32 *s = regs + LineCol[c].first;

	if (c == LC_BACK)
		((uint16 *)(base + LineCol[LC_BACK].offset))[y] = *s;
	else
	{
		uint32 *d = (uint32 *)(base + LineCol[c].offset) + y * LineCol[c].words;
		int n = LineCol[c].words;

		do
			*d++ = *s++;
		while (--n);
	}
}

#define LSET(i, v, col)	do { uint32 v_ = (v); if (cur[i] != v_) { cur[i] = v_; ch |= 1 << (col); } } while (0)

/* The tables of buffer b for these lines, as PPU_updateGFX() would set the
   registers. 0: these lines need the interrupt. */
static int linedma_build(const t_GFX_lineInfo *l, int b)
{
	t_LineTab *t = &LineTab[b];
	uint32 base = LDMA_BUF(b);
	uint32 cur[LR_NB], vary = 0, set = 0;
	uint8 first[LC_NB];
	int y, c, i, nlay = 0, bank = -1;

	LINE_STAT(0);
	t->ok = 0;
	memcpy(cur, LineRegsEnd, sizeof(cur));
	for (y = 0; y < 192; y++, l++)
	{
		const uint32_alias *w = (const uint32_alias *)l;
		int mode = w[0];
		uint32 ch = 0, rowset;

		if (mode & 0xf8)
		{
			if (mode == -1)		/* blank line */
			{
				LSET(10, MODE_0_2D, LC_DCR);
				LSET(12, 0, LC_BACK);
				rowset = (1 << LC_DCR) | (1 << LC_BACK);
			}
			else if ((mode & 0x30) && y == 0)	/* sprite bank: no register */
			{
				bank = (mode & 0x10) ? 0 : 1;
				rowset = 0;
			}
			else
			{
				LINE_STAT((mode & 0x30) ? 2 : 3);
				return 0;
			}
		}
		else
		{
			int lay = mode == 0 ? 0 : mode == 1 ? 1 : 2;

			if (!nlay)
				t->lay[nlay++] = lay, t->layline[0] = 0;
			else if (t->lay[nlay-1] != lay && y < 191)	/* row 191 is never shown */
			{
				if (nlay == LAY_MAX)
				{
					LINE_STAT(4);
					return 0;
				}
				t->lay[nlay] = lay;
				t->layline[nlay++] = y;
			}
			LSET(10, w[3], LC_DCR);
			LSET(12, w[8] & 0xFFFF, LC_BACK);
			if (mode == 7)
			{
				LSET(6, w[10], LC_AFF);
				LSET(7, w[11], LC_AFF);
				LSET(8, w[12], LC_AFF);
				LSET(9, w[13], LC_AFF);
				LSET(1, (cur[1] & 0xFFFF) | (((BG_MOSAIC_ON | (w[2] >> 16)) & 0xFFFF) << 16), LC_BG);
				rowset = (1 << LC_DCR) | (1 << LC_BACK) | (1 << LC_AFF) | (1 << LC_BG);
			}
			else
			{
				LSET(0, w[1], LC_BG);
				LSET(1, w[2], LC_BG);
				LSET(2, w[4], LC_BG);
				LSET(3, w[5], LC_BG);
				LSET(4, w[6], LC_BG);
				LSET(5, w[7], LC_BG);
				LSET(11, w[9], LC_BLD);
				rowset = (1 << LC_DCR) | (1 << LC_BACK) | (1 << LC_BG) | (1 << LC_BLD);
				if ((w[3] & 7) == 3)	/* affine BG3, see Tilt */
				{
					LSET(6, w[10], LC_AFF);
					LSET(7, w[11], LC_AFF);
					LSET(8, w[12], LC_AFF);
					LSET(9, w[13], LC_AFF);
					rowset |= 1 << LC_AFF;
				}
			}
		}
		if (rowset & ~set)
		{
			for (c = 0; c < LC_NB; c++)
				if (((rowset & ~set) >> c) & 1)
					first[c] = y;
			set |= rowset;
		}
		if (y == 0)
			memcpy(t->row0, cur, sizeof(cur));
		else if (ch & ~vary)
		{
			/* columns that change for the first time: the lines above have
			   the value of line 0 */
			for (c = 0; c < LC_NB; c++)
				if (((ch & ~vary) >> c) & 1)
					for (i = 0; i < y; i++)
						linecol_put(c, base, i, t->row0);
			vary |= ch;
			if (vary == (1 << LC_NB) - 1)
			{
				LINE_STAT(5);
				return 0;
			}
		}
		for (c = 0; c < LC_NB; c++)
			if ((vary >> c) & 1)
				linecol_put(c, base, y, cur);
	}
	/* Lines above the first one that writes a column keep what the last line
	   left: the same frame is shown several times. */
	for (c = 0; c < LC_NB; c++)
		if (((vary >> c) & 1) && first[c] > 0)
		{
			for (i = 0; i < LineCol[c].words; i++)
				t->row0[LineCol[c].first + i] = cur[LineCol[c].first + i];
			for (i = 0; i < first[c]; i++)
				linecol_put(c, base, i, cur);
		}
	memcpy(LineRegsEnd, cur, sizeof(cur));
	t->vary = vary;
	t->set = set;
	t->nlay = nlay;
	t->bank = bank;
	t->ok = 1;
#ifdef LINE_DMA_STATS
	LineStat[1]++;
	LineStat[7] += nlay > 1;
	LineStat[6] |= vary;
	for (c = i = 0; c < LC_NB; c++)
		i += (vary >> c) & 1;
	LineStat[8 + i]++;
#endif
	return 1;
}

/* Registers as they are after line r of the table. */
static void linedma_write(const t_LineTab *t, uint32 base, int r)
{
	int c, n;

	for (c = 0; c < LC_NB; c++)
	{
		const uint32 *s = t->row0 + LineCol[c].first;
		int tab = r && ((t->vary >> c) & 1);

		if (!((t->set >> c) & 1))
			continue;
		if (c == LC_BACK)
		{
			BG_PALETTE[0] = tab ? ((uint16 *)(base + LineCol[LC_BACK].offset))[r] : *s;
			continue;
		}
		if (tab)
			s = (const uint32 *)(base + LineCol[c].offset) + r * LineCol[c].words;
		{
			vuint32 *d = (vuint32 *)LineCol[c].dest;

			n = LineCol[c].words;
			do
				*d++ = *s++;
			while (--n);
		}
	}
}

/*
 * The palette layout of the row that is in the registers, and the interrupt
 * for the next change of layout in the frame. The first line of a layout is
 * row y: the DMA sets its registers in the H-blank of line y, the palette
 * must change in that H-blank too. Called with the interrupts masked, at any
 * time: by the V-blank interrupt (first layout, V-count interrupt asked at
 * line y), by the V-count one (start of line y: lets the next H-blank
 * interrupt through), by the H-blank one (sets the layout, asks for the next
 * change) and when a table starts in the middle of the screen.
 */
static void linelay_sync(const t_LineTab *t)
{
	uint32 s0, s1, ie;
	int n, r, k, lay, next;

	do
	{
		s0 = *(vuint32 *)0x04000004;	/* DISPSTAT, VCOUNT */
		n = ((s0 >> 16) & 0x1FF) + ((s0 >> 1) & 1);	/* row of the next H-blank */
		if (n >= 192)
			n = 0;
		r = n ? n - 1 : 0;				/* row in the registers */
		lay = PalLayout;
		next = 0;
		for (k = 0; k < t->nlay; k++)
		{
			if (t->layline[k] > r)
			{
				next = t->layline[k];
				break;
			}
			lay = t->lay[k];
		}
		ie = REG_IE & ~(IRQ_HBLANK | IRQ_VCOUNT);
		if (next && next == n && !(s0 & 2))	/* this line: its H-blank comes */
		{
			REG_IF = IRQ_HBLANK;
			ie |= IRQ_HBLANK;
		}
		else if (next)
		{
			REG_DISPSTAT = (REG_DISPSTAT & 0x38) | (next << 8);
			REG_IF = IRQ_VCOUNT;
			ie |= IRQ_VCOUNT;
		}
		REG_IE = ie;
		s1 = *(vuint32 *)0x04000004;
	} while ((s0 ^ s1) & 0x01FF0002);	/* another line or H-blank meanwhile: again */
	if (lay != PalLayout)
		PPU_set_layout(lay);
}

/* Starts the channels of the table at the line the DS is drawing, interrupts
   masked. A H-blank DMA runs on lines 0-191 only: the V-blank interrupt
   calls this again for each DS frame. */
static void linedma_arm(const t_LineTab *t)
{
	uint32 base = LDMA_BUF(t - LineTab);
	uint32 s0, s1;
	int n, c, ch;

	do
	{
		for (ch = 0; ch < LineDmaChans; ch++)
			DMAXCNT(ch) = 0;
		s0 = *(vuint32 *)0x04000004;	/* DISPSTAT, VCOUNT */
		/* row of the next H-blank: the one of this line, if not yet there */
		n = ((s0 >> 16) & 0x1FF) + ((s0 >> 1) & 1);
		if (n >= 192)
			n = 0;
		for (c = ch = 0; c < LC_NB; c++)
			if ((t->vary >> c) & 1)
			{
				DMAXSAD(ch) = base + LineCol[c].offset + n * LineCol[c].size;
				DMAXDAD(ch) = LineCol[c].dest;
				DMAXCNT(ch) = LDMA_GO | LineCol[c].control;
				ch++;
			}
		LineDmaChans = ch;
		s1 = *(vuint32 *)0x04000004;
	} while ((s0 ^ s1) & 0x01FF0002);	/* a H-blank started meanwhile: again */
	/* what the rows before would have left; row 0 is also the one of line 0 */
	linedma_write(t, base, n ? n - 1 : 0);
	if (!n && t->bank >= 0)
		PPU_set_sprites_bank(t->bank);
	linelay_sync(t);
}

/* H-blank interrupt while PPU_line_dma: starts the table that waits, or
   changes the palette layout; then no more H-blank interrupt. */
void PPU_line_hblank(void)
{
	t_LineTab *t = LineDmaNew;

	REG_IE &= ~IRQ_HBLANK;
	if (t)
	{
		LineDmaNew = NULL;
		LineDmaOn = t;
		linedma_arm(t);
	}
	else if (LineDmaOn)
		linelay_sync(LineDmaOn);
}

/* V-count interrupt: the line where the palette layout changes starts. A
   table that waits has its own layouts and starts at the next H-blank. */
void PPU_line_vcount(void)
{
	if (PPU_line_dma && LineDmaOn && !LineDmaNew)
		linelay_sync(LineDmaOn);
}

/* V-blank interrupt. */
void PPU_line_vblank(void)
{
	if (LineDmaOn && !LineDmaNew)
		linedma_arm(LineDmaOn);
#ifdef LINE_DMA_STATS
	{
		static int n;

		if (++n == 600)
		{
			n = 0;
			autotest_log("LDMA built %lu dma %lu bank %lu bilin %lu layout %lu cols %lu vary %02lX lays %lu chans %lu %lu %lu %lu %lu",
				(unsigned long)LineStat[0], (unsigned long)LineStat[1], (unsigned long)LineStat[2],
				(unsigned long)LineStat[3], (unsigned long)LineStat[4], (unsigned long)LineStat[5],
				(unsigned long)LineStat[6], (unsigned long)LineStat[7], (unsigned long)LineStat[8], (unsigned long)LineStat[9],
				(unsigned long)LineStat[10], (unsigned long)LineStat[11], (unsigned long)LineStat[12]);
			memset(LineStat, 0, sizeof(LineStat));
		}
	}
#endif
}

/* The lines of a frame, into the buffer that is not shown. */
static void lines_prepare(const t_GFX_lineInfo *lines)
{
	t_GFX_lineInfo *next = LineDone;
	int b = next == LineBuf[1];

	if (LineDmaNew)		/* the other buffer is still read by the DMA */
	{
		uint32 ime = REG_IME;

		REG_IME = 0;
		PPU_line_hblank();
		REG_IME = ime;
	}
	if (!linedma_build(lines, b))
		memcpy(next, lines, sizeof(LineBuf[0]));
}

static void show_lines(const t_GFX_lineInfo *lines)
{
	t_GFX_lineInfo *next = LineDone;
	int b = next == LineBuf[1], ch;
	uint32 ime;

	if (lines != next)
		lines_prepare(lines);
	ime = REG_IME;
	REG_IME = 0;
	LineShown = next;	/* read by the H-blank interrupt */
	if (LineTab[b].ok)
		LineDmaNew = &LineTab[b];	/* started by the next H-blank interrupt */
	else
	{
		LineDmaNew = NULL;
		if (LineDmaOn)
		{
			for (ch = 0; ch < LineDmaChans; ch++)
				DMAXCNT(ch) = 0;
			LineDmaChans = 0;
			LineDmaOn = NULL;
			REG_IE &= ~IRQ_VCOUNT;	/* of a change of layout */
		}
	}
	PPU_line_dma = LineTab[b].ok;
	if (!(REG_IE & IRQ_HBLANK))
	{
		REG_IF = IRQ_HBLANK;	/* not the H-blank of an older line */
		REG_IE |= IRQ_HBLANK;
	}
	REG_IME = ime;
}

/* The lines as written now, for screens without a drawing (blank, menu). */
void	PPU_show_lines(void)
{
	show_lines(GFX.lineInfo);
}

/* In the ITCM: runs at every line of the DS, its code and its constants were
   out of the caches each time. */
__attribute__((section(".itcm")))
void	PPU_updateGFX(int line)
{
	t_GFX_lineInfo *l = &LineShown[line];
	
	if (l->mode & 0xf8)
	{
	if (l->mode == -1)
	{
		/* Blank line: black on the SNES. DISPLAY_SCREEN_OFF is white on
		   the DS: no layer and a black backdrop instead. */
		DISPCNT = MODE_0_2D;
		BG_PALETTE[0] = 0;
		return;
	}	
	if (l->mode & 0x10)
	{
		PPU_set_sprites_bank(0);
		return;
	}
	if (l->mode & 0x20)
	{
		PPU_set_sprites_bank(1);
		return;
	}
	if (l->mode & 0x40) // bi-linear filtering
	{
		l->lBG0_Y0 += GFX.DSFrame&1;
		l->lBG1_Y0 += GFX.DSFrame&1;
		l->lBG2_Y0 += GFX.DSFrame&1;
		l->lBG3_Y0 += GFX.DSFrame&1;
		l->mode &= 7;
	}
	}
		
	{
		int layout = l->mode == 0 ? 0 : l->mode == 1 ? 1 : 2;

		if (layout != PalLayout)
			PPU_set_layout(layout);
	}

	if (l->mode == 7)
	{	
		asm("ldr  	r2, [%1, #12];"
			"str  	r2, [%0, #12];"
			"ldr	r2, [%1, #8];"
			"str 	r2, [%0, #8];"
			"ldr	r2, [%1, #4];"
			"str 	r2, [%0, #4];"
			"ldr	r2, [%1, #0];"
			"str 	r2, [%0, #0]" : :
			"r"(0x04000030), "r"(&l->A) : "r2");	
/*	   	BG3_XDX = l->A; 
	   	BG3_XDY = l->B;
	  	BG3_YDX = l->C; 
	  	BG3_YDY = l->D;
		BG3_CX = l->CX;
		BG3_CY = l->CY;*/
		
		BG_PALETTE[0] = l->lBACK_color;
		DISPCNT = l->lDISPLAY_CR;
		REG_BG3CNT = BG_MOSAIC_ON | l->lBG3_CR;		
		return;		
	}

	DISPCNT = l->lDISPLAY_CR;
	BG_PALETTE[0] = l->lBACK_color;
	
	// Write scrollings regs 
	asm("ldr  	r2, [%1, #0];"
		"str  	r2, [%0, #0];"
		"ldr	r2, [%1, #4];"
		"str 	r2, [%0, #4];"
		"ldr	r2, [%1, #8];"
		"str 	r2, [%0, #8];"
		"ldr	r2, [%1, #12];"
		"str 	r2, [%0, #12];"		
		: :	"r"(0x04000010), "r"(&l->lBG0_X0) : "r2");	
	/*BG0_X0 = l->lBG0_X0;
	BG0_Y0 = l->lBG0_Y0;
	BG1_X0 = l->lBG1_X0;
	BG1_Y0 = l->lBG1_Y0;
	BG2_X0 = l->lBG2_X0;
	BG2_Y0 = l->lBG2_Y0;*/
	/*BG3_X0 = l->lBG3_X0;
	BG3_Y0 = l->lBG3_Y0;*/
	
	// Write CR regs
	asm("ldr  	r2, [%1, #0];"
		"str  	r2, [%0, #0];"
		"ldr	r2, [%1, #4];"
		"str 	r2, [%0, #4];"
		: :	"r"(0x04000008), "r"(&l->lBG0_CR) : "r2");	

	if ((l->lDISPLAY_CR & 7) == 3)	/* affine BG3, see Tilt */
	{
		*(vuint32*)0x04000030 = (uint16)l->A | (uint32)(uint16)l->B << 16;
		*(vuint32*)0x04000034 = (uint16)l->C | (uint32)(uint16)l->D << 16;
		*(vuint32*)0x04000038 = l->CX;
		*(vuint32*)0x0400003C = l->CY;
	}
/*	BG0_CR = l->lBG0_CR;
	BG1_CR = l->lBG1_CR;
	BG2_CR = l->lBG2_CR;*/
//	BG3_CR = 0;

	// BLEND
	(*(vuint32*)0x04000050) = l->lBLEND; 
		

	
//	BRIGHTNESS = l->lBRIGHTNESS;
}

void	PPU_line_handle_BG3()
{ 
  int 			  y;
  t_GFX_lineInfo *l;
  
  // Update BG 3 only because it doesn't have the same scrolling than others		
  y = SNES.V_Count-GFX.BG3YScroll;
  if (CFG.BG3Squish != 0)
  {
  	if (SNES.V_Count < (16-CFG.BG3Squish)*8)
		y += CFG.BG3Squish*8;
	else
	if (SNES.V_Count >= (16+CFG.BG3Squish)*8)
		y -= CFG.BG3Squish*8;                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             
	else
		y = -1;			
  }	
  if (y >= 0 && y < 192)
  {	
	l = &GFX.lineInfo[y];
	//FIXME move me elsewhee... duplicate code here
	int order, SB;
	if (CFG.LayersConf == 0)
	{ 
  	  int BG3TilePriority = 1;  	 
  	  if (CFG.BG3TilePriority)	
      	BG3TilePriority = GFX.BG3TilePriority[((SNES.V_Count+PPU_PORT[0x12])/8)&31];	  	
	  order=3;
	  SB = PPU_PORT[0x2C]&CFG.BG_Layer&0xF;
	  if ((PPU_PORT[0x2D]&CFG.BG_Layer&0xF) && (SB&0x04)) order = 2;
	  if ((SB&0x04) && (PPU_PORT[0x05]&8) && BG3TilePriority > 0 && BG3_has_high()) order = 0;
	}
	else
	{
	  order = CFG.LayerPr[2];
	}
	
	l->lBG2_CR = BG_MOSAIC_ON | BG_COLOR_16 | order | (GFX.tile_slot[2]<<2)  | (GFX.map_slot_ds[2]<<8) | GFX.map_size[2];
    l->lBG2_X0 = PPU_PORT[(0x0D)+(2<<1)];

	if (CFG.BG3Squish != 0)
	{
		if (y < 96)
			l->lBG2_Y0 = PPU_PORT[(0x0E)+(2<<1)]+GFX.BG3YScroll-CFG.BG3Squish*8;
		else
			l->lBG2_Y0 = PPU_PORT[(0x0E)+(2<<1)]+GFX.BG3YScroll+CFG.BG3Squish*8;
	} else
	l->lBG2_Y0 = PPU_PORT[(0x0E)+(2<<1)]+GFX.BG3YScroll;
	if (BG3Split && CFG.TilePriorityBG == -1) { l->lBG3_X0 = l->lBG2_X0; l->lBG3_Y0 = l->lBG2_Y0; }
  }
}

/*
 * Mode 2, offset-per-tile: BG3 is not shown, its map is a table that gives a
 * vertical scroll to each column of BG2. Star Fox tilts the landscape with it
 * when the ship banks. The DS has no scroll per column, but its affine BGs do
 * shears: when the table follows a straight line, BG2 is shown on DS BG3 as an
 * extended affine BG (16-bit map, flips) with A = 1 and C = slope; B and D are
 * useless as the origin is written on every line, as in mode 7.
 *
 * An affine BG needs 256 colour tiles: those of BG2 are converted again, with
 * the palette number in the colour (one DS tile per tile and palette pair used
 * in the map). The DS palette has the layout of the SNES one, so colour changes
 * need nothing more. DS tile zones 6 and 7 are reserved for it in mode 2, and
 * four free map blocks hold a 64x64 map.
 *
 * The screen can be split between mode 2 and another mode (Chrono Trigger, name
 * screen), and the drawing can start at any line: what the V-blank part needs
 * is taken when the table is read, and a frame is tilted from its first line
 * or not at all. A table with a single value is only a scroll, BG2 stays a
 * normal BG.
 *
 * Not handled, BG2 is then shown as before: a table that is not a straight
 * line, offsets of BG1, horizontal offsets.
 */
#define TILT_ZONE	6
#define TILT_TILES	1024
#define TILT_MARK	0xFD	/* map_def: block of the tilted map */

static struct
{
	int		seen;		/* not 0: mode 2 in this frame or the one before */
	int		on;			/* the table tilts BG2 in this frame */
	int		show;		/* same, and ready when the frame started */
	int		flat;		/* the table has one value: only a scroll */
	int		slope;		/* pixels per pixel, 8 bit fraction */
	int		base;		/* vertical scroll at x = 0, 8 bit fraction */
	int		ready;		/* tiles and map are in VRAM */
	int		block;		/* first of the four map blocks */
	int		sc, tiles;	/* map and tiles of BG2 when the table was read */
	uint32	sum;		/* checksum of what was converted */
	int		lo, hi;		/* tiles of the map */
} Tilt;
IN_DTCM static int		TiltPending;	/* table not read yet in this frame */

/* Entry of a 32x32 to 64x64 SNES map, sc = $2107-$210A */
static inline uint16 *SNES_map_entry(int sc, int col, int row)
{
	int block = 0;

	if ((sc & 1) && (col & 32)) block = 1;
	if ((sc & 2) && (row & 32)) block += (sc & 1) ? 2 : 1;
	return (uint16 *)(SNESC.VRAM + ((((sc & 0x7C) << 9) + (block << 11) +
		((row & 31) << 6) + ((col & 31) << 1)) & 0xFFFF));
}

/* Reads the table, at the first visible line of a frame. */
static void Tilt_read(void)
{
	int		v[32];
	int		i, t, sum = 0, sumt = 0, flags = 0;
	int		col = PPU_PORT[0x11] >> 3;
	int		row = (PPU_PORT[0x12] >> 3) + 1;	/* first row: horizontal offsets */
	int		scroll = PPU_PORT[0x10] & 0x3FF;
	int		prev = scroll;

	Tilt.on = Tilt.show = Tilt.flat = 0;
	if ((PPU_PORT[0x05] & 0x27) != 2 || CFG.TilePriorityBG != -1)
		return;

	/* Column 0 of the screen has no entry. Columns 2 to 29 are enough: Star
	   Fox hides the others. */
	for (i = 2; i < 30; i++)
	{
		uint16	e = *SNES_map_entry(PPU_PORT[0x09], col + i - 1, row);
		int		y = (e & 0x4000) ? (e & 0x3FF) : scroll;

		flags |= e;
		v[i] = prev = prev + (((y - prev + 512) & 1023) - 512);
		t = 2*i - 31;
		sum += v[i];
		sumt += v[i]*t;
	}
	if (!(flags & 0x4000))
		return;

	/* Least squares: the sum of t*t is 7308, t goes by 2 every 8 pixels. */
	Tilt.slope = (sumt*64 + (sumt < 0 ? -3654 : 3654))/7308;
	Tilt.base = sum*256/28 - Tilt.slope*(255 - 2*(PPU_PORT[0x0F] & 7))/2;
	for (i = 2; i < 30; i++)
	{
		t = v[i]*256 - sum*256/28 - Tilt.slope*4*(2*i - 31);
		if (t > 3*256 || t < -3*256)
			return;		/* not a straight line */
	}
	if (Tilt.slope == 0)
	{
		Tilt.flat = 1;
		return;
	}
	Tilt.sc = PPU_PORT[0x08];
	Tilt.tiles = GFX.tile_address[1];
	Tilt.on = 1;
	Tilt.show = Tilt.ready;
}

static uint32 Tilt_checksum(void)
{
	int		sc = Tilt.sc, i, n;
	uint32	s = (sc << 16) + Tilt.tiles;
	uint32	*p = (uint32 *)SNES_map_entry(sc, 0, 0);
	static const uint8 blocks[4] = { 1, 2, 2, 4 };

	n = blocks[sc & 3]*2048/4;
	if ((uint8 *)(p + n) > SNESC.VRAM + 0x10000)
		n = (uint32 *)(SNESC.VRAM + 0x10000) - p;
	for (i = 0; i < n; i++)
		s = ((s << 5) | (s >> 27)) + p[i];
	for (i = Tilt.lo; i <= Tilt.hi; i++)
	{
		p = (uint32 *)(SNESC.VRAM + ((Tilt.tiles + i*32) & 0xFFFF));
		for (n = 0; n < 8; n++)
			s = ((s << 5) | (s >> 27)) + p[n];
	}
	return s;
}

static void Tilt_add_tile(int nb, int tilenb, int pal)
{
	uint8	*src = SNESC.VRAM + ((Tilt.tiles + tilenb*32) & 0xFFFF);
	uint32	*dst = (uint32 *)(0x06000000 + 0x8000*TILT_ZONE + nb*64);
	int		k, n;

	for (k = 0; k < 8; k++, src += 2)
	{
		uint32	c = bittab[src[0x00]] | bittab[src[0x01]]<<1 |
					bittab[src[0x10]]<<2 | bittab[src[0x11]]<<3;

		for (n = 0; n < 2; n++, c >>= 16)
		{
			uint32	w = (c & 0xF) | (c & 0xF0)<<4 | (c & 0xF00)<<8 | (c & 0xF000)<<12;
			uint32	t = w | (w >> 1);

			t = (t | (t >> 2)) & 0x01010101;	/* 1 for each pixel that is not 0 */
			*dst++ = w | t*(pal << 4);
		}
	}
}

/* Returns 0 when the map has too many different tiles. */
static int Tilt_convert(void)
{
	static uint16	first[1024], next[TILT_TILES];	/* DS tiles of a SNES tile, + 1 */
	static uint8	pals[TILT_TILES];
	uint16	*map = (uint16 *)BG_MAP_RAM(Tilt.block);
	int		i, j, nb = 0;

	memset(first, 0, sizeof(first));
	Tilt.lo = 1023; Tilt.hi = 0;
	for (j = 0; j < 64; j++)
	for (i = 0; i < 64; i++)
	{
		int	e = *SNES_map_entry(Tilt.sc, i, j);
		int	tilenb = e & 0x3FF, pal = (e >> 10) & 7;
		int	t = first[tilenb];

		while (t && pals[t-1] != pal)
			t = next[t-1];
		if (!t)
		{
			if (nb == TILT_TILES)
				return 0;
			Tilt_add_tile(nb, tilenb, pal);
			pals[nb] = pal;
			next[nb] = first[tilenb];
			t = first[tilenb] = ++nb;
			if (tilenb < Tilt.lo) Tilt.lo = tilenb;
			if (tilenb > Tilt.hi) Tilt.hi = tilenb;
		}
		*map++ = (t-1) | ((e >> 14) << 10);
	}
	return 1;
}

/* Can the tilted map take, or keep, these four blocks? Same rules as for the
   back maps of BG3: a VRAM write clears the mark, not the DS map. */
static int Tilt_blocks_ok(int block, int keep)
{
	int		k;

	for (k = 0; k < 4; k++)
	{
		int v = GFX.map_def[block+k];

		if (BG3_slot_is_map(block+k) || v == BG3_BACK_MARK ||
			(keep && v != 0 && v != TILT_MARK))
			return 0;
	}
	for (k = 0; k < 4; k++)
		GFX.map_def[block+k] = TILT_MARK;
	return 1;
}

static void Tilt_reset(void)
{
	int		k;

	if (ZoneEnd != 8)
		for (k = 0; k < 4; k++)
			if (GFX.map_def[Tilt.block+k] == TILT_MARK)
				GFX.map_def[Tilt.block+k] = 0;
	memset(&Tilt, 0, sizeof(Tilt));
	TiltPending = 0;
	ZoneEnd = 8;
}

/* In the V-blank, before PPU_updateCache() as it can take zones back. */
static void Tilt_update(void)
{
	uint32	sum;
	int		i, z;

	if (!Tilt.seen)
	{
		if (ZoneEnd != 8)
			Tilt_reset();
		return;
	}
	if (Tilt.ready && !Tilt_blocks_ok(Tilt.block, 1))
	{
		Tilt.ready = 0;
		Tilt.sum = 0;
	}
	if (!Tilt.on)
		return;

	if (ZoneEnd == 8)
	{
		ZoneEnd = TILT_ZONE;
		for (z = TILT_ZONE; z < 8; z++)
		{
			for (i = 0; i < 4*8; i++)
				if (SNESToDS_TileAddress[i] == &TileZones[z])
					SNESToDS_TileAddress[i] = NULL;
			PPU_clear_tilezone(z);
			memset(&TileZones[z], 0, sizeof(TileZones[z]));
		}
	}
	else if (Tilt.sum && Tilt_checksum() == Tilt.sum)
		return;

	if (!Tilt.ready)
	{
		for (i = 28; i >= 8 && !Tilt_blocks_ok(i, 0); i--)
			;
		if (i < 8)
			return;
		Tilt.block = i;
	}
	Tilt.ready = Tilt_convert();
	sum = Tilt_checksum();
	Tilt.sum = sum ? sum : 1;
}

/* Line l of mode 2, ready for a normal BG2: moves it to the affine BG3. */
static void Tilt_line(t_GFX_lineInfo *l, int y)
{
	Tilt.seen = 2;
	if (Tilt.flat)
		l->lBG1_Y0 = (Tilt.base >> 8) + GFX.YScroll;
	if (!Tilt.show || !(l->lDISPLAY_CR & (2<<8)))
		return;
	l->lDISPLAY_CR = (l->lDISPLAY_CR & ~(7 | (2<<8))) | 3 | (8<<8);
	l->lBG3_CR = (l->lBG1_CR & 3) | BG_MOSAIC_ON | (TILT_ZONE*2 << 2) |
				(Tilt.block << 8) | BG_WRAP_ON | (2 << 14);	/* 512x512 */
	l->A = 0x100;
	l->B = 0;
	l->C = Tilt.slope;
	l->D = 0x100;
	l->CX = (PPU_PORT[0x0F] & 0x1FF) << 8;
	/* set in the H-blank of line y, so shown on line y+1 */
	l->CY = (Tilt.base + ((y + 1 + GFX.YScroll) << 8)) & 0x1FFFF;
	/* blending: DS BG3 instead of BG1, source and destination */
	if (l->lBLEND & (2 | (2<<8)))
		l->lBLEND = (l->lBLEND & ~(2 | (2<<8))) | ((l->lBLEND & (2 | (2<<8))) << 2);
}


void	PPU_line_render()
{
	int y;
	t_GFX_lineInfo *l;
		
	if ((GFX.YScroll != GFX.BG3YScroll || CFG.BG3Squish != 0) && (PPU_PORT[0x05]&7) == 1)
	{
		if ((!(PPU_PORT[0x00]&0x80)) && (PPU_PORT[0x00]&0x0f)) 
			PPU_line_handle_BG3();
	}
	
	y = SNES.V_Count-GFX.YScroll;
	if (y < 0 || y >= 192)
		return;
	l = &GFX.lineInfo[y];
	if (y == 0)
	{
		scroll_range_frame();
		TiltPending = 1;
		if (Tilt.seen)
			Tilt.seen--;
	}

	if (((PPU_PORT[0x00]&0x80)) || !(PPU_PORT[0x00]&0x0f)) // Line hidden
	{
		l->mode = -1;
		return;
	}
	GFX.was_not_blanked = 1;
	Layers_line();
	mode0_rows_line();
	scroll_range_line();
	if (TiltPending)
	{
		TiltPending = 0;
		Tilt_read();
	}
	
	// Sprite address change detection
	// If sprite address change is outside DS's screen, put the event at line #0
	if (y == 0)
	{
		if (GFX.spr_addr_vcount[0]-GFX.YScroll < 0)
		{
			l->mode = 0x10;
			GFX.spr_addr_vcount[0] = 0xFFFF;
			return;
		}			
		if (GFX.spr_addr_vcount[1]-GFX.YScroll < 0)
		{
			l->mode = 0x20;
			GFX.spr_addr_vcount[1] = 0xFFFF;
			return;
		}
		if (GFX.spr_addr_vcount[0] != 0xFFFF && GFX.spr_addr_vcount[0]-GFX.YScroll > 191)
		{
			l->mode = 0x10;
		
			GFX.spr_addr_vcount[0] = 0xFFFF;
			return;
		}			
		if (GFX.spr_addr_vcount[1] != 0xFFFF && GFX.spr_addr_vcount[1]-GFX.YScroll > 191)
		{
			l->mode = 0x20;		
			GFX.spr_addr_vcount[1] = 0xFFFF;
			return;
		}		
	}
	
	if (GFX.spr_addr_vcount[0] == SNES.V_Count)
	{
		l->mode = 0x10;
		GFX.spr_addr_vcount[0] = 0xFFFF;
		return;
	}
	if (GFX.spr_addr_vcount[1] == SNES.V_Count)
	{
		l->mode = 0x20;
		GFX.spr_addr_vcount[1] = 0xFFFF;
		return;
	}
		
	l->mode = (PPU_PORT[0x05]&7);	

	if ((PPU_PORT[0x31]&0x20))
		l->lBACK_color = GFX.SNESPal[0]+GFX.BACK;
	else
		l->lBACK_color = GFX.SNESPal[0];
		
	l->lBG0_X0 = PPU_PORT[(0x0D)+(0<<1)];
    l->lBG0_Y0 = PPU_PORT[(0x0E)+(0<<1)]+GFX.YScroll;
    l->lBG1_X0 = PPU_PORT[(0x0D)+(1<<1)];
    l->lBG1_Y0 = PPU_PORT[(0x0E)+(1<<1)]+GFX.YScroll;
    if (GFX.YScroll == GFX.BG3YScroll && CFG.BG3Squish == 0)
    {
    l->lBG2_X0 = PPU_PORT[(0x0D)+(2<<1)];
    l->lBG2_Y0 = PPU_PORT[(0x0E)+(2<<1)]+GFX.BG3YScroll;
    if (BG3Split && CFG.TilePriorityBG == -1) { l->lBG3_X0 = l->lBG2_X0; l->lBG3_Y0 = l->lBG2_Y0; }
    }
/*    l->lBG3_X0 = PPU_PORT[(0x0D)+(3<<1)];
    l->lBG3_Y0 = PPU_PORT[(0x0E)+(3<<1)]+16;*/

    if (CFG.TilePriorityBG != -1)
    {
	l->lBG3_X0 = PPU_PORT[(0x0D)+(CFG.TilePriorityBG<<1)];
    l->lBG3_Y0 = PPU_PORT[(0x0E)+(CFG.TilePriorityBG<<1)]+GFX.YScroll;
    }

   
    //l->lBRIGHTNESS = (2<<14) | ((0x0f - GFX.brightness)<<1);
    switch (PPU_PORT[0x05]&7) {
      case 0 : PPU_RenderLineMode1(4, 2, 2, 2, 2, l); break;
      case 1 : PPU_RenderLineMode1(3, 4, 4, 2, 0, l); break;
      case 2 : PPU_RenderLineMode1(2, 4, 4, 0, 0, l); Tilt_line(l, y); break;
      case 3 : PPU_RenderLineMode3(   8, 4, l); break;
      case 4 : PPU_RenderLineMode3(   8, 2, l); break;
      case 5 : PPU_RenderLineMode1(2, 4, 2, 0, 0, l); break;
      case 6 : PPU_RenderLineMode1(1, 4, 0, 0, 0, l); break;
      case 7 : PPU_RenderLineMode7(l); break;
    }
}

void	PPU_line_render_scaled()
{
	int y;
	t_GFX_lineInfo *l;
	int offset = (CFG.Scaled == 1) ? 8 : 0;
	
	if (CFG.Scaled == 1) // Half scaling
		y = (SNES.V_Count-offset) * 192 / 208;
	else
		y = SNES.V_Count * 192 / 224;
	
	if (y < 0 || y >= 192)
		return;

	l = &GFX.lineInfo[y];
	
	if (((PPU_PORT[0x00]&0x80)) || !(PPU_PORT[0x00]&0x0f)) // Line hidden
	{
		l->mode = -1;
		return;
	}
	GFX.was_not_blanked = 1;
	Layers_line();
	mode0_rows_line();

	// Sprite address change detection
	// If sprite address change is outside DS's screen, put the event at line #0
	if (y == 0)
	{
		if (GFX.spr_addr_vcount[0]-offset < 0)
		{
			l->mode = 0x10;
			GFX.spr_addr_vcount[0] = 0xFFFF;
			return;
		}			
		if (GFX.spr_addr_vcount[1]-offset < 0)
		{
			l->mode = 0x20;
			GFX.spr_addr_vcount[1] = 0xFFFF;
			return;
		}
		if (GFX.spr_addr_vcount[0] != 0xFFFF && GFX.spr_addr_vcount[0]-offset > 191)
		{
			l->mode = 0x10;
			GFX.spr_addr_vcount[0] = 0xFFFF;
			return;
		}			
		if (GFX.spr_addr_vcount[1] != 0xFFFF && GFX.spr_addr_vcount[1]-offset > 191)
		{
			l->mode = 0x20;			
			GFX.spr_addr_vcount[1] = 0xFFFF;
			return;
		}		
	}
	
	if (GFX.spr_addr_vcount[0] == SNES.V_Count)
	{
		l->mode = 0x10;
		GFX.spr_addr_vcount[0] = 0xFFFF;
		return;
	}
	if (GFX.spr_addr_vcount[1] == SNES.V_Count)
	{
		l->mode = 0x20;
		GFX.spr_addr_vcount[1] = 0xFFFF;
		return;
	}
		
	l->mode = (PPU_PORT[0x05]&7);	

	if ((PPU_PORT[0x31]&0x20))
		l->lBACK_color = GFX.SNESPal[0]+GFX.BACK;
	else
		l->lBACK_color = GFX.SNESPal[0];
	
	int per_px = (CFG.Scaled == 1) ? 12 : 6;
	l->lBG0_X0 = PPU_PORT[(0x0D)+(0<<1)];
	l->lBG1_X0 = PPU_PORT[(0x0D)+(1<<1)];
	l->lBG2_X0 = PPU_PORT[(0x0D)+(2<<1)];
	l->lBG0_Y0 = PPU_PORT[(0x0E)+(0<<1)]+offset+y/per_px;
	l->lBG1_Y0 = PPU_PORT[(0x0E)+(1<<1)]+offset+y/per_px;
	l->lBG2_Y0 = PPU_PORT[(0x0E)+(2<<1)]+offset+y/per_px;
	if (BG3Split && CFG.TilePriorityBG == -1) { l->lBG3_X0 = l->lBG2_X0; l->lBG3_Y0 = l->lBG2_Y0; }

	if (CFG.TilePriorityBG != -1)
    {
	l->lBG3_X0 = PPU_PORT[(0x0D)+(CFG.TilePriorityBG<<1)];
    l->lBG3_Y0 = PPU_PORT[(0x0E)+(CFG.TilePriorityBG<<1)]+offset+y/per_px;
    }
	
	if (y % per_px == per_px-1)
		l->mode |= 0x40;
   
    //l->lBRIGHTNESS = (2<<14) | ((0x0f - GFX.brightness)<<1);
    switch (PPU_PORT[0x05]&7) {
      case 0 : PPU_RenderLineMode1(4, 2, 2, 2, 2, l); break;
      case 1 : PPU_RenderLineMode1(3, 4, 4, 2, 0, l); break;
      case 2 : PPU_RenderLineMode1(2, 4, 4, 0, 0, l); break;
      case 3 : PPU_RenderLineMode3(   8, 4, l); break;
      case 4 : PPU_RenderLineMode3(   8, 2, l); break;
      case 5 : PPU_RenderLineMode1(2, 4, 2, 0, 0, l); break;
      case 6 : PPU_RenderLineMode1(1, 4, 0, 0, 0, l); break;
      case 7 : PPU_RenderLineMode7(l); break;
    }
}

static int PPU_waiting_brightness;	/* of the picture put off */
int PPU_deferred_draw = 0;	/* draw_screen() called late, see below */

void draw_screen()
{
	/* a frame with every line hidden: nothing to convert, and a picture still
	   waiting for the DS V-blank is older */
	if (!PPU_deferred_draw && GFX.was_not_blanked == 0)
	{
		GFX.need_update = 0;
		PPU_show_lines();
		return;
	}
	if (!PPU_deferred_draw)
		GFX.was_not_blanked = 0;
    GFX.Blank_Screen = 0;   
    if (CFG.WaitVBlank == 2) {
    	IRQWait(1, IRQ_VBLANK);
	}
    else
    {
    	if ((!GFX.v_blank) && (CFG.WaitVBlank != 1))
    	{
    		/* The drawing waits for the next DS V-blank, which comes at any
    		   line of the next SNES frame: OAM and OBJ tiles may then be half
    		   updated (Yoshi's Island writes OAM at line 221 from an IRQ and
    		   the tiles in the NMI: Yoshi showed mixed poses). Sprites are
    		   taken now, at the end of the SNES V-blank, and the deferred
    		   draw leaves them alone. */
    		if (GFX.Sprites_table_dirty)
    		{
    			draw_sprites();
    			GFX.Sprites_table_dirty = 0;
    		}
    		GFX.need_update = 1;
    		PPU_waiting_brightness = GFX.brightness;
    		lines_prepare(GFX.lineInfo);
    		return;
    	}
		else if (!PPU_line_dma){	/* the next interrupt may be far without the H-blank one */
			HaltUntilIRQ();
		}
    }
   
	//BRIGHTNESS = (2<<14) | ((0x0f - GFX.brightness));
	REG_MASTER_BRIGHT = (2<<14) | ((0x0f - (PPU_deferred_draw ? PPU_waiting_brightness : GFX.brightness))<<1);
      
    if (GFX.tiles_dirty)
	{
  		memset(GFX.tiles2b_def, 0, 4096);
  		memset(GFX.tiles4b_def, 0, 2048);
  		memset(GFX.tiles8b_def, 0, 1024);		
/*		memset(tiles_def, 0, 4*1024);
		memset(sprite_tiles_def, 0, 1024);*/
		GFX.tiles_dirty = 0;
	}

    Tilt_update();
    PPU_updateCache();

    if (GFX.Sprites_table_dirty && !PPU_deferred_draw)
    {
  	  draw_sprites();
      GFX.Sprites_table_dirty = 0;  	
    }
    
    switch (PPU_PORT[0x05]&7) {
      case 0 : renderMode1(4, 2, 2, 2, 2); break;
      case 1 : renderMode1(3, 4, 4, 2, 0); break;
      case 2 : renderMode1(2, 4, 4, 0, 0); break;
      case 3 : renderMode3(   8, 4); break;
      case 4 : renderMode3(   8, 2); break;
      case 5 : renderMode1(2, 4, 2, 0, 0); break;
      case 6 : renderMode1(1, 4, 0, 0, 0); break;
      case 7 : renderMode7(); break;
    }
    /* the tiles and maps are ready: the DS may show the lines */
    show_lines(PPU_deferred_draw ? LineDone : GFX.lineInfo);

#if 1
{
/*	int max = 0;
	    
	    logbuf[0] = 0;
      for (i = 0; i < 256; i++)
      {
      	sprintf(logbuf+strlen(logbuf), "%d (%02x)\n", SNES.stat_OPC[i]/SNES.stat_OPC_cnt[i], i);
      	if (SNES.stat_OPC[i] > SNES.stat_OPC[max])
      		max = i;
      }*/      	
/*      for (i = 0; i < 256; i++)
      {
      	SNES.stat_OPC[i] = 0;
      }*/
	      
}
#endif
    SNES.stat_CPU = 0;  
    SNES.stat_GFX = 0;
    SNES.stat_IOREGS = 0;
    SNES.stat_DMA = 0;

#if 0
  }
#endif 
}



void	PPU_setPalette(int c, uint16 rgb)
{
	uint32	ime = REG_IME;
	int		layout;

	if (c >= 128)
		SPRITE_PALETTE[c-128] = rgb;
	REG_IME = 0;	/* PalLayout changes in the H-blank interrupt */
	layout = PalLayout;
	if (c > 0 && ((c & 12) || pal_source(layout, c>>4, c&3) == c))
		BG_PALETTE[c] = rgb;
	if (layout != 2 && c < 32)
		BG_PALETTE[128+((c>>2)<<4)+(c&3)] = rgb;
	if (layout == 0 && c > 32 && c < 64)
		BG_PALETTE[(((c-32)>>2)<<4)+(c&3)] = rgb;
	REG_IME = ime;
}


void	PPU_setScreen(int value)
{     
     if ((value & 0xF) >  GFX.brightness)
     {
     	GFX.brightness = value & 0xF;
     }
          
}

void PPU_update()
{
	int i;
	
	PPU_reset();
	for (i = 0; i < 256; i++)
	{
	  PPU_setPalette(i, GFX.SNESPal[i]);
	}
}
