/*
 * A minimal GSU assembler for the tests: each function appends one
 * instruction at the cursor 'asm_at'. Register arguments are 0..15.
 */
#ifndef GSU_ASM_H_
#define GSU_ASM_H_

#include <stdint.h>

static uint8_t *asm_at;

static inline void emit(unsigned b)              { *asm_at++ = (uint8_t)b; }
static inline void emit16(unsigned w)            { emit(w); emit(w >> 8); }

/* prefixes */
static inline void ALT1(void)                    { emit(0x3D); }
static inline void ALT2(void)                    { emit(0x3E); }
static inline void ALT3(void)                    { emit(0x3F); }
static inline void TO(unsigned d)                { emit(0x10 + d); }
static inline void WITH(unsigned r)              { emit(0x20 + r); }
static inline void FROM(unsigned s)              { emit(0xB0 + s); }
static inline void MOVE(unsigned d, unsigned s)  { WITH(s); TO(d); }
static inline void MOVES(unsigned d, unsigned s) { WITH(d); FROM(s); }

/* control */
static inline void STOP(void)                    { emit(0x00); }
static inline void NOP(void)                     { emit(0x01); }
static inline void CACHE(void)                   { emit(0x02); }
static inline void BRANCH(unsigned op, int disp) { emit(op); emit((unsigned)disp & 0xFF); }
#define OP_BRA 0x05
#define OP_BGE 0x06
#define OP_BLT 0x07
#define OP_BNE 0x08
#define OP_BEQ 0x09
#define OP_BPL 0x0A
#define OP_BMI 0x0B
#define OP_BCC 0x0C
#define OP_BCS 0x0D
#define OP_BVC 0x0E
#define OP_BVS 0x0F
static inline void LOOP(void)                    { emit(0x3C); }
static inline void LINK(unsigned n)              { emit(0x90 + n); }       /* n = 1..4  */
static inline void JMP(unsigned r)               { emit(0x90 + r); }       /* r = 8..13 */
static inline void LJMP(unsigned r)              { ALT1(); emit(0x90 + r); }

/* loads */
static inline void IBT(unsigned r, int v)        { emit(0xA0 + r); emit((unsigned)v & 0xFF); }
static inline void IWT(unsigned r, unsigned v)   { emit(0xF0 + r); emit16(v); }
static inline void LM(unsigned r, unsigned a)    { ALT1(); emit(0xF0 + r); emit16(a); }
static inline void SM(unsigned a, unsigned r)    { ALT2(); emit(0xF0 + r); emit16(a); }
static inline void LMS(unsigned r, unsigned a)   { ALT1(); emit(0xA0 + r); emit(a >> 1); }  /* a even, < 0x200 */
static inline void SMS(unsigned a, unsigned r)   { ALT2(); emit(0xA0 + r); emit(a >> 1); }
static inline void STW(unsigned r)               { emit(0x30 + r); }       /* r = 0..11 */
static inline void STB(unsigned r)               { ALT1(); emit(0x30 + r); }
static inline void LDW(unsigned r)               { emit(0x40 + r); }
static inline void LDB(unsigned r)               { ALT1(); emit(0x40 + r); }
static inline void SBK(void)                     { emit(0x90); }
static inline void GETB(void)                    { emit(0xEF); }
static inline void GETBH(void)                   { ALT1(); emit(0xEF); }
static inline void GETBL(void)                   { ALT2(); emit(0xEF); }
static inline void GETBS(void)                   { ALT3(); emit(0xEF); }
static inline void RAMB(void)                    { ALT2(); emit(0xDF); }
static inline void ROMB(void)                    { ALT3(); emit(0xDF); }

/* arithmetic and logic */
static inline void ADD(unsigned r)               { emit(0x50 + r); }
static inline void ADC(unsigned r)               { ALT1(); emit(0x50 + r); }
static inline void ADDI(unsigned n)              { ALT2(); emit(0x50 + n); }
static inline void ADCI(unsigned n)              { ALT3(); emit(0x50 + n); }
static inline void SUB(unsigned r)               { emit(0x60 + r); }
static inline void SBC(unsigned r)               { ALT1(); emit(0x60 + r); }
static inline void SUBI(unsigned n)              { ALT2(); emit(0x60 + n); }
static inline void CMP(unsigned r)               { ALT3(); emit(0x60 + r); }
static inline void AND(unsigned r)               { emit(0x70 + r); }       /* r = 1..15 */
static inline void BIC(unsigned r)               { ALT1(); emit(0x70 + r); }
static inline void ANDI(unsigned n)              { ALT2(); emit(0x70 + n); }
static inline void BICI(unsigned n)              { ALT3(); emit(0x70 + n); }
static inline void OR(unsigned r)                { emit(0xC0 + r); }       /* r = 1..15 */
static inline void XOR(unsigned r)               { ALT1(); emit(0xC0 + r); }
static inline void ORI(unsigned n)               { ALT2(); emit(0xC0 + n); }
static inline void XORI(unsigned n)              { ALT3(); emit(0xC0 + n); }
static inline void MULT(unsigned r)              { emit(0x80 + r); }
static inline void UMULT(unsigned r)             { ALT1(); emit(0x80 + r); }
static inline void MULTI(unsigned n)             { ALT2(); emit(0x80 + n); }
static inline void UMULTI(unsigned n)            { ALT3(); emit(0x80 + n); }
static inline void FMULT(void)                   { emit(0x9F); }
static inline void LMULT(void)                   { ALT1(); emit(0x9F); }
static inline void INC(unsigned r)               { emit(0xD0 + r); }       /* r = 0..14 */
static inline void DEC(unsigned r)               { emit(0xE0 + r); }
static inline void LSR(void)                     { emit(0x03); }
static inline void ROL(void)                     { emit(0x04); }
static inline void ROR(void)                     { emit(0x97); }
static inline void ASR(void)                     { emit(0x96); }
static inline void DIV2(void)                    { ALT1(); emit(0x96); }
static inline void SWAP(void)                    { emit(0x4D); }
static inline void NOT(void)                     { emit(0x4F); }
static inline void SEX(void)                     { emit(0x95); }
static inline void LOB(void)                     { emit(0x9E); }
static inline void HIB(void)                     { emit(0xC0); }
static inline void MERGE(void)                   { emit(0x70); }

/* plotting */
static inline void PLOT(void)                    { emit(0x4C); }
static inline void RPIX(void)                    { ALT1(); emit(0x4C); }
static inline void COLOR(void)                   { emit(0x4E); }
static inline void CMODE(void)                   { ALT1(); emit(0x4E); }
static inline void GETC(void)                    { emit(0xDF); }

#endif /* GSU_ASM_H_ */
