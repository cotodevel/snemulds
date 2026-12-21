# Automated tests of SnemulDS in melonDS

SnemulDS has a test mode built in (`arm9/source/autotest.c`). When the SD
card holds a file `autotest.txt`, SnemulDS loads the ROM that file names and
plays the joypad input it lists, frame by frame. It can also ask for
screenshots and load or save states. The scripts in this folder run such
tests in melonDS, take the screenshots and compare them with reference
pictures. You can also play a game, record the session and turn it into a
test.

With these tools you can:

- check that a change breaks nothing: `check.ps1` runs every test and
  compares each picture with its reference;
- compare two builds without references: `compare.ps1` puts their pictures
  side by side;
- turn a bug you met while playing into a test: `play.ps1`, then `record.ps1`.

The tests count frames of the emulated SNES, not seconds. melonDS runs as
fast as it can, the window does not need focus, and you can work beside it.

## What you need

- **Windows 10 or 11** with PowerShell 5.1 (built in). The runner drives the
  melonDS window through Win32: it does not run on Linux or macOS.
- **Python 3** with Pillow: `python -m pip install pillow`.
- **melonDS, a nightly build** from <https://melonds.kuribo64.net/nightlies.php>
  (Windows x86-64). It must start DSi software without dumped DSi BIOS or
  NAND files. Our tests run on the nightly of 2026-12-10, which reports
  itself as "melonDS 1.1". The 1.1 release (November 2025) is not tested. The
  tests use their own copy of melonDS and never change the settings of the
  melonDS you play with.
- **SNES ROMs**. None are provided. [roms.txt](roms.txt) lists the games the
  tests of [tests/](tests/) use. A test whose ROM is missing is skipped.
- **A build of SnemulDS** (`SNEmulDS.srl`, the DSi build). Use `build.sh`
  (needs the TGDS toolchain, under Linux or WSL), or give your own build to
  any script with `-Srl <file>`.

## Installation

From the root of the repository, in PowerShell:

```powershell
# 1. the work folder, melonDS and the SD card (snemul.cfg)
.\tools\autotest\setup.ps1 -MelonDS C:\Downloads\melonDS-windows-x86_64.zip
# 2. your ROMs: copied under the names the tests use (see roms.txt)
.\tools\autotest\setup.ps1 -Roms D:\SNES
# 3. a build (WSL, TGDS toolchain), or skip and use -Srl <file.srl>
wsl bash tools/autotest/build.sh
# 4. what is there, what is missing
.\tools\autotest\setup.ps1
```

If PowerShell refuses to run scripts, run this once:
`Set-ExecutionPolicy -Scope CurrentUser RemoteSigned`.

Everything the tests write goes to `tools\autotest\work\`, which git
ignores. To put it somewhere else, set the environment variable
`SNEMULDS_TEST_DIR` before running the scripts. The work folder holds:

| | |
|---|---|
| `melonDS\` | the melonDS copy of the tests; its settings are in `melonDS\portable\` |
| `sd\` | the DSi SD card: `SNEmulDS.srl`, `snemul.cfg`, `snes\<ROMs>`; `dsisd.bin` is melonDS's image of it |
| `build\` | the build under test (`build.sh` writes it here) |
| `tests\` | your own tests, save states and recorded sessions |
| `refs\<test>\` | reference pictures |
| `out\` | results of the runs |

`build.sh` reads these environment variables:

- `TGDS_GCC`: the toolchain folder (`DEFAULT_GCC_PATH` of TGDS). The default
  is `/usr/arm-none-eabi/lib/newlib-nano-2.1-nds/6.2_2016q4/`.
- `SNEMULDS_BUILD`: where the build copy lives. The default is
  `~/.cache/snemulds-build`.

It builds in a copy of the repository, so your working tree stays clean. It
keeps the symbols in the ELF files for gdb.

## Everyday use

```powershell
# 1. the references, made once with a build you trust (e.g. master)
.\tools\autotest\check.ps1 -Update -Srl master.srl
# 2. after a change: build, then compare with the references
wsl bash tools/autotest/build.sh
.\tools\autotest\check.ps1                 # every test
.\tools\autotest\check.ps1 nr_MARIO bt_ZELDA
```

`check.ps1` prints one line per test:

```
bt_MARIO                 16s  OK   0.0/0 0.0/0 0.0/0
nr_MARIO                 44s  DIFF 0.0/0 18.5/78 14.2/75 14.9/75 0.5/9 0.5/9 0.5/9 0.5/9
bt_ULTIMA6               76s  FAIL: did not finish (ARM9: data abort (020154A8))
```

- **OK**: every picture matches its reference.
- **DIFF**: at least one picture differs. Each pair of numbers is the share
  of the top screen that differs, then the share of its worst 32×32 block, in %.
- **FAIL**: the test did not reach its `end` line (crash, hang, or time limit).
- **NO REF**: the test has no reference pictures yet (`check.ps1 <test> -Update`).

To see the differences, open `work\out\check\run\<test>\compare.png`
(references above, this run below) or the shots in the same folder.

Look at the references before you trust them. Run `check.ps1 -Update` only on
a build whose pictures are right.

Some other commands:

```powershell
# one test, results in work\out\<test>
.\tools\autotest\run.ps1 nr_ZELDA
# two builds side by side, no references needed: work\out\compare\run\sheet_<test>.png
.\tools\autotest\compare.ps1 -A master.srl -B work\build\SNEmulDS.srl nr_MARIO
# play (menu of your ROMs); on exit the session can become a test
.\tools\autotest\play.ps1
.\tools\autotest\play.ps1 ZELDA
# turn the last session of a game into the test work\tests\rec_ZELDA.txt
.\tools\autotest\record.ps1 ZELDA
```

`run.ps1` shows SnemulDS's debug lines (`AUTOTEST ...`, crashes). The whole
log is `melon.log` in the results folder. Close any melonDS that one of these
scripts opened before you start the next run: they share the SD card.

## Test scripts

A test is a text file, the `autotest.txt` that SnemulDS reads. Name it
`<something>.txt` and put it in `work\tests\` (or in `tools\autotest\tests\`
to share it). The scripts look a test up by its file name, with or without
`.txt`.

```
# comment
rom 0:/snes/MARIO.SMC      the ROM (the extension does not matter: MARIO.SFC is found too)
load 1                     start from a save state (see below)
600 START 10               at SNES frame 600, hold START for 10 frames
900 A+RIGHT 30             several buttons with +
1200 shot title            a screenshot, saved as f1200_title.png
1300 save 2                write save state 2 (copied to the results folder)
1400 keys 0180             from frame 1400 the joypad is exactly 0180 (SNES bits), until
                           the next "keys" line: this is how recorded sessions are replayed
