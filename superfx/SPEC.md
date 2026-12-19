# GSU ("Super FX") — behaviour implemented by `gsu.c`

This is the specification the core and its unit tests were written from. It
describes the chip as a program running on it, or the SNES program driving
it, can observe it. Section 11 lists every place where the core knowingly
differs from the old SNEmul module or from the hardware documentation.

Sources: the public hardware documentation (nocash's *fullsnes*, chapter
"SNES Cart GSU-n"), and, where that documentation is silent, experiments on
the SuperFX module of SNEmul for DOS used as a black box (see
[README.md](README.md)).

Notation: `$` and `0x` are hexadecimal. "Image" is the 0x300-byte buffer
holding `$3000-$32FF`.

## 1. Registers

| Image offset | Name | Size | Notes |
|---|---|---|---|
| `00`–`1F` | R0–R15 | 16 bit, little endian | see below |
| `30` | SFR | 16 bit | status and flags |
| `33` | BRAMR | 8 | backup RAM write enable; not used by the core |
| `34` | PBR | 8 | program bank |
| `36` | ROMBR | 8 | bank used for ROM data read through R14 |
| `37` | CFGR | 8 | bit 7: mask the STOP interrupt; bit 5: fast multiplier (ignored) |
| `38` | SCBR | 8 | screen base, in units of 1 KiB from the start of the RAM |
| `39` | CLSR | 8 | bit 0: 21 MHz; only the host uses it (time slice length) |
| `3A` | SCMR | 8 | bits 0-1 depth, bits 2 and 5 height, bit 3 RAN, bit 4 RON |
| `3B` | VCR | 8 | chip version; the core never writes it, the host may |
| `3C` | RAMBR | 8 | bank used for RAM data, 2 bits |
| `3E` | CBR | 16 bit | cache base |
| `100`–`2FF` | cache RAM | 512 bytes | see section 9 |

Registers with a role:

| Register | Role |
|---|---|
| R0 | default source and destination |
| R1, R2 | X and Y for `PLOT` / `RPIX` |
| R4 | low word of `LMULT` |
| R6 | multiplier of `FMULT` / `LMULT` |
| R7, R8 | inputs of `MERGE` |
| R11 | return address written by `LINK` |
| R12, R13 | counter and target of `LOOP` |
| R14 | ROM data address; writing it refills the ROM buffer |
| R15 | program counter |

SFR bits: `0002` Z, `0004` CY, `0008` S, `0010` OV, `0020` G (running),
`0040` R, `0100` ALT1, `0200` ALT2, `0400` IL, `0800` IH, `1000` B,
`8000` IRQ. The core owns Z, CY, S, OV, G, ALT1, ALT2, B and IRQ; the other
bits are left as the host wrote them.

State that is **not** in the image (see `gsu_debug`): the prefetched opcode
byte, the source and destination register numbers selected by prefixes, the
colour register, the plot option register, the ROM buffer, the last RAM
address (for `SBK`) and whether a `CACHE`/`LJMP` happened since the last
flush.

## 2. Memory as seen by the GSU

A bank number is 7 bits (bit 7 of PBR/ROMBR is ignored).

| Bank | Content |
|---|---|
| `00`–`3F` | ROM, one 32 KiB block per bank. `$8000-$FFFF` is the block; `$0000-$7FFF` mirrors it |
| `40`–`5F` | ROM, 64 KiB per bank: bank `40+n` holds blocks `2n` and `2n+1` |
| `70`–`73` | cartridge RAM (code can run from it) |

The GSU reaches at most 2 MiB of ROM (64 blocks); a larger image is clamped.
Block numbers wrap around the number of blocks present, so a ROM whose size
is not a power of two mirrors modulo its own size.

Data RAM is addressed by `RAMBR:address`, masked to the RAM size (32 KiB to
256 KiB, power of two). A 16-bit access puts the low byte at `address` and
the high byte at `address XOR 1`; the short forms (`LMS`/`SMS`) use
`address` and `address + 1` (their address is always even).

## 3. Running

A *step* is one opcode byte taken from the pipeline: a prefix is a step, an
immediate operand is not.

`gsu_run(n)`:

