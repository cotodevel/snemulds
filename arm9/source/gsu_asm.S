@ This source is part of SNEmulDS.
@
@ This program is free software; you can redistribute it and/or
@ modify it under the terms of the GNU General Public License as
@ published by the Free Software Foundation; either version 2 of
@ the License, or (at your option) any later version.
@
@ This program is distributed in the hope that it will be useful,
@ but WITHOUT ANY WARRANTY; without even the implied warranty of
@ MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
@ GNU General Public License for more details.
@
@ Interpreter loop of the GSU (Super FX) in ARM assembly: the loop of
@ gsu_run() (superfx/gsu.c), which keeps the slice entry and exit. Same
@ results, opcode by opcode. An opcode without a handler here goes to
@ gsu_asm_exec(), the C code of gsu_run(), through the state in memory.
@
@ Registers inside the loop:
@   r4  st, see superfx/gsu_asm.h       r5  code (code[pc] is the next byte)
@   r6  pc                              r7  pipe (next opcode)
@   r8  steps left                      r9  handler table
@   r10 zs                              r11 sreg * 4    r12 dreg * 4
@   lr  mode (ALT1 bit 0, ALT2 bit 1, B bit 4), cy bit 8, ov bit 9
@   r0-r3 scratch. A handler is entered with r3 = opcode & 15,
@   r[15] stored and the next opcode prefetched.

#include "gsu_asm.h"

#define MODE_ALT1   0x01
#define MODE_ALT2   0x02
#define MODE_B      0x10
#define FL_CY       0x100
#define FL_OV       0x200

    .arch armv5te
    .arm

