#include "asm_writer.h"
#include <stdarg.h>

/* ---------------- Syntaxes ------------------------------------------------ */

typedef struct {
  const char *name;
  int supported;
} SyntaxInfo;

/* NASM needs its own operand printer, directives and `extern` declarations.
 * All of that belongs in this file. */
static const SyntaxInfo syntaxes[HD_ASM_SYNTAX_COUNT] = {
    [HD_ASM_SYNTAX_GNU] = {"GNU assembler", 1},
    [HD_ASM_SYNTAX_NASM] = {"NASM", 1},
};

int HDAsmSyntaxSupported(HDAsmSyntax syntax) {
  return (unsigned)syntax < HD_ASM_SYNTAX_COUNT && syntaxes[syntax].supported;
}

const char *HDAsmSyntaxName(HDAsmSyntax syntax) {
  return (unsigned)syntax < HD_ASM_SYNTAX_COUNT ? syntaxes[syntax].name : NULL;
}

/* ---------------- Tables -------------------------------------------------- */

typedef struct {
  const char *r64;
  const char *r32;
  const char *r16;
  const char *r8;
} RegisterNames;

/* Bare names. The GNU `%` is added when an operand is printed. */
static const RegisterNames register_names[HD_X64_REG_COUNT] = {
    [HD_X64_RAX] = {"rax", "eax", "ax", "al"},
    [HD_X64_RCX] = {"rcx", "ecx", "cx", "cl"},
    [HD_X64_RDX] = {"rdx", "edx", "dx", "dl"},
    [HD_X64_RBX] = {"rbx", "ebx", "bx", "bl"},
    [HD_X64_RSP] = {"rsp", "esp", "sp", "spl"},
    [HD_X64_RBP] = {"rbp", "ebp", "bp", "bpl"},
    [HD_X64_RSI] = {"rsi", "esi", "si", "sil"},
    [HD_X64_RDI] = {"rdi", "edi", "di", "dil"},
    [HD_X64_R8] = {"r8", "r8d", "r8w", "r8b"},
    [HD_X64_R9] = {"r9", "r9d", "r9w", "r9b"},
    [HD_X64_R10] = {"r10", "r10d", "r10w", "r10b"},
    [HD_X64_R11] = {"r11", "r11d", "r11w", "r11b"},
    [HD_X64_R12] = {"r12", "r12d", "r12w", "r12b"},
    [HD_X64_R13] = {"r13", "r13d", "r13w", "r13b"},
    [HD_X64_R14] = {"r14", "r14d", "r14w", "r14b"},
    [HD_X64_R15] = {"r15", "r15d", "r15w", "r15b"},
};

/* The GNU mnemonic carries the operand size as a suffix. The sizes here pick
 * the register names, and are what a syntax without suffixes would print. */
typedef struct {
  const char *gnu;
  const char *nasm;
  int dest_size;
  int source_size;
} OpInfo;

static const OpInfo ops[HD_ASM_OP_COUNT] = {
    [HD_ASM_MOV64] = {"movq", "mov", 8, 8},
    [HD_ASM_MOV32] = {"movl", "mov", 4, 4},
    [HD_ASM_MOV64_IMM64] = {"movabsq", "mov", 8, 8},
    [HD_ASM_MOVSX_64_32] = {"movslq", "movsxd", 8, 4},
    [HD_ASM_MOVZX_32_8] = {"movzbl", "movzx", 4, 1},
    [HD_ASM_MOVSD] = {"movsd", "movsd", 8, 8},
    [HD_ASM_LEA64] = {"leaq", "lea", 8, 8},
    [HD_ASM_SUB64] = {"subq", "sub", 8, 8},
    [HD_ASM_XOR32] = {"xorl", "xor", 4, 4},
    [HD_ASM_CMP64] = {"cmpq", "cmp", 8, 8},
    [HD_ASM_TEST32] = {"testl", "test", 4, 4},
    [HD_ASM_TEST64] = {"testq", "test", 8, 8},
    [HD_ASM_INC64] = {"incq", "inc", 8, 0},
    [HD_ASM_PUSH64] = {"pushq", "push", 8, 0},
    [HD_ASM_SETNE8] = {"setne", "setne", 1, 0},
    [HD_ASM_LEAVE] = {"leave", "leave", 0, 0},
    [HD_ASM_RET] = {"ret", "ret", 0, 0},
};