1. Loads the state from the image.
2. Checks that the GSU may execute at `PBR:R15`. It may when
   - the address is inside the cache window (`CBR` to `CBR+511`) and a
     `CACHE`/`LJMP` happened since the last flush; or
   - SCMR.RON is set and: PBR < `40` with R15 ≥ `$8000`; or PBR in
     `40`–`5F`; or PBR in `70`–`73` with SCMR.RAN set.

   A program resumed after a slice may also be below `$8000` in banks
   `00`-`3F`: that half mirrors the upper one and programs do run there.

   Otherwise G is cleared and nothing else happens.
3. Clears SFR.IRQ and refills the ROM buffer from `ROMBR:R14`, except when
   it resumes a program cut by the previous slice and R14 has not changed:
   the buffer keeps its byte even if the program changed ROMBR since.
4. If G is set, executes up to `n` steps, stopping early at `STOP`.
5. Writes the state back and returns the number of steps executed.

The result does not depend on how a session is cut into slices.

### Pipeline

The GSU always holds one prefetched byte. Executing an opcode first fetches
the following byte, then performs the operation. Consequences:

- While an opcode executes, R15 reads as the address of the byte after it
  (after its operands for multi-byte opcodes).
- Writing R15 (jump, branch, `LOOP`, or any operation whose destination is
  R15) only changes where the *next* fetch happens: the byte already
  prefetched still executes (delay slot). If that byte is the first byte of
  a multi-byte instruction, its operands come from the jump target.
- After reset the pipeline holds a `NOP`: the first step of the first
  session executes that `NOP`, the opcode at R15 runs second.

`STOP` clears G, sets SFR.IRQ unless CFGR bit 7 is set, clears the plot
options, drops the prefetched byte (the pipeline holds `NOP` again) and
ends the slice. R15 is left at the address of `STOP` plus 2.

## 4. Prefixes

| Opcode | Effect |
|---|---|
| `3D` ALT1 | sets ALT1, clears B |
| `3E` ALT2 | sets ALT2, clears B |
| `3F` ALT3 | sets ALT1 and ALT2, clears B |
| `1n` TO Rn | destination = Rn (when B is clear) |
| `2n` WITH Rn | source = destination = Rn, sets B |
| `Bn` FROM Rn | source = Rn (when B is clear) |

With B set, `1n` is `MOVE Rn,Rs` and `Bn` is `MOVES Rd,Rn` — complete
instructions.

Every complete instruction resets the state: ALT1 = ALT2 = B = 0, source =
destination = R0. Branches (`05`–`0F`) are the exception: they leave the
prefix state untouched, so a prefix placed before a branch applies to the
instruction executed after it.

"ALT mode" below is `ALT1 + 2·ALT2` (0 to 3). When an opcode has fewer than
four forms, the unused modes fall back as shown.

## 5. Opcodes

`s` is the source register value, `d` the destination register, `n` the low
nibble of the opcode. Flags not mentioned are unchanged. "ZS" means Z and S
from the 16-bit result.

| Opcode | Mode 0 | Mode 1 (ALT1) | Mode 2 (ALT2) | Mode 3 (ALT3) |
|---|---|---|---|---|
| `00` | STOP | = | = | = |
| `01` | NOP | = | = | = |
| `02` | CACHE | = | = | = |
| `03` | LSR | = | = | = |
| `04` | ROL | = | = | = |
| `05`–`0F` | BRA BGE BLT BNE BEQ BPL BMI BCC BCS BVC BVS | = | = | = |
| `10`–`1F` | TO Rn / MOVE Rn,s | = | = | = |
| `20`–`2F` | WITH Rn | = | = | = |
| `30`–`3B` | STW (Rn) | STB (Rn) | STW | STB |
| `3C` | LOOP | = | = | = |
| `3D` `3E` `3F` | ALT1 ALT2 ALT3 | | | |
| `40`–`4B` | LDW (Rn) | LDB (Rn) | LDW | LDB |
| `4C` | PLOT | RPIX | PLOT | RPIX |
| `4D` | SWAP | = | = | = |
| `4E` | COLOR | CMODE | COLOR | CMODE |
| `4F` | NOT | = | = | = |
| `50`–`5F` | ADD Rn | ADC Rn | ADD #n | ADC #n |
| `60`–`6F` | SUB Rn | SBC Rn | SUB #n | CMP Rn |
| `70` | MERGE | = | = | = |
| `71`–`7F` | AND Rn | BIC Rn | AND #n | BIC #n |
| `80`–`8F` | MULT Rn | UMULT Rn | MULT #n | UMULT #n |
| `90` | SBK | = | = | = |
| `91`–`94` | LINK #n | = | = | = |
| `95` | SEX | = | = | = |
| `96` | ASR | DIV2 | ASR | DIV2 |
| `97` | ROR | = | = | = |
| `98`–`9D` | JMP Rn | LJMP Rn | JMP | LJMP |
| `9E` | LOB | = | = | = |
| `9F` | FMULT | LMULT | FMULT | LMULT |
| `A0`–`AF` | IBT Rn,#pp | LMS Rn,(yy) | SMS (yy),Rn | LMS |
| `B0`–`BF` | FROM Rn / MOVES d,Rn | = | = | = |
| `C0` | HIB | = | = | = |
| `C1`–`CF` | OR Rn | XOR Rn | OR #n | XOR #n |
| `D0`–`DE` | INC Rn | = | = | = |
| `DF` | GETC | GETC | RAMB | ROMB |
| `E0`–`EE` | DEC Rn | = | = | = |
| `EF` | GETB | GETBH | GETBL | GETBS |
| `F0`–`FF` | IWT Rn,#xxxx | LM Rn,(xxxx) | SM (xxxx),Rn | LM |