@ pc &= 0xFFFF after a crossing, then the window of pc: code = prg[pc >> 15]
@ minus (pc & 0x8000). Uses r0.
.macro CODE_WINDOW
    ldr     r0, [r4, #GSU_ST_PRG]
    tst     r6, #0x8000
    ldreq   r5, [r0]
    ldrne   r5, [r0, #4]
    subne   r5, r5, #0x8000
.endm

@ pipe = code[pc++], and the next window at a crossing. Uses r0.
.macro FETCH
    ldrb    r7, [r5, r6]
    add     r6, r6, #1
    movs    r0, r6, lsl #17
    bne     1f
    bic     r6, r6, #0x10000
    CODE_WINDOW
1:
.endm

@ Dispatch of the next opcode, inlined at the end of the frequent handlers:
@ the code of cont/next below. A crossing goes through next_cross.
.macro DISPATCH
    subs    r8, r8, #1
    beq     done
    ldr     r2, [r9, r7, lsl #2]
    and     r3, r7, #15
    str     r6, [r4, #(GSU_ST_R + 15 * 4)]
    ldrb    r7, [r5, r6]
    add     r6, r6, #1
    movs    r0, r6, lsl #17
    beq     next_cross
    bx      r2
.endm

@ End of an opcode that consumes the prefix state (end_insn), inlined.
.macro NEXT
    bic     lr, lr, #(MODE_ALT1 | MODE_ALT2 | MODE_B)
    mov     r11, #0
    mov     r12, #0
    DISPATCH
.endm

@ Registers of the loop from st, and back.
.macro LOAD_STATE
    ldr     r5, [r4, #GSU_ST_CODE]
    ldr     r6, [r4, #GSU_ST_PC]
    ldr     r7, [r4, #GSU_ST_PIPE]
    ldr     r8, [r4, #GSU_ST_LEFT]
    ldr     r10, [r4, #GSU_ST_ZS]
    ldr     r11, [r4, #GSU_ST_SREG]
    ldr     r12, [r4, #GSU_ST_DREG]
    mov     r11, r11, lsl #2
    mov     r12, r12, lsl #2
    ldr     lr, [r4, #GSU_ST_MODE]
    ldr     r0, [r4, #GSU_ST_CY]
    ldr     r2, [r4, #GSU_ST_OV]
    orr     lr, lr, r0, lsl #8
    cmp     r2, #0
    orrne   lr, lr, #FL_OV
.endm

@ Keeps r1.
.macro SAVE_STATE
    str     r5, [r4, #GSU_ST_CODE]
    str     r6, [r4, #GSU_ST_PC]
    str     r7, [r4, #GSU_ST_PIPE]
    str     r8, [r4, #GSU_ST_LEFT]
    str     r10, [r4, #GSU_ST_ZS]
    mov     r0, r11, lsr #2
    str     r0, [r4, #GSU_ST_SREG]
    mov     r0, r12, lsr #2
    str     r0, [r4, #GSU_ST_DREG]
    and     r0, lr, #(MODE_ALT1 | MODE_ALT2 | MODE_B)
    str     r0, [r4, #GSU_ST_MODE]
    mov     r0, lr, lsr #8
    and     r0, r0, #1
    str     r0, [r4, #GSU_ST_CY]
    mov     r0, lr, lsr #9
    and     r0, r0, #1
    str     r0, [r4, #GSU_ST_OV]
.endm

    .section .itcm, "ax", %progbits
    .align  2

@ void gsu_asm_loop(gsu_asm_state *st): runs st->left opcodes, or up to STOP.
    .global gsu_asm_loop
    .type   gsu_asm_loop, %function
gsu_asm_loop:
    push    {r4-r12, lr}
    mov     r4, r0
    LOAD_STATE
    ldr     r9, =gsu_asm_table
    cmp     r8, #0
    bne     next
    b       done
    .ltorg                              @ the address of the table, near its load

@ End of an opcode that consumes the prefix state.
end_insn:
    bic     lr, lr, #(MODE_ALT1 | MODE_ALT2 | MODE_B)
    mov     r11, #0
    mov     r12, #0
@ End of an opcode (a prefix keeps its state): one step.
cont:
    subs    r8, r8, #1
    beq     done
next:
    ldr     r2, [r9, r7, lsl #2]
    and     r3, r7, #15
    str     r6, [r4, #(GSU_ST_R + 15 * 4)]
    FETCH
    bx      r2

@ The prefetch of DISPATCH crossed into the other window.
next_cross:
    bic     r6, r6, #0x10000
    CODE_WINDOW
    bx      r2

@ The opcode in r1, through the C code.
op_slow:
    ldr     r0, [r4, #(GSU_ST_R + 15 * 4)]     @ the opcode is the byte before r[15]
    sub     r0, r0, #1
    mov     r0, r0, lsl #16
    mov     r0, r0, lsr #16
    ldr     r1, [r4, #GSU_ST_PRG]
    tst     r0, #0x8000
    ldreq   r1, [r1]
    ldrne   r1, [r1, #4]
    subne   r1, r1, #0x8000
    ldrb    r1, [r1, r0]
    SAVE_STATE
    mov     r0, r4
    bl      gsu_asm_exec
    mov     r1, r0
    LOAD_STATE
    cmp     r1, #0
    beq     cont
    pop     {r4-r12, pc}        @ STOP: the state is in st already

done:
    SAVE_STATE
    pop     {r4-r12, pc}

@ ---------------------------------------------------------------------------
@ Register writes. SET_REG of gsu.c: R14 refills the ROM buffer, R15 jumps;
@ the instruction ends there.

@ r[dreg] = \reg
.macro SET_DREG reg
    str     \reg, [r4, r12]
    cmp     r12, #56
    movhs   r2, r12
    bhs     r14_r15
    NEXT
.endm

@ r[n] = \reg, n = r3
.macro SET_RN reg
    str     \reg, [r4, r3, lsl #2]
    cmp     r3, #14
    movhs   r2, r3, lsl #2
    bhs     r14_r15
    NEXT
.endm

@ \reg = \reg & 0xFFFF
.macro U16 reg
    mov     \reg, \reg, lsl #16
    mov     \reg, \reg, lsr #16
.endm

@ The flag of lr given by \fl from the Z flag of the ARM: set on NE.
.macro FLAG_NE fl
    biceq   lr, lr, #\fl
    orrne   lr, lr, #\fl
.endm

@ r2 = 56 (R14) or 60 (R15), just written.
r14_r15:
    cmp     r2, #60
    beq     1f
    ldr     r0, [r4, #(GSU_ST_R + 14 * 4)]
    ldr     r1, [r4, #GSU_ST_ROMB]
    mov     r2, r0, lsr #15
    ldr     r1, [r1, r2, lsl #2]
    mov     r0, r0, lsl #17
    ldrb    r0, [r1, r0, lsr #17]       @ ROM_BYTE(r[14])
    str     r0, [r4, #GSU_ST_ROMBUF]
    b       end_insn
1:  ldr     r6, [r4, #(GSU_ST_R + 15 * 4)]
    CODE_WINDOW
    b       end_insn

@ ---------------------------------------------------------------------------
@ Control

op_nop:
    NEXT

@ Branches keep the prefix state. r2 = displacement, then the jump.
.macro BRANCH_OPERAND
    mov     r2, r7
    FETCH
.endm
branch_taken:
    mov     r2, r2, lsl #24
    sub     r6, r6, #1
    add     r6, r6, r2, asr #24
    U16     r6
    CODE_WINDOW
    DISPATCH

op_bra:
    BRANCH_OPERAND
    b       branch_taken
@ S == OV
op_bge:
    BRANCH_OPERAND
    ands    r0, r10, #0x18000
    movne   r0, #FL_OV
    and     r1, lr, #FL_OV
    cmp     r0, r1
    beq     branch_taken
    b       cont
op_blt:
    BRANCH_OPERAND
    ands    r0, r10, #0x18000
    movne   r0, #FL_OV
    and     r1, lr, #FL_OV
    cmp     r0, r1
    bne     branch_taken
    b       cont
op_bne:
    BRANCH_OPERAND
    movs    r0, r10, lsl #16
    bne     branch_taken
    b       cont
op_beq:
    BRANCH_OPERAND
    movs    r0, r10, lsl #16
    beq     branch_taken
    b       cont
op_bpl:
    BRANCH_OPERAND
    tst     r10, #0x18000
    beq     branch_taken
    b       cont
op_bmi:
    BRANCH_OPERAND
    tst     r10, #0x18000
    bne     branch_taken
    b       cont
op_bcc:
    BRANCH_OPERAND
    tst     lr, #FL_CY
    beq     branch_taken
    b       cont
op_bcs:
    BRANCH_OPERAND
    tst     lr, #FL_CY
    bne     branch_taken
    b       cont
op_bvc:
    BRANCH_OPERAND
    tst     lr, #FL_OV
    beq     branch_taken
    b       cont
op_bvs:
    BRANCH_OPERAND
    tst     lr, #FL_OV
    bne     branch_taken
    DISPATCH

@ LOOP. The loops run as a block (PLOT or INC R1 in the delay slot, the
@ vertices of Star Fox) go to C, when taken.
op_loop:
    ldr     r0, [r4, #(GSU_ST_R + 12 * 4)]
    sub     r0, r0, #1
    U16     r0
    cmp     r0, #0
    beq     2f                      @ not taken
    cmp     r7, #0x4C
    cmpne   r7, #0xD1
    beq     op_slow
    cmp     r7, #0xDB
    cmpne   r7, #0x90
    bne     1f
    ldr     r2, [r4, #(GSU_ST_R + 13 * 4)]
    sub     r2, r2, #0x8900
    subs    r2, r2, #0x6A           @ R13 = 896A: rotation
    beq     op_slow
    sub     r2, r2, #0x100
    cmp     r2, #1                  @ R13 = 8A6B: projection
    beq     op_slow
1:  str     r0, [r4, #(GSU_ST_R + 12 * 4)]
    mov     r10, r0
    ldr     r6, [r4, #(GSU_ST_R + 13 * 4)]
    CODE_WINDOW
    NEXT
2:  str     r0, [r4, #(GSU_ST_R + 12 * 4)]
    mov     r10, r0
    b       end_insn

@ JMP Rn; LJMP (ALT1) in C.
op_jmp:
    tst     lr, #MODE_ALT1
    bne     op_slow
    ldr     r6, [r4, r3, lsl #2]
    CODE_WINDOW
    b       end_insn

@ LINK #n
op_link:
    ldr     r0, [r4, #(GSU_ST_R + 15 * 4)]
    add     r0, r0, r3
    U16     r0
    str     r0, [r4, #(GSU_ST_R + 11 * 4)]
    b       end_insn

@ ---------------------------------------------------------------------------
@ Prefixes: they keep their state (cont).

@ TO Rn, MOVE Rn,Rs after WITH
op_to:
    tst     lr, #MODE_B
    bne     1f
    mov     r12, r3, lsl #2
    DISPATCH
1:  ldr     r0, [r4, r11]
    SET_RN  r0

op_with:
    mov     r11, r3, lsl #2
    mov     r12, r11
    orr     lr, lr, #MODE_B
    DISPATCH

@ FROM Rn, MOVES Rd,Rn after WITH
op_from:
    tst     lr, #MODE_B
    bne     1f
    mov     r11, r3, lsl #2
    DISPATCH
1:  ldr     r0, [r4, r3, lsl #2]
    mov     r10, r0
    tst     r0, #0x80
    FLAG_NE FL_OV
    SET_DREG r0

op_alt:
    sub     r0, r3, #12             @ 3D, 3E, 3F: 1, 2, 3
    orr     lr, lr, r0
    bic     lr, lr, #MODE_B
    DISPATCH

@ ---------------------------------------------------------------------------
@ One operand

op_lsr:
    ldr     r0, [r4, r11]
    movs    r0, r0, lsr #1
    biccc   lr, lr, #FL_CY
    orrcs   lr, lr, #FL_CY
    mov     r10, r0
    SET_DREG r0

op_rol:
    ldr     r0, [r4, r11]
    tst     lr, #FL_CY
    mov     r0, r0, lsl #1
    orrne   r0, r0, #1
    tst     r0, #0x10000
    FLAG_NE FL_CY
    U16     r0
    mov     r10, r0
    SET_DREG r0

op_ror:
    ldr     r0, [r4, r11]
    tst     lr, #FL_CY
    orrne   r0, r0, #0x10000
    movs    r0, r0, lsr #1
    biccc   lr, lr, #FL_CY
    orrcs   lr, lr, #FL_CY
    mov     r10, r0
    SET_DREG r0

op_swap:
    ldr     r0, [r4, r11]
    mov     r1, r0, lsr #8
    and     r0, r0, #0xFF
    orr     r0, r1, r0, lsl #8
    mov     r10, r0
    SET_DREG r0

op_not:
    ldr     r0, [r4, r11]
    mvn     r0, r0
    U16     r0
    mov     r10, r0
    SET_DREG r0

op_sex:
    ldr     r0, [r4, r11]
    mov     r0, r0, lsl #24
    mov     r0, r0, asr #24
    U16     r0
    mov     r10, r0
    SET_DREG r0

op_lob:
    ldr     r0, [r4, r11]
    and     r0, r0, #0xFF
    mov     r10, r0, lsl #8
    SET_DREG r0

op_hib:
    ldr     r0, [r4, r11]
    mov     r0, r0, lsr #8
    mov     r10, r0, lsl #8
    SET_DREG r0

@ ---------------------------------------------------------------------------
@ Arithmetic and logic. r2 = second operand: n with ALT2, else r[n].
.macro OPERAND2
    tst     lr, #MODE_ALT2
    ldreq   r2, [r4, r3, lsl #2]
    movne   r2, r3
.endm

@ ADD Rn, ADC Rn, ADD #n, ADC #n
op_add:
    ldr     r0, [r4, r11]
    OPERAND2
    add     r1, r0, r2
    tst     lr, #MODE_ALT1
    beq     1f
    tst     lr, #FL_CY
    addne   r1, r1, #1
1:  eor     r3, r0, r2
    eor     r0, r0, r1
    bic     r0, r0, r3
    tst     r0, #0x8000
    FLAG_NE FL_OV
    tst     r1, #0x10000
    FLAG_NE FL_CY
    U16     r1
    mov     r10, r1
    SET_DREG r1

@ SUB Rn, SBC Rn (ALT1), SUB #n (ALT2), CMP Rn (ALT3)
op_sub:
    ldr     r0, [r4, r11]
    and     r1, lr, #3
    cmp     r1, #2
    ldrne   r2, [r4, r3, lsl #2]
    moveq   r2, r3
    sub     r3, r0, r2
    cmp     r1, #1
    bne     1f
    tst     lr, #FL_CY
    subeq   r3, r3, #1
1:  eor     r2, r0, r2
    eor     r0, r0, r3
    and     r0, r0, r2
    tst     r0, #0x8000
    FLAG_NE FL_OV
    tst     r3, #0x10000
    orreq   lr, lr, #FL_CY
    bicne   lr, lr, #FL_CY
    U16     r3
    mov     r10, r3
    cmp     r1, #3
    beq     end_insn
    SET_DREG r3

@ AND Rn, BIC Rn (ALT1), AND #n (ALT2), BIC #n (ALT3)
op_and:
    OPERAND2
    ldr     r0, [r4, r11]
    tst     lr, #MODE_ALT1
    andeq   r0, r0, r2
    bicne   r0, r0, r2
    mov     r10, r0
    SET_DREG r0

@ OR Rn, XOR Rn (ALT1), OR #n, XOR #n
op_or:
    OPERAND2
    ldr     r0, [r4, r11]
    tst     lr, #MODE_ALT1
    orreq   r0, r0, r2
    eorne   r0, r0, r2
    mov     r10, r0
    SET_DREG r0

op_inc:
    ldr     r0, [r4, r3, lsl #2]
    add     r0, r0, #1
    U16     r0
    mov     r10, r0
    SET_RN  r0

op_dec:
    ldr     r0, [r4, r3, lsl #2]
    sub     r0, r0, #1
    U16     r0
    mov     r10, r0
    SET_RN  r0

@ MULT Rn (8x8 signed), UMULT Rn (ALT1), #n with ALT2
op_mult:
    OPERAND2
    ldr     r0, [r4, r11]
    tst     lr, #MODE_ALT1
    bne     1f
    mov     r0, r0, lsl #24
    mov     r0, r0, asr #24
    mov     r2, r2, lsl #24
    mov     r2, r2, asr #24
    mul     r1, r0, r2
    U16     r1
    mov     r10, r1
    SET_DREG r1
1:  and     r0, r0, #0xFF
    and     r2, r2, #0xFF
    mul     r1, r0, r2
    mov     r10, r1
    SET_DREG r1

@ ---------------------------------------------------------------------------
@ Memory. RAM(a) = ram[(rambase | a) & rammask].

@ LDW (Rn), LDB (Rn) with ALT1
op_ldw:
    ldr     r0, [r4, r3, lsl #2]
    str     r0, [r4, #GSU_ST_LASTRAM]
    ldr     r1, [r4, #GSU_ST_RAMBASE]
    ldr     r2, [r4, #GSU_ST_RAMMASK]
    ldr     r3, [r4, #GSU_ST_RAM]
    orr     r1, r1, r0
    and     r0, r1, r2
    tst     lr, #MODE_ALT1
    ldrb    r0, [r3, r0]
    bne     1f
    eor     r1, r1, #1
    and     r1, r1, r2
    ldrb    r1, [r3, r1]
    orr     r0, r0, r1, lsl #8
1:  SET_DREG r0

@ STW (Rn), STB (Rn) with ALT1. Ends the instruction: r12 (dreg) is free.
op_stw:
    ldr     r12, [r4, r11]
    ldr     r0, [r4, r3, lsl #2]
    str     r0, [r4, #GSU_ST_LASTRAM]
    ldr     r1, [r4, #GSU_ST_RAMBASE]
    ldr     r2, [r4, #GSU_ST_RAMMASK]
    ldr     r3, [r4, #GSU_ST_RAM]
    orr     r1, r1, r0
    and     r0, r1, r2
    strb    r12, [r3, r0]
    tst     lr, #MODE_ALT1
    bne     end_insn
    eor     r1, r1, #1
    and     r1, r1, r2
    mov     r12, r12, lsr #8
    strb    r12, [r3, r1]
    NEXT

@ IBT Rn,#pp; LMS Rn,(yy) (ALT1), SMS (yy),Rn (ALT2)
op_ibt:
    mov     r2, r7
    FETCH
    tst     lr, #(MODE_ALT1 | MODE_ALT2)
    movne   r2, r2, lsl #1
    bne     mem_alt
    mov     r0, r2, lsl #24
    mov     r0, r0, asr #24
    U16     r0
    SET_RN  r0

@ IWT Rn,#xx; LM Rn,(xx) (ALT1), SM (xx),Rn (ALT2)
op_iwt:
    mov     r2, r7
    FETCH
    orr     r2, r2, r7, lsl #8
    FETCH
    tst     lr, #(MODE_ALT1 | MODE_ALT2)
    bne     mem_alt
    SET_RN  r2

@ r2 = address. ALT1: r[n] = word at r2, else the word at r2 = r[n]. The
@ second byte is at r2 ^ 1 (LMS/SMS: r2 is even, so r2 + 1). r12 is free.
mem_alt:
    str     r2, [r4, #GSU_ST_LASTRAM]
    ldr     r0, [r4, #GSU_ST_RAMBASE]
    ldr     r1, [r4, #GSU_ST_RAMMASK]
    orr     r2, r2, r0
    ldr     r0, [r4, #GSU_ST_RAM]
    tst     lr, #MODE_ALT1
    beq     1f
    and     r12, r2, r1
    ldrb    r12, [r0, r12]
    eor     r2, r2, #1
    and     r2, r2, r1
    ldrb    r2, [r0, r2]
    orr     r12, r12, r2, lsl #8
    SET_RN  r12
1:  ldr     r12, [r4, r3, lsl #2]
    and     r3, r2, r1
    strb    r12, [r0, r3]
    eor     r2, r2, #1
    and     r2, r2, r1
    mov     r12, r12, lsr #8
    strb    r12, [r0, r2]
    NEXT

@ SBK: the word at the last RAM address used = r[sreg]
op_sbk:
    ldr     r12, [r4, r11]
    ldr     r2, [r4, #GSU_ST_LASTRAM]
    ldr     r0, [r4, #GSU_ST_RAMBASE]
    ldr     r1, [r4, #GSU_ST_RAMMASK]
    orr     r2, r2, r0
    ldr     r0, [r4, #GSU_ST_RAM]
    and     r3, r2, r1
    strb    r12, [r0, r3]
    eor     r2, r2, #1
    and     r2, r2, r1
    mov     r12, r12, lsr #8
    strb    r12, [r0, r2]
    b       end_insn

@ GETB, GETBH (ALT1), GETBL (ALT2), GETBS (ALT3)
op_getb:
    ldr     r0, [r4, #GSU_ST_ROMBUF]
    and     r1, lr, #3
    cmp     r1, #1
    beq     1f
    cmp     r1, #2
    beq     2f
    cmp     r1, #3
    bne     3f
    mov     r0, r0, lsl #24
    mov     r0, r0, asr #24
    U16     r0
    b       3f
1:  ldr     r1, [r4, r11]
    and     r1, r1, #0xFF
    orr     r0, r1, r0, lsl #8
    b       3f
2:  ldr     r1, [r4, r11]
    and     r1, r1, #0xFF00
    orr     r0, r1, r0
3:  SET_DREG r0

@ ASR, DIV2 (ALT1: -1 gives 0)
op_asr:
    ldr     r0, [r4, r11]
    mov     r1, r0, lsl #16
    movs    r1, r1, asr #17
    biccc   lr, lr, #FL_CY
    orrcs   lr, lr, #FL_CY
    U16     r1
    tst     lr, #MODE_ALT1
    beq     1f
    add     r2, r0, #1
    cmp     r2, #0x10000
    moveq   r1, #0
1:  mov     r10, r1
    SET_DREG r1

@ FMULT, LMULT (ALT1): 16x16 signed, by R6
op_fmult:
    ldr     r0, [r4, r11]
    ldr     r1, [r4, #(GSU_ST_R + 6 * 4)]
    mov     r0, r0, lsl #16
    mov     r0, r0, asr #16
    mov     r1, r1, lsl #16
    mov     r1, r1, asr #16
    mul     r2, r0, r1
    mov     r0, r2, lsr #16
    tst     r2, #0x8000
    FLAG_NE FL_CY
    tst     lr, #MODE_ALT1
    beq     1f
    U16     r2
    str     r2, [r4, #(GSU_ST_R + 4 * 4)]
    cmp     r12, #16                    @ R4 is also the destination
    bne     1f
    tst     r0, #0x8000
    FLAG_NE FL_CY
1:  mov     r10, r0
    SET_DREG r0

@ MERGE
op_merge:
    ldr     r0, [r4, #(GSU_ST_R + 7 * 4)]
    ldr     r1, [r4, #(GSU_ST_R + 8 * 4)]
    and     r0, r0, #0xFF00
    orr     r0, r0, r1, lsr #8
    mov     r1, #0xC0
    orr     r1, r1, #0xC000
    tst     r0, r1
    FLAG_NE FL_OV
    orr     r1, r1, #0x2000
    orr     r1, r1, #0x20
    tst     r0, r1
    FLAG_NE FL_CY
    orr     r1, r1, #0x1000
    orr     r1, r1, #0x10
    tst     r0, r1
    moveq   r10, #1
    movne   r10, #0
    tst     r0, #0x80
    tsteq   r0, #0x8000
    orrne   r10, r10, #0x10000
    SET_DREG r0

@ COLOR, CMODE (ALT1)
op_color:
    ldr     r0, [r4, r11]
    and     r0, r0, #0xFF
    tst     lr, #MODE_ALT1
    strne   r0, [r4, #GSU_ST_POR]
    bne     end_insn
@ colr from r0, as set_colour of gsu.c
set_colour:
    ldr     r1, [r4, #GSU_ST_POR]
    tst     r1, #0x04                   @ POR_HIGH_NIBBLE
    andne   r2, r0, #0xF0
    orrne   r0, r2, r0, lsr #4
    tst     r1, #0x08                   @ POR_FREEZE_HIGH
    beq     1f
    ldr     r2, [r4, #GSU_ST_COLR]
    and     r2, r2, #0xF0
    and     r0, r0, #0x0F
    orr     r0, r0, r2
1:  str     r0, [r4, #GSU_ST_COLR]
    b       end_insn

@ GETC, RAMB (ALT2), ROMB (ALT3)
op_getc:
    and     r2, lr, #3
    cmp     r2, #3
    beq     op_romb
    cmp     r2, #2
    ldrne   r0, [r4, #GSU_ST_ROMBUF]
    bne     set_colour
    ldr     r0, [r4, r11]
    and     r0, r0, #3
    mov     r0, r0, lsl #16
    str     r0, [r4, #GSU_ST_RAMBASE]
    b       end_insn

@ ROMB: the windows of the bank are 8 bytes apart in gsu.blk
op_romb:
    ldr     r0, [r4, r11]
    and     r0, r0, #0x7F
    ldr     r1, [r4, #GSU_ST_ROMBR]
    ldr     r2, [r4, #GSU_ST_ROMB]
    and     r1, r1, #0x7F
    str     r0, [r4, #GSU_ST_ROMBR]
    sub     r1, r0, r1
    add     r2, r2, r1, lsl #3
    str     r2, [r4, #GSU_ST_ROMB]
    b       end_insn

@ CACHE
op_cache:
    ldr     r0, [r4, #(GSU_ST_R + 15 * 4)]
    bic     r0, r0, #0x0F
    str     r0, [r4, #GSU_ST_CBR]
    mov     r0, #1
    str     r0, [r4, #GSU_ST_CACHE_ON]
    b       end_insn

@ PLOT; RPIX (ALT1) in C. r11 and r12 are free: the instruction ends.
op_plot:
    tst     lr, #MODE_ALT1
    bne     op_slow
    ldr     r0, [r4, #(GSU_ST_R + 1 * 4)]
    ldr     r1, [r4, #(GSU_ST_R + 2 * 4)]
    add     r2, r0, #1
    U16     r2
    str     r2, [r4, #(GSU_ST_R + 1 * 4)]
    and     r0, r0, #0xFF               @ x
    and     r1, r1, #0xFF               @ y
    ldr     r2, [r4, #GSU_ST_POR]
    ldr     r3, [r4, #GSU_ST_COLR]      @ c
    ldr     r12, [r4, #GSU_ST_NPLANES]
    cmp     r12, #8
    beq     8f
    tst     r2, #0x02                   @ POR_DITHER
    beq     1f
    eor     r11, r0, r1
    tst     r11, #1
    movne   r3, r3, lsr #4
1:  tst     r2, #0x01                   @ POR_TRANSPARENT
    bne     2f
    tst     r3, #0x0F
    beq     end_insn
    b       2f
8:  tst     r2, #0x01
    bne     2f
    tst     r2, #0x08                   @ POR_FREEZE_HIGH
    moveq   r11, #0xFF
    movne   r11, #0x0F
    tst     r3, r11
    beq     end_insn
@ offset of the pixel, see pixel_offset() of gsu.c
2:  tst     r2, #0x10                   @ POR_OBJ
    ldreq   r2, [r4, #GSU_ST_HMODE]
    movne   r2, #3
    cmp     r2, #3
    beq     3f
    mov     r11, r2, lsl #2
    add     r11, r11, #16
    mov     r2, r0, lsr #3
    mul     r11, r2, r11
    add     r11, r11, r1, lsr #3
    b       4f
3:  and     r2, r1, #0x80
    mov     r11, r2, lsl #2
    and     r2, r0, #0x80
    add     r11, r11, r2, lsl #1
    and     r2, r1, #0x78
    add     r11, r11, r2, lsl #1
    and     r2, r0, #0x78
    add     r11, r11, r2, lsr #3
4:  ldr     r2, [r4, #GSU_ST_TSHIFT]
    mov     r11, r11, lsl r2
    and     r2, r1, #7
    add     r11, r11, r2, lsl #1
    ldr     r2, [r4, #GSU_ST_SCBASE]
    add     r11, r11, r2
    and     r0, r0, #7
    mov     r1, #0x80
    mov     r1, r1, lsr r0              @ bit
    ldr     r2, [r4, #GSU_ST_RAM]
    ldr     r0, [r4, #GSU_ST_RAMMASK]
@ two planes per pass: bytes a + 16 k and a + 16 k + 1
    push    {r5, r6}
5:  and     r5, r11, r0
    ldrb    r6, [r2, r5]
    tst     r3, #1
    orrne   r6, r6, r1
    biceq   r6, r6, r1
    strb    r6, [r2, r5]
    add     r5, r11, #1
    and     r5, r5, r0
    ldrb    r6, [r2, r5]
    tst     r3, #2
    orrne   r6, r6, r1
    biceq   r6, r6, r1
    strb    r6, [r2, r5]
    mov     r3, r3, lsr #2
    add     r11, r11, #16
    subs    r12, r12, #2
    bne     5b
    pop     {r5, r6}
    b       end_insn

    .ltorg
    .size   gsu_asm_loop, . - gsu_asm_loop

@ Handler of each opcode.
    .section .dtcm, "aw", %progbits
    .align  2
    .global gsu_asm_table
gsu_asm_table:
    .word   op_slow, op_nop, op_cache, op_lsr, op_rol, op_bra, op_bge, op_blt  @ 00 STOP
    .word   op_bne, op_beq, op_bpl, op_bmi, op_bcc, op_bcs, op_bvc, op_bvs
    .rept   16
    .word   op_to                       @ 1x
    .endr
    .rept   16
    .word   op_with                     @ 2x
    .endr
    .rept   12
    .word   op_stw                      @ 30-3B
    .endr
    .word   op_loop, op_alt, op_alt, op_alt
    .rept   12
    .word   op_ldw                      @ 40-4B
    .endr
    .word   op_plot, op_swap, op_color, op_not
    .rept   16
    .word   op_add                      @ 5x
    .endr
    .rept   16
    .word   op_sub                      @ 6x
    .endr
    .word   op_merge                    @ 70
    .rept   15
    .word   op_and
    .endr
    .rept   16
    .word   op_mult                     @ 8x
    .endr
    .word   op_sbk, op_link, op_link, op_link, op_link, op_sex, op_asr, op_ror
    .word   op_jmp, op_jmp, op_jmp, op_jmp, op_jmp, op_jmp, op_lob, op_fmult
    .rept   16
    .word   op_ibt                      @ Ax
    .endr
    .rept   16
    .word   op_from                     @ Bx
    .endr
    .word   op_hib
    .rept   15
    .word   op_or
    .endr
    .rept   15
    .word   op_inc                      @ D0-DE
    .endr
    .word   op_getc                     @ DF
    .rept   15
    .word   op_dec                      @ E0-EE
    .endr
    .word   op_getb
    .rept   16
    .word   op_iwt                      @ Fx
    .endr
    .if     (. - gsu_asm_table) != 1024
    .error  "the table must have 256 entries"
    .endif
