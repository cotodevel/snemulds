#include "InterruptsARMCores_h.h"
#include "ipcfifoTGDSUser.h"
#include "consoleTGDS.h"
#include "dsregs_asm.h"
#include "fs.h"
#include "gfx.h"
#include "cfg.h"
#include "apu.h"
//#include "ram.h"
#include "core.h"
#include "conf.h"
//#include "frontend.h"
#include "main.h"
//#include "font_8x8_uv.h"
#include "ppu.h"
#include "keypadTGDS.h"

//User Handler Definitions

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void IpcSynchandlerUser(uint8 ipcByte){
	switch(ipcByte){
		
		default:{
			//ipcByte should be the byte you sent from external ARM Core through sendByteIPC(ipcByte);
		}
		break;
	}
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void Timer0handlerUser(){
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void Timer1handlerUser(){
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void Timer2handlerUser(){
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void Timer3handlerUser(){
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void HblankUser(){
	/* No more writes to SNEMULDS_IPC->APU_ADDR_CMD here (0xFFFFFFFF, then 0): the ARM7
	   never reads it, and each write to this uncached word took about 190 cycles, 2.6 %
	   of the ARM9 time (mdstest profile). */
	uint32 v;

	if (PPU_line_dma)	/* the lines are set by DMA, see ppu.c */
	{
		PPU_line_hblank();
		return;
	}
	v = REG_VCOUNT;	/* read once: each read of the register is slow */

	if (v >= 192)
	{
		if (v == 192) // We are last scanline, update first line GFX
			PPU_updateGFX(0);
		goto end;
	}

	PPU_updateGFX(v);

	//	h_blank=1;
	end:
	;
	
    //GUI_printf("hblank! \n");	
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void VblankUser(){	
	
	GFX.DSFrame++;
	GFX.v_blank=1;
	PPU_line_vblank();
	struct sIPCSharedTGDSSpecific* TGDSIPCUSER = SNEMULDS_IPC;
	if (CFG.Sound_output){
		TGDSIPCUSER->APU_ADDR_CNT = APU_MAX;
	}
	//GUI_printf("vblank! \n");	
}

#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void VcounterUser(){
	PPU_line_vcount();	/* a change of palette layout, see ppu.c */
}

//Note: this event is hardware triggered from ARM7, on ARM9 a signal is raised through the FIFO hardware
#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void screenLidHasOpenedhandlerUser(){
	
}

//Note: this event is hardware triggered from ARM7, on ARM9 a signal is raised through the FIFO hardware
#ifdef ARM9
__attribute__((section(".itcm")))
#endif
void screenLidHasClosedhandlerUser(){
	
}