### Data movement

- `MOVE Rn,s`: Rn = s. No flags.
- `MOVES d,Rn`: d = Rn. ZS; OV = bit 7 of the value.
- `IBT Rn,#pp`: Rn = sign-extended byte. `IWT Rn,#xxxx`: Rn = word.
- `LDW (Rn)`: d = word at Rn. `LDB (Rn)`: d = byte, zero-extended.
- `STW (Rn)`: word s to Rn. `STB (Rn)`: low byte of s.
- `LM Rn,(xxxx)` / `SM (xxxx),Rn`: word at an absolute address.
- `LMS Rn,(yy)` / `SMS (yy),Rn`: word at address `yy × 2` (`0`–`$1FE`).
- `SBK`: word s to the address used by the most recent RAM access
  (`LDW LDB STW STB LM SM LMS SMS`).
- None of the loads and stores change flags.

### Arithmetic and logic

| Instruction | Result | Flags |
|---|---|---|
| ADD / ADC | d = s + operand (+ CY) | ZS, CY = carry out, OV = signed overflow |
| SUB / SBC | d = s − operand (− 1 + CY) | ZS, CY = no borrow, OV = signed overflow |
| CMP Rn | as SUB, result discarded | as SUB |
| AND / BIC | d = s AND operand / s AND NOT operand | ZS |
| OR / XOR | d = s OR / XOR operand | ZS |
| NOT | d = NOT s | ZS |
| INC Rn / DEC Rn | Rn ± 1 | ZS |
| LSR | d = s >> 1 | ZS, CY = bit 0 of s |
| ASR | d = s >> 1, sign kept | ZS, CY = bit 0 of s |
| DIV2 | as ASR, except s = `$FFFF` gives 0 | ZS, CY = bit 0 of s |
| ROL | d = (s << 1) + CY | ZS, CY = bit 15 of s |
| ROR | d = (s >> 1) + (CY << 15) | ZS, CY = bit 0 of s |
| SWAP | d = bytes of s exchanged | ZS |
| SEX | d = low byte of s, sign-extended | ZS |
| LOB | d = low byte of s | Z, S from that byte (S = bit 7) |
| HIB | d = high byte of s | Z, S from that byte (S = bit 7) |
| MULT | d = signed low byte of s × signed low byte of operand | ZS |
| UMULT | same, unsigned | ZS |
| FMULT | d = bits 31-16 of signed s × signed R6 | ZS, CY = bit 15 of the product |
| LMULT | same, and R4 = bits 15-0 of the product | same |
| MERGE | d = (R7 AND `$FF00`) + (R8 >> 8) | see below |

The immediate forms (`#n`) use the low nibble of the opcode, 0 to 15, as the
operand.

`LMULT` with R4 as destination: R4 ends up holding the high word, and CY is
bit 15 of that word.

`MERGE` flags, from the result `v`: S = `v AND $8080` ≠ 0; OV = `v AND
$C0C0` ≠ 0; CY = `v AND $E0E0` ≠ 0; **Z is set when** `v AND $F0F0` **≠ 0**.

