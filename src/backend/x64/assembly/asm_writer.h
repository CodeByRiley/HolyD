#ifndef HOLYD_ASM_WRITER_H
#define HOLYD_ASM_WRITER_H

#include "../abi/registers.h"
#include <stdio.h>

/* Writes x86-64 assembly text. This is the only place that knows how an
 * assembler spells things: register sigils, operand order, size suffixes,
 * label prefixes and directives. It knows nothing about calling conventions
 * or HolyD, and its callers never format assembly themselves.
 *
 * Operands are described as data, destination first, so that another syntax
 * is another way of printing them and not another code generator. */

typedef enum {
  HD_ASM_SECTION_TEXT,
  HD_ASM_SECTION_RODATA,
  HD_ASM_SECTION_BSS,

  HD_ASM_SECTION_COUNT
} HDAsmSection;

typedef enum {
  HD_ASM_SYNTAX_GNU = 0,
  HD_ASM_SYNTAX_NASM, /* planned; HDAsmSyntaxSupported says no */

  HD_ASM_SYNTAX_COUNT
} HDAsmSyntax;

int HDAsmSyntaxSupported(HDAsmSyntax syntax);
const char *HDAsmSyntaxName(HDAsmSyntax syntax);

typedef struct {
  FILE *out;
  HDAsmSyntax syntax;
  HDAsmSection current_section;
  int comment_open;
} HDAsmWriter;

/* ---- Labels ---- */

typedef enum {
  HD_ASM_LABEL_BRANCH,   /* generated control flow */
  HD_ASM_LABEL_GOTO,     /* a label the script declared */
  HD_ASM_LABEL_CONSTANT, /* read-only data */

  HD_ASM_LABEL_KIND_COUNT
} HDAsmLabelKind;

/* File-local. Numbers need only be unique within a kind. */
typedef struct {
  HDAsmLabelKind kind;
  int number;
} HDAsmLabel;

/* ---- Operands ---- */

typedef enum {
  HD_ASM_OPERAND_REGISTER,
  HD_ASM_OPERAND_XMM,
  HD_ASM_OPERAND_IMMEDIATE,
  HD_ASM_OPERAND_BASE,   /* memory at reg + value */
  HD_ASM_OPERAND_SYMBOL, /* memory at a symbol, RIP-relative */
  HD_ASM_OPERAND_LABEL   /* memory at a label, RIP-relative */
} HDAsmOperandKind;

/* Held by value, symbol text included, so one can be built and discarded
 * freely and never dangles. How wide a register or a memory access is comes
 * from the instruction using it. */
typedef struct {
  HDAsmOperandKind kind;
  HDX64Reg reg;
  long long value; /* the immediate, XMM number, or offset from reg */
  HDAsmLabel label;
  char symbol[80];
} HDAsmOperand;

HDAsmOperand HDAsmReg(HDX64Reg reg);
HDAsmOperand HDAsmXmm(int number);
HDAsmOperand HDAsmImm(long long value);
HDAsmOperand HDAsmBase(HDX64Reg reg, int offset);
HDAsmOperand HDAsmSymbol(const char *name);
HDAsmOperand HDAsmLabelMemory(HDAsmLabel label);

/* ---- Instructions ---- */

typedef enum {
  /* destination, source */
  HD_ASM_MOV64,
  HD_ASM_MOV32,
  HD_ASM_MOV64_IMM64,
  HD_ASM_MOVSX_64_32,
  HD_ASM_MOVZX_32_8,
  HD_ASM_MOVSD,
  HD_ASM_LEA64,
  HD_ASM_SUB64,
  HD_ASM_XOR32,
  /* left, right; flags are set from left - right, or left & right */
  HD_ASM_CMP64,
  HD_ASM_TEST32,
  HD_ASM_TEST64,
  /* one operand */
  HD_ASM_INC64,
  HD_ASM_PUSH64,
  HD_ASM_SETNE8,
  /* none */
  HD_ASM_LEAVE,
  HD_ASM_RET,

  HD_ASM_OP_COUNT
} HDAsmOp;

/* EQUAL and ZERO test the same flag. Both exist so a listing reads as `je`
 * after a compare and `jz` after a test. */
typedef enum {
  HD_ASM_JUMP_ALWAYS,
  HD_ASM_JUMP_EQUAL,
  HD_ASM_JUMP_NOT_EQUAL,
  HD_ASM_JUMP_ZERO,
  HD_ASM_JUMP_NOT_ZERO,
  HD_ASM_JUMP_GREATER_EQUAL,

  HD_ASM_JUMP_COUNT
} HDAsmJump;

void HDAsmEmit0(HDAsmWriter *w, HDAsmOp op);
void HDAsmEmit1(HDAsmWriter *w, HDAsmOp op, HDAsmOperand operand);
void HDAsmEmit2(HDAsmWriter *w, HDAsmOp op, HDAsmOperand dest,
                HDAsmOperand source);
void HDAsmEmitCall(HDAsmWriter *w, const char *symbol);
void HDAsmEmitJump(HDAsmWriter *w, HDAsmJump jump, HDAsmLabel target);

/* ---- Directives and layout ---- */

void HDAsmEmitSection(HDAsmWriter *w, HDAsmSection section);
void HDAsmEmitAlign(HDAsmWriter *w, int bytes);
void HDAsmEmitReserve(HDAsmWriter *w, int bytes);
void HDAsmEmitQuad(HDAsmWriter *w, unsigned long long value);
/* `length` bytes exactly as given, then a terminating zero. */
void HDAsmEmitString(HDAsmWriter *w, const char *text, int length);
void HDAsmEmitGlobal(HDAsmWriter *w, const char *symbol);
void HDAsmEmitExtern(HDAsmWriter *w, const char *symbol);
void HDAsmEmitFile(HDAsmWriter *w, const char *source_name);
void HDAsmPlaceSymbol(HDAsmWriter *w, const char *symbol);
void HDAsmPlaceLabel(HDAsmWriter *w, HDAsmLabel label);
void HDAsmEmitBlankLine(HDAsmWriter *w);

/* One line of a comment block, or an empty one when `format` is NULL. The
 * block runs until HDAsmEndComment. */
__attribute__((format(printf, 2, 3)))
void HDAsmComment(HDAsmWriter *w, const char *format, ...);
void HDAsmEndComment(HDAsmWriter *w);

#endif