static const char *const jump_names[HD_ASM_JUMP_COUNT] = {
    [HD_ASM_JUMP_ALWAYS] = "jmp",    [HD_ASM_JUMP_EQUAL] = "je",
    [HD_ASM_JUMP_NOT_EQUAL] = "jne", [HD_ASM_JUMP_ZERO] = "jz",
    [HD_ASM_JUMP_NOT_ZERO] = "jnz",  [HD_ASM_JUMP_GREATER_EQUAL] = "jge",
};

/* `.L` keeps a label out of the object file's symbol table. */
static const char *const label_prefixes[HD_ASM_LABEL_KIND_COUNT] = {
    [HD_ASM_LABEL_BRANCH] = ".L",
    [HD_ASM_LABEL_GOTO] = ".Lg",
    [HD_ASM_LABEL_CONSTANT] = ".LC",
};

static const char *const section_directives[HD_ASM_SECTION_COUNT] = {
    [HD_ASM_SECTION_TEXT] = ".text",
    [HD_ASM_SECTION_RODATA] = ".section .rodata",
    [HD_ASM_SECTION_BSS] = ".bss",
};

static const char *nasm_size(int size) {
  switch (size) {
  case 1:
    return "byte ";
  case 2:
    return "word ";
  case 4:
    return "dword ";
  case 8:
    return "qword ";
  default:
    return "";
  }
}

static const char *const nasm_section_directives[HD_ASM_SECTION_COUNT] = {
    [HD_ASM_SECTION_TEXT] = "section .text",
    [HD_ASM_SECTION_RODATA] = "section .rodata",
    [HD_ASM_SECTION_BSS] = "section .bss",
};

static const char *const nasm_label_prefixes[HD_ASM_LABEL_KIND_COUNT] = {
    [HD_ASM_LABEL_BRANCH] = "__hd_L",
    [HD_ASM_LABEL_GOTO] = "__hd_Lg",
    [HD_ASM_LABEL_CONSTANT] = "__hd_LC",
};

static const char *mnemonic(HDAsmWriter *w, HDAsmOp op) {
  return w->syntax == HD_ASM_SYNTAX_NASM ? ops[op].nasm : ops[op].gnu;
}

static const char *label_prefix(HDAsmWriter *w, HDAsmLabelKind kind) {
  return w->syntax == HD_ASM_SYNTAX_NASM ? nasm_label_prefixes[kind]
                                         : label_prefixes[kind];
}

/* ---------------- Operands ------------------------------------------------ */

HDAsmOperand HDAsmReg(HDX64Reg reg) {
  return (HDAsmOperand){.kind = HD_ASM_OPERAND_REGISTER, .reg = reg};
}

HDAsmOperand HDAsmXmm(int number) {
  return (HDAsmOperand){.kind = HD_ASM_OPERAND_XMM, .value = number};
}

HDAsmOperand HDAsmImm(long long value) {
  return (HDAsmOperand){.kind = HD_ASM_OPERAND_IMMEDIATE, .value = value};
}

HDAsmOperand HDAsmBase(HDX64Reg reg, int offset) {
  return (HDAsmOperand){
      .kind = HD_ASM_OPERAND_BASE, .reg = reg, .value = offset};
}

HDAsmOperand HDAsmSymbol(const char *name) {
  HDAsmOperand operand = {.kind = HD_ASM_OPERAND_SYMBOL};
  snprintf(operand.symbol, sizeof(operand.symbol), "%s", name);
  return operand;
}

HDAsmOperand HDAsmLabelMemory(HDAsmLabel label) {
  return (HDAsmOperand){.kind = HD_ASM_OPERAND_LABEL, .label = label};
}

