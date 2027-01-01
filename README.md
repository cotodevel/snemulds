![SnemulDSDS](img/snemulDS-TWL.png)

# SnemulDS 0.7 [NTR/TWL SDK: TGDS1.65]

[Stable Release]:
Default game session (No coprocessor) / CX4:
	- http://github.com/cotodevel/SnemulDS/archive/TGDS1.65.zip

DSP-1: Plays DSP-only games! There are some sprite issues, and speed is a bit slower, but hey these play!
	- http://github.com/cotodevel/SnemulDS/archive/dsp.zip

S-DD1 (NTR AND TWL hardware supported!): Added S-DD1 co processor support! Street Fighter Alpha 2 is fully playable now. Star Ocean is UNSUPPORTED. 
	- http://github.com/cotodevel/SnemulDS/archive/sdd1.zip

Usage:
    - Download ALL .zip files from [Stable Release] and copy ALL files per .zip file from /release/arm7dldi-[ntr/twl], in SD:/ root. [ntr] mode is for DS mode, and [twl] for DSi mode. 
		(If it prompts for overwrite: Yes to All)
    - Create a /snes folder in SD: root, and put your homebrew games on it.
	- Put the SD card back into the console, turn it on. 
	- If DSi mode, boot Unlaunch, then boot ToolchainGenericDS-multiboot.srl, then SnemulDS.srl. Otherwise if DS mode, boot ToolchainGenericDS-multiboot.nds, then SnemulDS.nds.
	- Rejoice
	
Gameboy Macro Mode:
	- At SnemulDS boot, press Down + X (vblank fast) or Up + X (vblank full) to enable it. Optionally, the option is selectable from the touchscreen User Interface. 
		These key combinations provide a way for using SnemulDS on NTR/TWL hardware where the touchscreen is not working.
	
Properly Saving / Loading SRAM:
	- Save in-game, check Options -> SRAM saving and wait for a "SRAM written" message to appear. 

Screen Sync (Vblank Enabled / Vblank Disabled):
	- By default, Vblank fast is recommended. Some specific games may need Vblank disabled.
	- The speed is limited in every mode: a game never runs faster than on a SNES (60 frames per second, 50 for a PAL game).
	  Vblank full also waits for the screen at each picture: a game that is late gets slower with it.
	
TWL Mode:
	-SnemulDS TWL mode has extended memory (16MB), so games like Donkey Kong Country 3 are 100% beatable, but beware, save often as the game tends to crash sometimes.
	-SuperFX games (Star Fox, Yoshi's Island...) need TWL mode: they do not run with SNEmulDS.nds.

Megaman X series are 100% beatable on DS/DSLite/DSi/3DS (TGDS1.65 branch):
	[DS Phat, DS Lite & DSi / 3DS]:
		- Megaman X1 on SnemulDS requires "Mega Man X (US) (v1.1)":
		MD5: 8998f2d66a84c1d44ab6387db7314efd
		SHA1: 404f160bbb1a5e9d3e0bfd38edaa448984040899
		SHA256: 152eb370f988b33291d2dddfc48abb42bfa236a08ddc7362e07dd2795e3e37d0
		SHA512: 8b7de3bfa15e192cb1fb5128cba64ef629813a1d3782c7f57dc2f93b0b06a1565aa256f60fa5b550a1241e8e536b18bb27d4e210937d4b4329739e2990136f0b
		
		- Megaman X2 and Megaman X3 are supported by default.
	
	-Megaman X3 Zero Project is compatible on SnemulDS TWL (DSi only) due to lack of RAM.

snemul.cfg:
	It's automatically generated if missing as well kept persistently in the filesystem's SD: root.
	Optionally, you can rebuild it from the "Options" tab, (overwriting the older one) through the button "Config: Reset now" anytime.
	This, because an invalid snemul.cfg may cause known games to not boot anymore, so you can rebuild it anytime without requiring a PC.
	ShowSpeed = 1 in the [Global] section shows the emulation speed (in %) at the bottom left of the main menu.
	SuperFXFrameSkip = 0 to 4 in the [Global] section: SNES frames not drawn after a drawn one, in the SuperFX games only (Star Fox, Yoshi's Island...).
	0 draws every frame, slower. 4, or no line: frames are skipped only while the game is late.
	SpeedLimit = 0 in the [Global] section: no speed limit, a game may run faster than on a SNES (TWL mode above all). 1, or no line: limited.

#################################################################################################
Changelog:

SnemulDS 0.7:
	- Added SuperFX (GSU) co processor support, in TWL mode only (SNEmulDS.srl): Star Fox and Yoshi's Island are playable.
	  Star Fox runs at 80 to 100% of its speed in flight on a DSi booted with Unlaunch. Yoshi's Island is not at full speed yet.
	- DSi: the SNES RAM, the SuperFX RAM and the start of the ROM go in the new shared WRAM, which is faster, when the loader gives access to it (Unlaunch does).
	- DSi: the language and the touchscreen calibration are read from the settings of the console. The menus are no longer in Japanese and the touchscreen works.
	  English and a default calibration are used when the settings are not found.
	- Faster display: the registers of each line are set by H-blank DMA, and only the changed tiles are converted again.
	- Faster CPU: the wait loops of the games skip the rest of the line.
	- Sound: fixed boot hangs and lost bytes between the 65816 and the SPC. Save states now hold the SPC.
	- Fixed the Ultima VI crash, the Super Bomberman 5 black screen, a white screen at boot and the Super Castlevania IV fence drawn behind the sprites.
	- snemul.cfg: new ShowSpeed and SuperFXFrameSkip lines (see above). The ROM list works again.
	- Since 0.6d, by cotodevel: Donkey Kong Country 3 playable, mosaic effects, sound at the right speed with fewer clicks, sleep mode fixed,
	  no more SD corruption when the lid closes, several HiROM games no longer crash, TGDS software of 2026-12-29.
	
SnemulDS 0.6d:
	- Added CX4 co processor support! Megaman X2 / Megaman X3 it's entirely playable now. (tweak sprite priority settings if necessary)
	- fixed even more CPU bugs. This narrows down games not booting due to cross-boundary pages or to APU synchronization issues!
	
SnemulDS 0.6c:
	- fix TWL mode touchscreen!
	
SnemulDS 0.6c alpha:
	- TWL support! Currently tested on no&gba. Some lag may happen between loading screens. 
	- Fixed a ton of issues (a work of at least 3 years, related with TGDS SDK, mostly memory issues, codebase stability, interrupts, arm7 dldi support, arm7 sd twl support, etc)
	- Fixed codebase mostly to have a better user-experience, and of course all the changes were merged into NTR version as well.
	
SnemulDS 0.6b:
	- Fix compatibility with more cards, also restored compatibility to be the same as the one developed by Archeide.

SnemulDS 0.6a:
	- A ton of stuff. Add SnemulDS to TGDS. NTR mode only.

SnemulDS 0.6:
	- used old SnemulDSx sources, which were broken.

Known issues:
	-   Fix Mode 0 (no transparency/broken)

Many thanks to:

Archeide for the emulator & source code
Bubble2k for CPU core
Gladius for Sound Core
PeterLemon for CPU tests
#################################################################################################


Coto.