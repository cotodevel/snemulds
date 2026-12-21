# GSU ("Super FX") core for SNEmulDS

A new, self-contained emulation of the GSU coprocessor, written in portable
C, with the test suite that validates it. It is meant to replace the old
SuperFX module of SNEmul (whose glue is still present, disabled, in
`arm9/source/snes.c` and `core.c`).

**Status**: the C core is complete and passes all its tests on a PC. It is
wired into the emulator (`arm9/source/superfx_glue.c`, `gsu_ds.c`): Yoshi's
Island is playable in TWL (DSi) mode. Tests of the emulator itself, with
games: [tools/autotest](../tools/autotest/README.md).

| File | |
|---|---|
| [gsu.h](gsu.h), [gsu.c](gsu.c) | the core: 6 functions, no dependency on the emulator |
| [SPEC.md](SPEC.md) | the behaviour implemented, opcode by opcode, and the known differences |
| [INTEGRATION.md](INTEGRATION.md) | how to plug it into `arm9/`, and the CPU budget problem |
| [tests/](tests/) | everything below |

## The core in short

```c
gsu_reset(&config);            /* register image, ROM, RAM                 */
steps = gsu_run(650);          /* runs while GO is set, at most 650 opcodes */
gsu_cache_flush();             /* the SNES cleared GO                      */
gsu_get_debug(&d); gsu_set_debug(&d);   /* debugger, save states           */
```

The SNES side reads and writes the 0x300-byte register image directly;
`gsu_run` loads it on entry and stores it on exit.

One interpreter loop with a single `switch`; registers, flags and prefix
state live in local variables for the duration of a time slice; ROM, RAM
and screen accesses are bounded by construction (tables and masks), so no
GSU program can make the core read or write outside the host buffers.

## Tests

They run on a PC (gcc or clang, make; Linux, WSL or MinGW), in well under a
second for the everyday ones.

```
cd tests
make test                 # unit tests + golden regression test
make sanitize             # the same under ASan + UBSan
make diff ORACLE_DIR=...  # differential test against the old module
make bench [ORACLE_DIR=...]
make golden-update        # after an intended change of behaviour
python3 mutation.py       # are the tests able to see a bug? (minutes)
```

On Windows with WSL: `tests\run_tests.bat [target]`.

| Test | What it does | Needs |
|---|---|---|
| `test_unit.c` | 1660 checks written from the specification: every instruction and addressing form, flags, pipeline and delay slots, prefixes, banking, plotting in every depth and height, sessions cut into slices, save/restore, bad configurations | nothing |
| `test_golden.c` + `golden.h` | 400 generated programs (5.7 million steps); a checksum of registers, internal state and RAM after every slice is compared with the recorded one. Fails if any of the 1024 (ALT mode, opcode) pairs was not executed | nothing |
| `test_diff.c` | runs random programs in lockstep on the new core and on the old SNEmul module, compares all registers and state after every slice and the RAM at the end; on a mismatch, finds the exact step and prints both states | the old sources (`ORACLE_DIR`), compiled as they are |
| `mutation.py` | injects ~1100 single-token bugs into `gsu.c` and checks that the two self-contained tests notice | python3 |
| `bench.c` | steps per second, new core vs old module | |

`ORACLE_DIR` is the directory of the old `sfxemu.c` / `sfxinst.c` (SNEmul
for DOS). Those files are not part of this repository and are not needed
for `make test`: once the differential test had shown that both
implementations agree, the golden file froze that behaviour.

For the differential test the core is built with `GSU_LEGACY_COMPAT`, which
reproduces five defects of the old module so that an exact match can be
required. The default build — the one to ship — follows the hardware
documentation instead. See [SPEC.md](SPEC.md), section 11.

### Results

| | |
|---|---|
| Unit tests | 1660 checks, 0 failures |
| Golden test | 400 scenarios, 0 failures, 1024 / 1024 pairs executed |
| Sanitizers | clean (ASan + UBSan, unit + golden, including scenarios with hostile register values) |
| Differential test | 30 000 scenarios, 476 million steps compared, 0 mismatches, 1024 / 1024 pairs |
| Mutation testing | 938 valid mutants, 919 detected (98.0 %); the 19 survivors were reviewed: equivalent code, or undefined behaviour that only the sanitizer build can see |
| Speed on a PC (x86-64, `-O2`) | 470–490 M steps/s on random code, 610–620 M on a rendering loop; the old module: 430–450 and 545 |
| ARM build | compiles warning-free for ARM946E-S (clang, `-Os -marm -Werror`): about 7 KB of code + 1 KB of data |

## Provenance and licence

GPL v2 or later, like SNEmulDS.

The old module was a lightly modified copy of the GSU emulation of a 1997
emulator whose licence is not GPL-compatible, which is why it had to go.
`gsu.c` was written from the hardware documentation, with a different
architecture (one loop and one `switch` instead of a table of 1024
functions, different state layout, different memory access scheme), with
the help of an AI assistant (Claude). It is not a formal clean-room work:
the old sources were available and are used as a test oracle, as a
compiled black box.

`tests/similarity.py` measures the token-level overlap between two sets of
C files. Between `gsu.c` and the old module it is at the level of
unrelated code from the emulator: 0.2 % of 10-token sequences, 0 % of
16-token sequences, the longest shared sequence being a `for` loop header.

## Limits

- Never tried with a real game. The tests show that the core does what the
  specification says and what the old module did; they cannot show that
  the specification is right where the documentation is thin (see the last
  table of [SPEC.md](SPEC.md)).
- The code cache is not emulated as a separate memory: fine for normal
  programs, wrong for code that exists only in the cache RAM.
- No cycle timing: the host decides how many opcodes run per scan line.
- Speed on the DS is the open problem; see
  [INTEGRATION.md](INTEGRATION.md), section 5.

## Next steps

1. Wire the C core into `arm9/` and get a first game to boot in TWL mode
   ([INTEGRATION.md](INTEGRATION.md)).
2. Write `gsu_run` in ARM assembly, validated by the same unit and golden
   tests (cross-compiled, run under an ARM user-mode emulator), with the C
   version kept as the reference.
3. Tune the number of GSU steps per scan line.