static const char *register_name(HDX64Reg reg, int size) {
  const RegisterNames *names = &register_names[reg];
  switch (size) {
  case 1:
    return names->r8;
  case 2:
    return names->r16;
  case 4:
    return names->r32;
  default:
    return names->r64;
  }
}

static void print_nasm_operand(HDAsmWriter *w, const HDAsmOperand *operand,
                               int size) {
  const char *prefix = nasm_size(size);

  switch (operand->kind) {
  case HD_ASM_OPERAND_REGISTER:
    fputs(register_name(operand->reg, size), w->out);
    break;

  case HD_ASM_OPERAND_XMM:
    fprintf(w->out, "xmm%lld", operand->value);
    break;

  case HD_ASM_OPERAND_IMMEDIATE:
    fprintf(w->out, "%lld", operand->value);
    break;

  case HD_ASM_OPERAND_BASE:
    fprintf(w->out, "%s[%s%+lld]", prefix, register_name(operand->reg, 8),
            operand->value);
    break;

  case HD_ASM_OPERAND_SYMBOL:
    fprintf(w->out, "%s[rel %s]", prefix, operand->symbol);
    break;

  case HD_ASM_OPERAND_LABEL:
    fprintf(w->out, "%s[rel %s%d]", prefix,
            nasm_label_prefixes[operand->label.kind], operand->label.number);
    break;
  }
}

static void print_operand(HDAsmWriter *w, const HDAsmOperand *operand,
                          int size) {
  if (w->syntax == HD_ASM_SYNTAX_NASM) {
    print_nasm_operand(w, operand, size);
    return;
  }
  switch (operand->kind) {
  case HD_ASM_OPERAND_REGISTER:
    fprintf(w->out, "%%%s", register_name(operand->reg, size));
    break;
  case HD_ASM_OPERAND_XMM:
    fprintf(w->out, "%%xmm%lld", operand->value);
    break;
  case HD_ASM_OPERAND_IMMEDIATE:
    fprintf(w->out, "$%lld", operand->value);
    break;
  case HD_ASM_OPERAND_BASE:
    fprintf(w->out, "%lld(%%%s)", operand->value,
            register_name(operand->reg, 8));
    break;
  case HD_ASM_OPERAND_SYMBOL:
    fprintf(w->out, "%s(%%rip)", operand->symbol);
    break;
  case HD_ASM_OPERAND_LABEL:
    fprintf(w->out, "%s%d(%%rip)", label_prefixes[operand->label.kind],
            operand->label.number);
    break;
  }
}

/* ---------------- Instructions -------------------------------------------- */

void HDAsmEmit0(HDAsmWriter *w, HDAsmOp op) {
  fprintf(w->out, "\t%s\n", mnemonic(w, op));
}

void HDAsmEmit1(HDAsmWriter *w, HDAsmOp op, HDAsmOperand operand) {
  fprintf(w->out, "\t%s ", mnemonic(w, op));
  print_operand(w, &operand, ops[op].dest_size);
  fputc('\n', w->out);
}

/* GNU syntax puts the source first. */
void HDAsmEmit2(HDAsmWriter *w, HDAsmOp op, HDAsmOperand dest,
                HDAsmOperand source) {
  const OpInfo *info = &ops[op];

  fprintf(w->out, "\t%s ", mnemonic(w, op));

  if (w->syntax == HD_ASM_SYNTAX_NASM) {
    print_operand(w, &dest, info->dest_size);
    fputs(", ", w->out);
    print_operand(w, &source, op == HD_ASM_LEA64 ? 0 : info->source_size);
  } else {
    print_operand(w, &source, info->source_size);
    fputs(", ", w->out);
    print_operand(w, &dest, info->dest_size);
  }

  fputc('\n', w->out);
}

void HDAsmEmitCall(HDAsmWriter *w, const char *symbol) {
  fprintf(w->out, "\tcall %s\n", symbol);
}

