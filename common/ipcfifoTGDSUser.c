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

#include "ipcfifoTGDS.h"
#include "ipcfifoTGDSUser.h"
#include "apu_shared.h"
#include "InterruptsARMCores_h.h"
#include "powerTGDS.h"

#ifdef ARM7
#include <string.h>
#include "apu.h"
#include "dsp.h"
#include "main.h"
#include "spcdefs.h"
#include "spifwTGDS.h"
#include "apu_shared.h"

#endif

#ifdef ARM9
#include <stdbool.h>
#include "snemulds_memmap.h"
#include "common.h"
#include "cfg.h"
#include "main.h"
#include "core.h"
#include "dsregs.h"
#include "dsregs_asm.h"
#endif

#ifdef ARM7
static void ClearPlayBuffer(void)
{
	int i;
	for (i = 0; i < MIXBUFSIZE * 4; i++)
		playBuffer[i] = 0;
}
#endif

//inherits what is defined in: ipcfifoTGDS.c
#ifdef ARM9
__attribute__((section(".itcm")))
#endif
#if (defined(__GNUC__) && !defined(__clang__))
#ifdef ARM7
__attribute__((optimize("Os")))	// every byte counts: the stack needs what the program leaves
#else
__attribute__((optimize("O0")))
#endif
#endif
#if (!defined(__GNUC__) && defined(__clang__))
__attribute__ ((optnone))
#endif
void HandleFifoNotEmptyWeakRef(uint32 cmd1,uint32 cmd2){
	
	switch (cmd1) {
		//ARM7 command handler
		#ifdef ARM7
		case (SNEMULDS_SETUP_ARM7):{
			// Reset
			StopSoundSPC();
			/* New shared WRAM of the DSi for the ARM9 (arm9/include/nwram.h): only the
			   ARM7 can open it (SCFG_EXT7 bit 25), and TGDS closes it at boot. Not
			   earlier: the ARM9 start-up of TGDS waits for its SCFG_EXT9 to read as
			   written, with this bit clear. */
			if (__dsimode == true)
				*(vuint32 *)0x04004008 |= 0x02000000;
			
			int i   = 0;
			struct sIPCSharedTGDS * TGDSIPC = getsIPCSharedTGDS();
			uint32 * fifomsg = (uint32 *)&TGDSIPC->fifoMesaggingQueue[0];
			apuCacheSamples = (u32)getValueSafe(&fifomsg[11]); //ARM9 -> ARM7: u32 inApuCacheSamples
			apuCacheSamplesTWLMode = (bool)getValueSafe(&fifomsg[12]);	//ARM9 -> ARM7: bool inApuCacheSamplesTWLMode
			savedROMForAPUCache = (u32*)getValueSafe(&fifomsg[13]);	//ARM9 -> ARM7: u32 * inSavedROMForAPUCache
			
			//Slow down MMX series as they play too fast. Besides, it's assumed cached samples are enabled for these.
			if ( (apuCacheSamplesTWLMode == false) && !(strncmpi((char*)&SNEMULDS_IPC->snesHeaderName[0], "MEGAMAN X", 9) == 0) ){
				sampleRateDivider = spcCyclesPerSec / (MIXRATE / 18); 	//fast samplerate
			}
			else{
				sampleRateDivider = spcCyclesPerSec / (MIXRATE / 17);	//slower samplerate
			}
			
			PocketSPCVersion = 9; //9 == default SPC timers. 10 == faster SPC timers
			if(strncmpi((char*)&SNEMULDS_IPC->snesHeaderName[0], "Yoshi's Island", 14) == 0){
				PocketSPCVersion = 10;
			}
			else if(strncmpi((char*)&SNEMULDS_IPC->snesHeaderName[0], "SUPER MARIOWORLD", 16) == 0){
				PocketSPCVersion = 10;
			}
			else if(strncmpi((char*)&SNEMULDS_IPC->snesHeaderName[0], "Earthbound", 10) == 0){
				PocketSPCVersion = 10;
			}
			else if (strncmpi((char*)&SNEMULDS_IPC->snesHeaderName[0], "DONKEY KONG COUNTRY 3", 21) == 0){
				PocketSPCVersion = 10;
			}
			
			//TWL mode playback is full speed because cached samples are enabled. 
			//NTR mode doesn't have that memory. Try this instead
			else if( (__dsimode == false) && (strncmpi((char*)&SNEMULDS_IPC->snesHeaderName[0], "BREATH OF FIRE", 14) == 0) ){
				PocketSPCVersion = 10;
			}
			
			if(PocketSPCVersion == 9){
                cyclesToExecute = spcCyclesPerSec / (MIXRATE / 8);
            }
            else if(PocketSPCVersion == 10){
                cyclesToExecute = spcCyclesPerSec / (MIXRATE / MIXBUFSIZE); 
            }

			ClearPlayBuffer();
			update_spc_ports(); //APU Ports from SnemulDS properly binded with Assembly APU Core
			ApuReset(apuCacheSamples, apuCacheSamplesTWLMode, savedROMForAPUCache);
			DspReset();
			SetupSoundSPC();
			setValueSafe(&fifomsg[10], (uint32)0);
		}
		break;
		
		case SNEMULDS_APUCMD_RESET: //case 0x00000001:
		{
			if (cmd2 != APU_CMD_NEXT(cmd1))
				break;	//see APU_command_sure()
			// Reset
			StopSoundSPC();
			ClearPlayBuffer();

			SNEMULDS_IPC->APU_ADDR_CNT = 0; 
			ApuReset(apuCacheSamples, apuCacheSamplesTWLMode, savedROMForAPUCache);
			DspReset();

			SetupSoundSPC();
			paused = false;
			SPC_disable = false;
			SNEMULDS_IPC->APU_CMD_DONE = cmd2;
		}
		break;
		case SNEMULDS_APUCMD_PAUSE:{ //case 0x00000002:{
			if (cmd2 != APU_CMD_NEXT(cmd1))
				break;
			// Pause/unpause. The SPC stands still as well, see main()
			if (!paused) {
				StopSoundSPC();
			} else {
				SetupSoundSPC();
			}
			if (SPC_disable)
				SPC_disable = false;        
			paused = !paused;
			SNEMULDS_IPC->APU_CMD_DONE = cmd2;
		}
		break;
		case SNEMULDS_APUCMD_PLAYSPC:{ //case 0x00000003:{ // PLAY SPC
			//Reset APU
			StopSoundSPC();
			
			ClearPlayBuffer();
			
			SNEMULDS_IPC->APU_ADDR_CNT = 0; 
			ApuReset(apuCacheSamples, apuCacheSamplesTWLMode, savedROMForAPUCache);
			DspReset();
			SetupSoundSPC();
			
			//Load APU payload
			//LoadSpc((const u8*)cmd2);
			struct sIPCSharedTGDS * TGDSIPC = getsIPCSharedTGDS();
			uint32 * fifomsg = (uint32 *)&TGDSIPC->fifoMesaggingQueue[0];
			fifomsg[40] = (uint32)0;	//release ARM9 APU_playSpc()
			
			paused = false;
			SPC_disable = false;
		}
		break;
			
		case SNEMULDS_APUCMD_SPCDISABLE:{ //case 0x00000004:{ // DISABLE 
			if (cmd2 != APU_CMD_NEXT(cmd1))
				break;
			SPC_disable = true;
			SNEMULDS_IPC->APU_ADDR_CNT = 0;
			SNEMULDS_IPC->APU_CMD_DONE = cmd2;
		}
		break;        
		
		case SNEMULDS_APUCMD_CLRMIXERBUF:{ //case 0x00000005:{ // CLEAR MIXER BUFFER 
			ClearPlayBuffer();
		}
		break;

		case SNEMULDS_APUCMD_SAVESPC:	//ARM9: APU_copyState(), the SPC is stopped
		case SNEMULDS_APUCMD_LOADSPC:{
			if (cmd2 != APU_CMD_NEXT(cmd1))
				break;
			ApuCopyState((uint8*)SNEMULDS_IPC->APU_STATE_BUFFER, cmd1 == SNEMULDS_APUCMD_LOADSPC);
			SPC_disable = false;
			SNEMULDS_IPC->APU_CMD_DONE = cmd2;
		}
		break;
		#endif

		//ARM9 command handler
		#ifdef ARM9
		case(SNEMULDS_GET_GBAMODE):{
			struct sIPCSharedTGDS * TGDSIPC = TGDSIPCStartAddress;
			uint32 * fifomsg = (uint32 *)&TGDSIPC->fifoMesaggingQueueSharedRegion[0];
			setValueSafe(&fifomsg[0], (uint32)GUI.GBAMacroMode);
		}break;
		#endif
	}
	
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void HandleFifoEmptyWeakRef(uint32 cmd1,uint32 cmd2){
}

//project specific stuff

#ifdef ARM9
__attribute__((section(".dtcm")))
#endif
int ROM_MAX_SIZE = 0;

//APU Ports from SnemulDS properly binded with Assembly APU Core
void update_spc_ports(){
	//must reflect to ipcfifoTGDSUser.h defs
	ADDRPORT_SPC_TO_SNES	=	(uint32)(uint8*)&SNEMULDS_IPC->PORT_SPC_TO_SNES[0];
	ADDRPORT_SNES_TO_SPC	=	(uint32)(uint8*)&SNEMULDS_IPC->PORT_SNES_TO_SPC[0]; 
	ADDR_APU_PROGRAM_COUNTER=	(uint32)(volatile uint32*)&SNEMULDS_IPC->APU_PROGRAM_COUNTER;	//0x27E0000	@APU PC
	
	ADDR_SNEMUL_CMD	=	(uint32)(volatile uint32*)&SNEMULDS_IPC->APU_ADDR_CMD;	//0x027FFFE8	// SNEMUL_CMD
	ADDR_SNEMUL_ANS	=	(uint32)(volatile uint32*)&SNEMULDS_IPC->APU_ADDR_ANS;	//0x027fffec	// SNEMUL_ANS
	ADDR_SNEMUL_BLK	=	(uint32)(volatile uint32*)&SNEMULDS_IPC->APU_ADDR_BLK;	//0x027fffe8	// SNEMUL_BLK
	SNEMULDS_IPC->APU_ADDR_BLKP = (uint8 *)ADDR_SNEMUL_BLK;
	
	//todo: APU_ADDR_CNT: is unused by APU Core?
}


//project specific stuff
u32 apuCacheSamples = 0;
bool apuCacheSamplesTWLMode = false;
u32 * savedROMForAPUCache = NULL;

#ifdef ARM9

void updateStreamCustomDecoder(u32 srcFrmt){

}

void freeSoundCustomDecoder(u32 srcFrmt){

}

#endif


//Libutils setup: TGDS project doesn't use any libutils extensions.
void setupLibUtils(){
	//libutils:
	
	//Stage 0
	#ifdef ARM9
	initializeLibUtils9(
		NULL, //ARM7 & ARM9
		NULL, //ARM9 
		NULL, //ARM9: bool stopSoundStream(struct fd * tgdsStructFD1, struct fd * tgdsStructFD2, int * internalCodecType)
		NULL,  //ARM9: void updateStream() 
		NULL, //ARM7 & ARM9: DeInitWIFI()
		NULL, //ARM9: bool switch_dswnifi_mode(sint32 mode)
		NULL	//ARM9: void userCodeGDBStubProcess()
	);
	#endif
	
	//Stage 1
	#ifdef ARM7
	initializeLibUtils7(
		NULL, //ARM7 & ARM9
		NULL, //ARM7
		NULL, //ARM7
		NULL, //ARM7: void TIMER1Handler()
		NULL, //ARM7: void stopSound()
		NULL, //ARM7: void setupSound()
		NULL, //ARM7: void initARM7Malloc(u32 ARM7MallocStartaddress, u32 ARM7MallocSize);
		NULL, //ARM7 & ARM9: DeInitWIFI()
		NULL, //ARM7: micInterrupt()
		NULL, //ARM7: DeInitWIFI()
		NULL	//ARM7: void wifiAddressHandler( void * address, void * userdata )
	);
	#endif
}