reboots 40 130             reset the game every 130 frames, 40 times, each time a
                           little later: finds boots that hang depending on timing
1500 end                   end of the test
```

The buttons are A, B, X, Y, L, R, START, SELECT, UP, DOWN, LEFT and RIGHT.
Events must be sorted by frame. The frame count starts at power-on, or at
the save state for a test with `load`.

The tests of [tests/](tests/):

| | |
|---|---|
| `bt_<GAME>` | power-on, no input, pictures at frames 300, 600 and 900 |
| `nr_<GAME>` | power-on, then START, A and a few moves, about one picture every 300 frames |

**Save states.** A test with `load N` needs the state in a file next to it,
with the same name and the extension `.state`: `work\tests\my_test.txt`
needs `work\tests\my_test.state`. To make one, run a script that saves at
the right frame (`2000 save 1`, then `2001 end`). Take `<GAME>.sm1` from its
results folder and rename it. SnemulDS loads the state after 180 frames of
boot: older state files do not hold the sound processor (SPC), and need the
sound driver the game sends at boot. The time a load takes depends on the
SD card, so a test started from a state can be one frame off from run to
run. If a picture differs only by such a shift, keep it as a second
reference: `check.ps1 <test> -Add`.

Tests borrow the save state slots they name. Your own states of that game,
made with `play.ps1` (`<GAME>.sm0` to `.sm7` next to the ROM), are put aside
during the run and come back afterwards.

**A known failure.** A line `# known failure: <why>` in a test makes
`check.ps1` skip it unless you name it.

## Recorded sessions

During any run, SnemulDS logs each change of the joypad (`INPUT <frame>
<hex>`). Every 60 frames it also logs checksums of the SNES WRAM and VRAM
(`HASH <frame> ...`). `play.ps1` starts the game with such a run. When you
close melonDS, it offers to call `record.ps1`, which writes:

- `work\tests\rec_<GAME>.txt`: the replay, ending with a picture;
- `rec_<GAME>.expected`: the checksums of the session;
- `work\refs\rec_<GAME>\`: the last picture of a first replay, the reference.
  Check that it shows where you stopped playing.

`check.ps1` replays the session and compares its last picture. It also
prints the first frame where SNES memory differs from the session. That line
is only a hint: the sound processor runs on its own clock, so a replay can
drift a little without any bug. The picture decides.

A state loaded or saved from the SnemulDS menu during the session cannot be
replayed: the replay stops just before the first one.

## How it works

- The SD card is the folder `work\sd`. melonDS keeps an image of it
  (`dsisd.bin`) in sync with the folder, file by file, by date. That is why
  the scripts give the files they copy there the current date. melonDS writes
  the files that SnemulDS changed back to the folder when it quits. Close it
  from its window, not by killing it.
- SnemulDS writes its messages on the no$gba debug channel. melonDS prints
  them on its standard output, which the scripts save as `melon.log`. When
  SnemulDS writes `AUTOTEST shot <name> frame <n>`, it waits about 3 DS
  seconds while the script takes the screenshot. The script then stops at
  `AUTOTEST end`. To print your own traces from the emulator, call
  `autotest_log(fmt, ...)`.
- Screenshots are taken from the melonDS window, at a fixed window size.
  Each one is reduced to the DS resolution: 256×384, top screen above. The
  pictures are therefore exact DS pixels, and two machines get the same
  ones. Only the top screen, the SNES picture, is compared.
- Each run sets the melonDS options the tests need: DSi mode, direct boot,
  built-in BIOS, the SD folder, screen layout, no on-screen messages, no
  cheats, and speed. All your other melonDS settings are kept.

## Limits

- melonDS is not a console. Its timing is fixed and repeatable, so it can
  hide races between the two processors, and speed figures mean nothing
  there. A console is still needed for those.
- The emulated sound processor runs on the ARM7, on its own clock. A test
  can differ a little from one run to the next, and a picture taken while
  something moves fast can be a frame off. Run a test again before you call
  a difference a regression.
- The reference pictures belong to your ROM versions and your machine's
  runs: make them yourself (`check.ps1 -Update`). They are not shared.

## Files

| | |
|---|---|
| `setup.ps1` | creates the work folder, installs melonDS, copies ROMs, checks |
| `run.ps1` | runs one test |
| `check.ps1` | runs tests and compares them with their references |
| `compare.ps1` | runs tests on two builds, side by side |
| `play.ps1`, `record.ps1` | play a game, turn the session into a test |
| `build.sh` | builds SnemulDS into the work folder |
| `common.ps1` | paths, melonDS settings, screenshots, save state slots |
| `py\` | picture comparison, replay scripts, checksums, SD card setup |
| `tests\` | the shared tests; [roms.txt](roms.txt): the ROMs they use |