void HDAsmEmitJump(HDAsmWriter *w, HDAsmJump jump, HDAsmLabel target) {
  fprintf(w->out, "\t%s %s%d\n", jump_names[jump], label_prefix(w, target.kind),
          target.number);
}

/* ---------------- Directives ---------------------------------------------- */

void HDAsmEmitSection(HDAsmWriter *w, HDAsmSection section) {
	w->current_section = section;
  fprintf(w->out, "\t%s\n",
          w->syntax == HD_ASM_SYNTAX_NASM ? nasm_section_directives[section]
                                          : section_directives[section]);
}

void HDAsmEmitAlign(HDAsmWriter *w, int bytes) {
  const char *directive = ".balign";

  if (w->syntax == HD_ASM_SYNTAX_NASM) {
      directive = w->current_section == HD_ASM_SECTION_BSS
          ? "alignb"
          : "align";
  }

  fprintf(w->out, "\t%s %d\n", directive, bytes);
}

void HDAsmEmitReserve(HDAsmWriter *w, int bytes) {
  fprintf(w->out, "\t%s %d\n",
          w->syntax == HD_ASM_SYNTAX_NASM ? "resb" : ".space", bytes);
}

void HDAsmEmitQuad(HDAsmWriter *w, unsigned long long value) {
  fprintf(w->out, "\t%s %llu\n",
          w->syntax == HD_ASM_SYNTAX_NASM ? "dq" : ".quad", value);
}

/* A byte list rather than a quoted string, because a byte list cannot be
 * reinterpreted by an assembler's own idea of escapes. */
void HDAsmEmitString(HDAsmWriter *w, const char *text, int length) {
  const char *directive = w->syntax == HD_ASM_SYNTAX_NASM ? "db" : ".byte";

  for (int i = 0; i < length; i++) {
    if (i % 16 == 0)
      fprintf(w->out, "%s\t%s ", i ? "\n" : "", directive);
    else
      fputs(", ", w->out);

    fprintf(w->out, "%d", (unsigned char)text[i]);
  }

  fprintf(w->out, "%s\t%s 0\n", length > 0 ? "\n" : "", directive);
}

void HDAsmEmitGlobal(HDAsmWriter *w, const char *symbol) {
  fprintf(w->out, "\t%s %s\n",
          w->syntax == HD_ASM_SYNTAX_NASM ? "global" : ".globl", symbol);
}
void HDAsmEmitExtern(HDAsmWriter *w, const char *symbol) {
  if (w->syntax == HD_ASM_SYNTAX_NASM)
      fprintf(w->out, "\textern %s\n", symbol);
}

void HDAsmEmitFile(HDAsmWriter *w, const char *source_name) {
  if (w->syntax == HD_ASM_SYNTAX_NASM) {
    fputs("bits 64\n", w->out);
    return;
  }

  fprintf(w->out, "\t.file \"%s\"\n", source_name);
}

void HDAsmPlaceSymbol(HDAsmWriter *w, const char *symbol) {
  fprintf(w->out, "%s:\n", symbol);
}

void HDAsmPlaceLabel(HDAsmWriter *w, HDAsmLabel label) {
  fprintf(w->out, "%s%d:\n", label_prefix(w, label.kind), label.number);
}

void HDAsmEmitBlankLine(HDAsmWriter *w) { fputc('\n', w->out); }

void HDAsmComment(HDAsmWriter *w, const char *format, ...) {
  if (w->syntax == HD_ASM_SYNTAX_NASM)
      fputs(";", w->out);
  else
      fputs(w->comment_open ? " *" : "/*", w->out);

  w->comment_open = 1;

  if (format) {
      va_list args;
      va_start(args, format);
      fputc(' ', w->out);
      vfprintf(w->out, format, args);
      va_end(args);
  }

  fputc('\n', w->out);
}

void HDAsmEndComment(HDAsmWriter *w) {
  if (w->syntax != HD_ASM_SYNTAX_NASM)
      fputs(" */\n", w->out);

  w->comment_open = 0;
}