Any instruction whose destination is R14 refills the ROM buffer; any whose
destination is R15 jumps (section 3).

### Control flow

- Branches: one signed displacement byte. Target = address of the byte
  following the displacement + displacement. Conditions:
  BGE S = OV; BLT S ≠ OV; BNE Z = 0; BEQ Z = 1; BPL S = 0; BMI S = 1;
  BCC CY = 0; BCS CY = 1; BVC OV = 0; BVS OV = 1.
- `JMP Rn` (n = 8–13): R15 = Rn.
- `LJMP Rn`: PBR = Rn (7 bits), R15 = s, CBR = s AND `$FFF0`, cache marked
  as used.
- `LOOP`: R12 = R12 − 1, ZS from it; if not zero, R15 = R13.
- `LINK #n` (n = 1–4): R11 = address of the byte following `LINK` + n.
- `CACHE`: CBR = (address of the byte following `CACHE`) AND `$FFF0`, cache
  marked as used.

## 6. ROM buffer

One byte, read from `ROMBR:R14`:

- every time a GSU instruction writes R14 (with the ROMBR in force at that
  moment);
- at the start of every `gsu_run` that passes the check of section 3.

Changing ROMBR with `ROMB` does not refill it.

- `GETB`: d = buffer. `GETBH`: d = (s AND `$00FF`) + (buffer << 8).
  `GETBL`: d = (s AND `$FF00`) + buffer. `GETBS`: d = buffer, sign-extended.
  No flags.
- `GETC`: colour register = buffer, through the rules of section 7.
- `RAMB`: RAMBR = s AND 3. `ROMB`: ROMBR = s AND `$7F`.

SFR.R (ROM read pending) is never set by the core: the read is instantaneous.

## 7. Colour register and plot options

`CMODE`: plot options (POR) = low byte of s.

| POR bit | Meaning |
|---|---|
| 0 | plot colour 0 too (transparency off) |
| 1 | dithering |
| 2 | `COLOR`/`GETC` copy the high nibble of the value into the low nibble |
| 3 | `COLOR`/`GETC` only replace the low nibble of the colour register |
| 4 | OBJ layout, whatever the height in SCMR |

`COLOR` (value = low byte of s) and `GETC` (value = ROM buffer):

1. if POR bit 2: value = (value AND `$F0`) + (value >> 4);
2. if POR bit 3: colour = (colour AND `$F0`) + (value AND `$0F`);
   otherwise colour = value.

## 8. Frame buffer

The screen is a block of the cartridge RAM starting at `SCBR × 1024`. It is
made of 8×8 tiles in the SNES bitplane format, stored column after column,
so that it can be sent to VRAM by DMA as it is.

Depth (SCMR bits 1-0):

| MD | Colours | Planes | Bytes per tile |
|---|---|---|---|
| 0 | 4 | 2 | 16 |
| 1 | 16 | 4 | 32 |
| 2 | reserved | 4 | 64 |
| 3 | 256 | 8 | 64 |

Height (SCMR bit 5 : bit 2): 0 = 128 lines, 1 = 160, 2 = 192, 3 = OBJ.
POR bit 4 forces OBJ.

Tile number of pixel (x, y), both 8 bit (low bytes of R1 and R2):

- 128 / 160 / 192 lines: `(x / 8) × (16 / 20 / 24) + y / 8`
- OBJ: `(y AND $80) × 4 + (x AND $80) × 2 + (y AND $78) × 2 + (x AND $78) / 8`
  (four 128×128 quadrants, each stored row after row)

Address of the pixel's first byte = screen base + tile × bytes per tile +
`(y AND 7) × 2`. Plane `p` is at that address `+ (p / 2) × 16 + (p AND 1)`.
The pixel is bit `7 − (x AND 7)` of each of those bytes. Addresses wrap
inside the RAM; `y` is not checked against the screen height.

`PLOT`:

1. R1 = R1 + 1 (always).
2. colour `c` = colour register.
3. 4 and 16 colours (and the reserved depth): if POR bit 1 and `(x XOR y)`
   is odd, `c = c >> 4`. Then, unless POR bit 0, nothing is drawn when
   `c AND $0F` is 0.
4. 256 colours: no dithering. Unless POR bit 0, nothing is drawn when `c` is
   0 — or when `c AND $0F` is 0 if POR bit 3 is set.
5. Each plane `p` of the pixel receives bit `p` of `c`.

