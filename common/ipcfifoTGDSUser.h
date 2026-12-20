
/*

			Copyright (C) 2017  Coto
This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301
USA

*/

//inherits what is defined in: ipcfifoTGDS.h
#ifndef __ipcfifoTGDSUser_h__
#define __ipcfifoTGDSUser_h__

#include "dsregs.h"
#include "dsregs_asm.h"
#include "ipcfifoTGDS.h"
#include "apu_shared.h"

struct sIPCSharedTGDSSpecific{
	uint8	PORT_SNES_TO_SPC[4];
	uint8	PORT_SPC_TO_SNES[4];
	uint32	APU_PROGRAM_COUNTER;	//0x27E0000	@APU PC
	uint32	APU_ADDR_CMD;	//SNEMUL_CMD / APU_ADDR_CMD ((volatile uint32*)(0x2800000-16))	//0x027FFFE8
	uint32	APU_ADDR_ANS;	//SNEMUL_ANS / ADDR_SNEMUL_ANS : //#define APU_ADDR_ANS ((volatile uint32*)(0x2800000-20))
	uint32	APU_ADDR_BLK;	//APU_ADDR_BLK / SNEMUL_BLK ((volatile uint32*)(0x2800000-24))
	volatile uint8 * APU_ADDR_BLKP;	//#define (vuint8*)APU_ADDR_BLKP == APU_ADDR_BLK
	uint32	APU_ADDR_CNT;	//#define APU_ADDR_CNT ((volatile uint32*)(0x2800000-60))	/ 0x27fffc4 // used a SNES SCanline counter, unused by snemulds
	int APUSlowdown; 
	char snesHeaderName[22];
	volatile uint32	APU_CMD_DONE;	//number of the last stop or reset command done by the ARM7
	volatile uint32	APU_HOLD;	//1: the SPC waits, the 65816 is stopped during a handshake (draw_frame and go, arm9 engine.c)
	volatile uint32	APU_GUARD;	//1: the SPC has just written a port and has not done its next instructions yet (MemWriteApuPort, ApuRun)
	uint32	APU_STATE_BUFFER;	//SAVESPC, LOADSPC: where the ARM7 copies the state of the SPC, see ApuCopyState
};

// Project Specific
#define SNEMULDS_SETUP_ARM7 (u32)(0xffff00a0)
#define SNEMULDS_APUCMD_RESET (u32)(0xffff00a1)
#define SNEMULDS_APUCMD_PAUSE (u32)(0xffff00a2)
#define SNEMULDS_APUCMD_PLAYSPC (u32)(0xffff00a3)
#define SNEMULDS_APUCMD_SPCDISABLE (u32)(0xffff00a4)
#define SNEMULDS_APUCMD_CLRMIXERBUF (u32)(0xffff00a5)
#define SNEMULDS_APUCMD_SAVESPC (u32)(0xffff00a6)
#define SNEMULDS_APUCMD_LOADSPC (u32)(0xffff00a7)

#define SNEMULDS_GET_GBAMODE (u32)(0xffff00a8)

//Standardized SnemulDS defs + TGDS Memory Layout ARM7/ARM9 Cores
#define TGDSDLDI_ARM7_ADDRESS	((u32)(0x06000000)) // 0x06000000 ~ 0x06007FFF = 32K: DLDI
#define APU_RAM_ADDRESS 		(u32)( ((int)TGDSDLDI_ARM7_ADDRESS) + (16*1024)) 	// 0x06008000 ~ 0x06017FFF = 96K APU WORK RAM
#define TGDS_ARM7_MALLOCSTART (u32)( ((int)APU_RAM_ADDRESS) + (96*1024) )	// 0x06018000 ~ 0x06020000 = 32K ARM7 Malloc
#define TGDS_ARM7_MALLOCSIZE (int)( (32*1024) )

#define playBuffer ((s16*)TGDS_ARM7_MALLOCSTART)

//Save states, SPC block: header (ARM9), then what ApuCopyState() (arm7 apumisc.c) copies.
//The first APU_STATE_OLD bytes are where older files have zeros.
#define APU_STATE_HEADER 0x100
#define APU_STATE_OLD 0x10200
#define APU_STATE_SIZE 0x10600

#define SNEMULDS_IPC ((struct sIPCSharedTGDSSpecific*)( ((int)0x2FFF000) - (80*16)))
//Number of the next stop or reset command, see APU_command_sure() in arm9 apu.c
#define APU_CMD_NEXT(command) ( (((SNEMULDS_IPC->APU_CMD_DONE >> 8) + 1) << 8) | ((command) & 0xFF) )
#define ALIGNED __attribute__ ((aligned(4)))

#endif

#ifdef __cplusplus
extern "C" {
#endif

//NOT weak symbols : the implementation of these is project-defined (here)
extern void HandleFifoNotEmptyWeakRef(uint32 cmd1,uint32 cmd2);

//project specific
extern uint32 ADDR_PORT_SNES_TO_SPC;
extern uint32 ADDR_PORT_SPC_TO_SNES;
extern void update_spc_ports();

extern int ROM_MAX_SIZE;
extern u32 apuCacheSamples;
extern bool apuCacheSamplesTWLMode;
extern u32 * savedROMForAPUCache;


#ifdef __cplusplus
}
#endif