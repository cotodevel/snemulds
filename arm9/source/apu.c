//***********************************************************/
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

#include <string.h>
#include "cfg.h"
#include "apu.h"
#include "ipcfifoTGDSUser.h"
#include "dsregs.h"
#include "dsregs_asm.h"
#include "typedefsTGDS.h"
#include "InterruptsARMCores_h.h"
#include "core.h"
#include "apu_shared.h"
#include "biosTGDS.h"
#include "nds_cp15_misc.h"

/* The FIFO handler of TGDS reads two words without checking that the second one
   is there. An interrupt between the two writes is enough to lose a command. */
static void APU_send(uint32 command, uint32 value)
{
	uint32 ime = REG_IME;
	REG_IME = 0;
	SendFIFOWords(command, value);
	REG_IME = ime;
}

/* Waits 100 ms at most */
static bool APU_wait(volatile uint32 * address, uint32 value)
{
	uint16 vcount = REG_VCOUNT;
	int lines = 0;
	
	while ((*address != value) && (lines < 263 * 6)) {
		if (REG_VCOUNT != vcount) {
			vcount = REG_VCOUNT;
			lines++;
		}
	}
	return (*address == value);
}

/* Stop, reset, pause and save states must not be lost: the game would wait for the
   SPC forever. They come with a number, which the ARM7 gives back once they are
   done, and they are sent again if it does not. The ARM7 skips a number that is
   not the next one, so a command sent twice is done once. The low byte of the
   number is the one of the command: the read of an empty FIFO can give an old
   command. */
static void APU_command_sure(uint32 command)
{
	uint32 number = APU_CMD_NEXT(command);
	
	do {
		APU_send(command, number);
	} while (APU_wait(&SNEMULDS_IPC->APU_CMD_DONE, number) == false);
}

////////////////////////////////////////////////////////////////////////////
// Definitions
////////////////////////////////////////////////////////////////////////////

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void	APU_reset()
{
    APU_command_sure(SNEMULDS_APUCMD_RESET); //APU_command(0x00000001);
}

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void	APU_nice_reset()
{
#ifndef IN_EMULATOR	
	APU_stop();
	APU_reset();
#endif
	
}

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void	APU_pause()
{
    APU_command_sure(SNEMULDS_APUCMD_PAUSE); //APU_command(0x00000002);
}

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void	APU_stop()
{
#ifndef IN_EMULATOR	
	// Wait until the main loop of the ARM7 is out of the SPC core: a reset done
	// in the middle of a time slice is undone when the slice ends. The answer
	// of an earlier stop does not count.
	do {
		APU_command_sure(SNEMULDS_APUCMD_SPCDISABLE); //APU_command(0x00000004);
		SNEMULDS_IPC->APU_ADDR_ANS = 0;
	} while (APU_wait((volatile uint32 *)&SNEMULDS_IPC->APU_ADDR_ANS, 0xFF00FF00) == false);
#endif	
}

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void	APU_playSpc(u8 * inSPCBuffer)
{
	struct sIPCSharedTGDS * TGDSIPC = getsIPCSharedTGDS();
	uint32 * fifomsg = (uint32 *)&TGDSIPC->fifoMesaggingQueue[0];
	fifomsg[40] = (uint32)0xFFFFC070;
	
	//prevent APU from desync
	SendFIFOWords(SNEMULDS_APUCMD_PLAYSPC, (u32)inSPCBuffer);	//APU_command(0x00000003);
	
	while((uint32)fifomsg[40] == (uint32)0xFFFFC070){
		swiDelay(2);
	}
}

/* The SPC in a save state: its memory, registers, timers, ports and the sound chip.
   Files written before have zeros in this place: APU_loadSpc() then says false
   and the SPC goes on as it is. */
#define APU_STATE_MAGIC 0x31435053	/* SPC1 */
#define APU_STATE_WORD(buffer, offset) (*(uint32 *)((buffer) + (offset)))

static void APU_copyState(uint32 command, u8 * buffer)
{
	/* nothing of the buffer may stay in the cache while the ARM7 uses it */
	coherent_user_range_by_size((uint32)buffer, APU_STATE_SIZE);
	APU_stop();	// the ARM7 starts the SPC again after the copy
	SNEMULDS_IPC->APU_STATE_BUFFER = (uint32)buffer + APU_STATE_HEADER;
	APU_command_sure(command);
	coherent_user_range_by_size((uint32)buffer, APU_STATE_SIZE);
}

//buffer: APU_STATE_SIZE bytes
void	APU_saveSpc(u8 * buffer)
{
	memset(buffer, 0, APU_STATE_SIZE);
	APU_STATE_WORD(buffer, 0) = APU_STATE_MAGIC;
	APU_STATE_WORD(buffer, 4) = APU_STATE_SIZE;
	APU_STATE_WORD(buffer, APU_STATE_SIZE - 4) = APU_STATE_MAGIC;
	APU_copyState(SNEMULDS_APUCMD_SAVESPC, buffer);
}

bool	APU_loadSpc(u8 * buffer)
{
	if (APU_STATE_WORD(buffer, 0) != APU_STATE_MAGIC ||
	    APU_STATE_WORD(buffer, 4) != APU_STATE_SIZE ||
	    APU_STATE_WORD(buffer, APU_STATE_SIZE - 4) != APU_STATE_MAGIC)
		return false;
	APU_copyState(SNEMULDS_APUCMD_LOADSPC, buffer);
	return true;
}

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void	APU_clear()
{
	APU_command(SNEMULDS_APUCMD_CLRMIXERBUF); //APU_command(0x00000005);
	SNEMULDS_IPC->APU_ADDR_CNT = 0;
}

#if (defined(__GNUC__) && !defined(__clang__))
__attribute__((optimize("O0")))
#endif

#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void APU_command(uint32 command){
	//prevent APU from desync
	APU_send(command, 0);
}