`RPIX`: d = the pixel's colour, read back from the planes. ZS. R1 is not
changed.

## 9. Code cache

The chip can copy 512 bytes of code to an internal RAM (the 512 bytes at
`$3100-$32FF`) and run it from there, which is faster and leaves the ROM
bus free.

What the core models:

- CBR is set by `CACHE` and `LJMP`, and reset when the SNES halts the GSU
  (`gsu_cache_flush`);
- a session may start inside the cache window even when the SNES owns the
  ROM (section 3).

What it does not: the cache as a separate copy. Code is always fetched from
ROM or RAM through PBR. A program is therefore unaffected as long as the
cached code and the memory it was copied from stay identical — which is
what the timing-independent behaviour of every normal program relies on.
`gsu_cache_write` is a hook for a host that wants more; it does nothing
today. See 11.2.

## 10. Reset

`gsu_reset` clears the whole image (so every register reads 0) and the
internal state; the pipeline holds `NOP`. The host writes VCR afterwards if
it wants a version number there (1 for the first chip, 4 for GSU2).

## 11. Known differences

### 11.1 With the SuperFX module of SNEmul for DOS

That module is derived from a 1997 emulator and has defects. The default
build of `gsu.c` follows the hardware documentation; defining
`GSU_LEGACY_COMPAT` reproduces the old behaviour instead, which is what
lets the differential test require an exact match.

| # | Subject | Old module (`GSU_LEGACY_COMPAT`) | Default build |
|---|---|---|---|
| 1 | `BIC Rn` | computes `AND Rn` (`BIC #n` is right) | AND NOT |
| 2 | `RPIX` | flags untouched | Z and S from the colour read |
| 3 | `PLOT`, 256 colours, transparency | only tested when POR bit 4 (OBJ) is set, on the low nibble | tested on 8 bits, or on the low nibble when POR bit 3 is set |
| 4 | `DIV2` | −1 **and −2** give 0 | only −1 gives 0 |
| 5 | SNES halts the GSU | CBR kept | CBR = 0 |
| 5c | slice ending at `$0000-$7FFF` of banks `00`–`3F` | the program is stopped | it goes on |
| 5b | ROM buffer when a slice resumes a program | read again from `ROMBR:R14` | kept, unless the SNES wrote R14 |

Differences that exist in both builds (the differential test works around
them, see the comments in `tests/`):

| # | Subject | Old module | New core |
|---|---|---|---|
| 6 | SCBR written between two slices | ignored until the screen height also changes | always honoured |
| 7 | Screen reaching past the end of the RAM | no bounds handling | wraps inside the RAM |
| 8 | `$0000-$7FFF` of banks `00`–`3F` | reads before the start of the ROM buffer | mirrors `$8000-$FFFF` |
| 9 | ROM larger than 2 MiB, or not a power of two | undefined | clamped / modulo |
| 10 | Reset | clears with a wrong structure size | clears everything |

### 11.2 With the hardware documentation

Deliberate, and shared with the old module:

| Subject | Hardware (as documented) | Core |
|---|---|---|
| Code cache | separate 512-byte copy; lines loaded on demand; the SNES can upload code to `$3100-$32FF` and run it with the ROM bus released | not modelled as storage (section 9). A program whose code exists *only* in the cache RAM does not run |
| SFR.IRQ when CFGR bit 7 masks the interrupt | documented as still set | not set |
| Plot options at `STOP` | not documented as cleared | cleared |
| `ALT1/2/3` after `WITH` | — | clears B |
| Reserved depth (MD = 2) | reserved | 4 planes in 64-byte tiles |
| Transparency test in 4-colour mode | documented on 2 bits | low nibble, as in 16 colours |
| `FMULT` with R4 as destination | reported to leave R4 unchanged | writes the high word |
| SFR.R, CFGR.MS0, CLSR, BRAMR | timing / bus details | ignored by the core |
| Timing | cycle counts depend on clock, cache, ROM/RAM access | one step per opcode byte; the host chooses the number of steps per slice |

None of these has been checked against a real cartridge or a cycle-accurate
emulator. The rows "SFR.IRQ", "transparency test" and "`FMULT`" are the
ones to revisit first if a game misbehaves: each is a one-line change in
`gsu.c` (`case 0x00`, `case 0x4C` and `case 0x9F` respectively).
