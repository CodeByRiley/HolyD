/* HolyD -> x86-64, for any target with a description in abi/.
 *
 * This file walks the AST and chooses instructions. Where an argument goes
 * is abi/'s decision and how an instruction is spelled is assembly/'s, so
 * nothing here names an argument register or formats a line of assembly.
 * Four things shape the output.
 *
 * Values are compiled to addresses. An HDValue is 56 bytes, too large to
 * return in registers under either Win64 or System V, so every expression is
 * compiled as "write your result at this address" and every call that yields
 * a value is handed a destination. Passing one as an argument is where the
 * two differ: Win64 takes the address of the caller's slot, System V takes a
 * copy in the stack argument area. arg_value and load_parameter handle both.
 *
 * Scratch is a stack, not a sequence. Each expression is given a destination
 * and the index of the first free scratch slot above it; its children take
 * slots from there. A pre-pass computes the high-water mark per function, so
 * the frame is sized by a maximum rather than by counting call sites in an
 * order two separate walks have to agree on. That is deliberately unlike
 * emit_c.c's _tN temporaries: a maximum cannot drift out of step.
 *
 * The frame is fixed at entry and never moves. Locals, their bound bits, the
 * scratch region and the outgoing-argument area are carved out by one `sub`
 * in the prologue, so outgoing arguments are written at fixed offsets from
 * RSP and everything else is addressed from RBP.
 *
 * Only caller-saved registers are touched. RAX, R10 and R11 are caller-saved
 * in both conventions and carry arguments in neither, so they are the only
 * working registers and this backend never has to save or restore anything
 * but RBP. RSI and RDI would not do: Win64 makes them callee-saved.
 */

#include "codegen.h"
#include "../../../runtime/ffi/ffi.h"
#include "../../../runtime/runtime.h"
#include "../abi/abi.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Taken from the header the runtime is built from rather than written out,
 * so this backend cannot disagree with the runtime it links against. */
#define HD_VALUE_SIZE ((int)sizeof(HDValue))
#define HD_VALUE_I64 ((int)offsetof(HDValue, i64))

/* The working registers. Never argument registers, so arguments can be put
 * in place in any order without one overwriting another. */
#define WORK HD_X64_RAX
#define COPY_FROM HD_X64_R10
#define COPY_TO HD_X64_R11

typedef struct {
  HDAsmWriter *w;
  enum HDTarget target;
  const HDX64Abi *abi;
  const HDResolution *resolution;
  ASTNode **functions;
  int function_count;

  /* The function being emitted. All frame offsets are negative from RBP. */
  int scope; /* resolver function index, or -1 at the top level */
  int in_main;
  int locals_base;
  int bound_base;
  int scratch_base;
  int sret_off;
  int outgoing_bytes; /* widest outgoing call, sizing the argument area */

  /* The call whose arguments are being put in place. */
  HDX64ArgCursor args;

  int next_label;
  /* Where a break and a continue in the innermost loop jump, with number -1
   * outside any loop. Saved and restored around each loop, so nesting works
   * without a separate stack. */
  HDAsmLabel break_label;
  HDAsmLabel continue_label;
  int had_error;
} Asm;

static void emit_expr(Asm *a, ASTNode *node, HDAsmOperand dest,
                      int next);
static void emit_stmt(Asm *a, ASTNode *node, int next);

static void emit_error(Asm *a, const char *message) {
  printf("Emit error: %s\n", message);
  a->had_error = 1;
}

static int name_is(const char *a, int a_len, const char *b) {
  int b_len = (int)strlen(b);
  return a_len == b_len && strncmp(a, b, (size_t)a_len) == 0;
}

static int find_function(Asm *a, const char *name, int len) {
  for (int i = 0; i < a->function_count; i++) {
    ASTNode *fn = a->functions[i];
    if (fn->as.function_decl.name_length == len &&
        strncmp(fn->as.function_decl.name, name, (size_t)len) == 0)
      return i;
  }
  return -1;
}

/* Mirrors is_print_builtin in compiler.c and emit_c.c, including the order
 * it is checked in: a print name wins over a native and over a user
 * function. */
static int is_print_builtin(const char *name, int len, int *add_newline) {
  if (name_is(name, len, "Print") || name_is(name, len, "print") ||
      name_is(name, len, "write")) {
    *add_newline = 0;
    return 1;
  }
  if (name_is(name, len, "PrintLn") || name_is(name, len, "println") ||
      name_is(name, len, "writeln")) {
    *add_newline = 1;
    return 1;
  }
  return 0;
}

/* ---------------- Names and locations ------------------------------------ */

static void sanitize_into(char *buf, size_t size, const char *name, int len) {
  size_t out = 0;
  for (int i = 0; i < len && out + 1 < size; i++) {
    char c = name[i];
    buf[out++] = (isalnum((unsigned char)c) || c == '_') ? c : '_';
  }
  buf[out] = '\0';
}

/* One symbol per global slot and one per function. The index keeps them
 * unique whatever the script called things; the name keeps the listing
 * readable. */
static void global_symbol(Asm *a, int slot, char *buf, size_t size) {
  const HDSymbol *symbol = HDResolutionSlotSymbol(a->resolution, -1, slot);
  char clean[40];
  if (!symbol) {
    snprintf(buf, size, "hd_g%d", slot);
    return;
  }
  sanitize_into(clean, sizeof(clean), symbol->name, symbol->name_length);
  snprintf(buf, size, "hd_g%d_%s", slot, clean);
}

/* The word saying whether the declaration of a global has run. */
static void bound_symbol(Asm *a, int slot, char *buf, size_t size) {
  char symbol[64];
  global_symbol(a, slot, symbol, sizeof(symbol));
  snprintf(buf, size, "%s_bound", symbol);
}

static void function_symbol(Asm *a, int index, char *buf, size_t size) {
  ASTNode *fn = a->functions[index];
  char clean[40];
  sanitize_into(clean, sizeof(clean), fn->as.function_decl.name,
                fn->as.function_decl.name_length);
  snprintf(buf, size, "hd_fn_%d_%s", index, clean);
}

static HDAsmOperand loc_frame(int offset) {
  return HDAsmBase(HD_X64_RBP, offset);
}

static HDAsmOperand loc_environment(void) { return HDAsmSymbol("hd_globals"); }

static HDAsmOperand loc_local(Asm *a, int slot) {
  return loc_frame(a->locals_base + slot * HD_VALUE_SIZE);
}

static HDAsmOperand loc_bound_local(Asm *a, int slot) {
  return loc_frame(a->bound_base + slot * 8);
}

static int scratch_offset(Asm *a, int index) {
  return a->scratch_base + index * HD_VALUE_SIZE;
}

static HDAsmOperand loc_scratch(Asm *a, int index) {
  return loc_frame(scratch_offset(a, index));
}

static HDAsmOperand loc_global(Asm *a, int slot) {
  char symbol[64];
  global_symbol(a, slot, symbol, sizeof(symbol));
  return HDAsmSymbol(symbol);
}

static HDAsmOperand loc_bound_global(Asm *a, int slot) {
  char symbol[80];
  bound_symbol(a, slot, symbol, sizeof(symbol));
  return HDAsmSymbol(symbol);
}

/* Where a resolved name lives. Only meaningful for a symbol the resolver
 * gave a slot to; an external name has no home but the Environment. */
static HDAsmOperand loc_symbol(Asm *a, const HDSymbol *symbol) {
  if (symbol->storage == HD_SYMBOL_LOCAL)
    return loc_local(a, symbol->slot);
  return loc_global(a, symbol->slot);
}

static HDAsmOperand loc_symbol_bound(Asm *a, const HDSymbol *symbol) {
  if (symbol->storage == HD_SYMBOL_LOCAL)
    return loc_bound_local(a, symbol->slot);
  return loc_bound_global(a, symbol->slot);
}

/* Parameters are the one kind of local bound on entry, so they carry no bit
 * and end the fallback chain immediately. */
static int has_bound_bit(const HDSymbol *symbol) {
  return !(symbol->flags & HD_SYMBOL_PARAMETER);
}

static const HDSymbol *global_fallback(Asm *a, const HDSymbol *symbol) {
  const HDSymbol *fallback =
      HDResolutionSymbol(a->resolution, symbol->fallback_id);
  if (fallback && fallback->storage == HD_SYMBOL_GLOBAL)
    return fallback;
  return NULL;
}

static const HDSymbol *symbol_for(Asm *a, const ASTNode *node,
                                  HDBindingRole role) {
  const HDBinding *binding = HDResolutionBinding(a->resolution, node, role);
  if (!binding)
    return NULL;
  return HDResolutionSymbol(a->resolution, binding->symbol_id);
}

/* ---------------- Constants ----------------------------------------------- */

static HDAsmLabel new_constant(Asm *a) {
  return (HDAsmLabel){HD_ASM_LABEL_CONSTANT, a->next_label++};
}

/* Source bytes verbatim: the runtime unescapes at print time exactly as it
 * does for the VM, so what reaches read-only data has to be the bytes the VM
 * holds. */
static HDAsmOperand emit_string_constant(Asm *a, const char *text,
                                         int length) {
  HDAsmLabel label = new_constant(a);
  HDAsmEmitSection(a->w, HD_ASM_SECTION_RODATA);
  HDAsmPlaceLabel(a->w, label);
  HDAsmEmitString(a->w, text, length);
  HDAsmEmitSection(a->w, HD_ASM_SECTION_TEXT);
  return HDAsmLabelMemory(label);
}

/* The bit pattern, not the digits: there is no reason to route a double
 * through a second parser when the bits are already here. */
static HDAsmOperand emit_double_constant(Asm *a, double value) {
  unsigned long long bits;
  HDAsmLabel label = new_constant(a);
  memcpy(&bits, &value, sizeof(bits));
  HDAsmEmitSection(a->w, HD_ASM_SECTION_RODATA);
  HDAsmEmitAlign(a->w, 8);
  HDAsmPlaceLabel(a->w, label);
  HDAsmEmitQuad(a->w, bits);
  HDAsmEmitSection(a->w, HD_ASM_SECTION_TEXT);
  return HDAsmLabelMemory(label);
}

/* ---------------- Instructions -------------------------------------------- */

static void move(Asm *a, HDAsmOperand dest, HDAsmOperand source) {
  HDAsmEmit2(a->w, HD_ASM_MOV64, dest, source);
}

static void load_address(Asm *a, HDX64Reg dest, HDAsmOperand memory) {
  HDAsmEmit2(a->w, HD_ASM_LEA64, HDAsmReg(dest), memory);
}

/* Seven quadwords from COPY_FROM to COPY_TO through WORK. Inline rather than
 * a helper call, because a call would need its own argument area; the code
 * size is the honest cost of boxing every value. */
static void copy_bytes(Asm *a) {
  for (int offset = 0; offset < HD_VALUE_SIZE; offset += 8) {
    move(a, HDAsmReg(WORK), HDAsmBase(COPY_FROM, offset));
    move(a, HDAsmBase(COPY_TO, offset), HDAsmReg(WORK));
  }
}

static void copy_value(Asm *a, HDAsmOperand dest, HDAsmOperand src) {
  load_address(a, COPY_FROM, src);
  load_address(a, COPY_TO, dest);
  copy_bytes(a);
}

static void copy_from_pointer(Asm *a, HDX64Reg pointer, HDAsmOperand dest) {
  move(a, HDAsmReg(COPY_FROM), HDAsmReg(pointer));
  load_address(a, COPY_TO, dest);
  copy_bytes(a);
}

static void set_bound(Asm *a, HDAsmOperand bound, int value) {
  move(a, bound, HDAsmImm(value));
}

static void zero_eax(Asm *a) {
  HDAsmEmit2(a->w, HD_ASM_XOR32, HDAsmReg(HD_X64_RAX), HDAsmReg(HD_X64_RAX));
}

static HDAsmLabel new_label(Asm *a) {
  return (HDAsmLabel){HD_ASM_LABEL_BRANCH, a->next_label++};
}

static void place_label(Asm *a, HDAsmLabel label) {
  HDAsmPlaceLabel(a->w, label);
}

static void jump(Asm *a, HDAsmLabel label) {
  HDAsmEmitJump(a->w, HD_ASM_JUMP_ALWAYS, label);
}

static void jump_if(Asm *a, HDAsmJump condition, HDAsmLabel label) {
  HDAsmEmitJump(a->w, condition, label);
}

static void compare_with_zero(Asm *a, HDAsmOperand memory) {
  HDAsmEmit2(a->w, HD_ASM_CMP64, memory, HDAsmImm(0));
}

/* ---------------- Passing arguments --------------------------------------- */

/* A call is written as begin_call, then one arg_ function per parameter from
 * left to right, then call. The callee's C prototype decides which: an
 * HDValue parameter takes arg_value and an `HDValue *` takes arg_address.
 * Win64 would forgive confusing the two, since both are an address there.
 * System V would not. */
static void begin_call(Asm *a) { a->args = HDX64ArgsBegin(a->abi); }

static HDX64ArgPlace next_arg(Asm *a, HDX64ArgClass arg_class) {
  return HDX64ArgsNext(&a->args, arg_class);
}

static HDAsmOperand outgoing(HDX64ArgPlace place) {
  return HDAsmBase(HD_X64_RSP, place.stack_offset);
}

static void put_address(Asm *a, HDX64ArgPlace place, HDAsmOperand memory) {
  if (place.kind == HD_X64_PLACE_REGISTER) {
    load_address(a, place.reg, memory);
  } else {
    load_address(a, WORK, memory);
    move(a, outgoing(place), HDAsmReg(WORK));
  }
}

/* Where the callee writes the HDValue it returns. Comes before every other
 * argument. */
static void arg_result(Asm *a, HDAsmOperand dest) {
  put_address(a, HDX64ArgsHiddenReturn(&a->args), dest);
}

static void arg_address(Asm *a, HDAsmOperand memory) {
  put_address(a, next_arg(a, HD_X64_ARG_INTEGER), memory);
}

static void arg_value(Asm *a, HDAsmOperand value) {
  HDX64ArgPlace place = next_arg(a, HD_X64_ARG_VALUE);
  if (place.by_reference)
    put_address(a, place, value);
  else
    copy_value(a, outgoing(place), value);
}

static void arg_i32(Asm *a, int value) {
  HDX64ArgPlace place = next_arg(a, HD_X64_ARG_INTEGER);
  HDAsmEmit2(a->w, HD_ASM_MOV32,
             place.kind == HD_X64_PLACE_REGISTER ? HDAsmReg(place.reg)
                                                 : outgoing(place),
             HDAsmImm(value));
}

static void arg_i64(Asm *a, long long value) {
  HDX64ArgPlace place = next_arg(a, HD_X64_ARG_INTEGER);
  HDX64Reg reg = place.kind == HD_X64_PLACE_REGISTER ? place.reg : WORK;
  HDAsmEmit2(a->w, HD_ASM_MOV64_IMM64, HDAsmReg(reg), HDAsmImm(value));
  if (place.kind == HD_X64_PLACE_STACK)
    move(a, outgoing(place), HDAsmReg(reg));
}

/* An I64 already in memory. */
static void arg_load_i64(Asm *a, HDAsmOperand memory) {
  HDX64ArgPlace place = next_arg(a, HD_X64_ARG_INTEGER);
  HDX64Reg reg = place.kind == HD_X64_PLACE_REGISTER ? place.reg : WORK;
  move(a, HDAsmReg(reg), memory);
  if (place.kind == HD_X64_PLACE_STACK)
    move(a, outgoing(place), HDAsmReg(reg));
}

static void arg_load_f64(Asm *a, HDAsmOperand memory) {
  HDX64ArgPlace place = next_arg(a, HD_X64_ARG_FLOAT);
  if (place.kind == HD_X64_PLACE_XMM) {
    HDAsmEmit2(a->w, HD_ASM_MOVSD, HDAsmXmm(place.xmm), memory);
  } else {
    move(a, HDAsmReg(WORK), memory);
    move(a, outgoing(place), HDAsmReg(WORK));
  }
}

/* An int just returned or computed, widened. RAX is the working register, so
 * this has to come before any argument that might go through it. */
static void arg_eax_as_i64(Asm *a) {
  HDX64ArgPlace place = next_arg(a, HD_X64_ARG_INTEGER);
  HDX64Reg reg = place.kind == HD_X64_PLACE_REGISTER ? place.reg : WORK;
  HDAsmEmit2(a->w, HD_ASM_MOVSX_64_32, HDAsmReg(reg), HDAsmReg(HD_X64_RAX));
  if (place.kind == HD_X64_PLACE_STACK)
    move(a, outgoing(place), HDAsmReg(reg));
}

/* The prologue has already fixed the outgoing area's size, so a call the
 * sizing pass did not allow for would overwrite this frame's own scratch. */
static void call(Asm *a, const char *symbol) {
  if (a->args.stack_bytes > a->outgoing_bytes)
    emit_error(a, "call needs more argument space than its frame reserves.");
  HDAsmEmitCall(a->w, symbol);
}

/* HDTruthy returns an int, so the answer comes back in EAX. */
static void emit_truthy(Asm *a, HDAsmOperand value) {
  begin_call(a);
  arg_value(a, value);
  call(a, "HDTruthy");
  HDAsmEmit2(a->w, HD_ASM_TEST32, HDAsmReg(HD_X64_RAX), HDAsmReg(HD_X64_RAX));
}

/* ---------------- Reading and writing names ------------------------------- */

static void emit_name_args(Asm *a, const char *name, int length) {
  arg_address(a, emit_string_constant(a, name, length));
  arg_i32(a, length);
}

/* dest = what the name means right now: this frame, then a global of the
 * same name, then the Environment, which is where the FFI constants live and
 * where an undefined name finally becomes an error. The same chain emit_c.c
 * writes as nested conditionals. */
static void emit_load(Asm *a, const HDSymbol *symbol, const char *name,
                      int length, HDAsmOperand dest) {
  if (!symbol || symbol->storage == HD_SYMBOL_EXTERNAL) {
    begin_call(a);
    arg_result(a, dest);
    arg_address(a, loc_environment());
    emit_name_args(a, name, length);
    call(a, "HDLoadX");
    return;
  }

  if (!has_bound_bit(symbol)) {
    copy_value(a, dest, loc_symbol(a, symbol));
    return;
  }

  const HDSymbol *fallback = global_fallback(a, symbol);
  HDAsmLabel done = new_label(a);
  HDAsmLabel unbound = new_label(a);

  compare_with_zero(a, loc_symbol_bound(a, symbol));
  jump_if(a, HD_ASM_JUMP_EQUAL, unbound);
  copy_value(a, dest, loc_symbol(a, symbol));
  jump(a, done);

  place_label(a, unbound);
  if (fallback) {
    HDAsmLabel external = new_label(a);
    compare_with_zero(a, loc_symbol_bound(a, fallback));
    jump_if(a, HD_ASM_JUMP_EQUAL, external);
    copy_value(a, dest, loc_symbol(a, fallback));
    jump(a, done);
    place_label(a, external);
  }
  begin_call(a);
  arg_result(a, dest);
  arg_address(a, loc_environment());
  emit_name_args(a, name, length);
  call(a, "HDLoadX");

  place_label(a, done);
}

/* An assignment writes to whatever the name already means, and only binds a
 * new slot when the name means nothing yet. */
static void emit_store(Asm *a, const HDSymbol *symbol, const char *name,
                       int length, HDAsmOperand value) {
  if (!symbol || symbol->storage == HD_SYMBOL_EXTERNAL) {
    begin_call(a);
    arg_address(a, loc_environment());
    emit_name_args(a, name, length);
    arg_value(a, value);
    call(a, "EnvSet");
    return;
  }

  if (!has_bound_bit(symbol)) {
    copy_value(a, loc_symbol(a, symbol), value);
    return;
  }

  const HDSymbol *fallback = global_fallback(a, symbol);
  HDAsmLabel done = new_label(a);
  HDAsmLabel own = new_label(a);
  HDAsmLabel bind = new_label(a);

  compare_with_zero(a, loc_symbol_bound(a, symbol));
  jump_if(a, HD_ASM_JUMP_NOT_EQUAL, own);

  if (fallback) {
    HDAsmLabel not_global = new_label(a);
    compare_with_zero(a, loc_symbol_bound(a, fallback));
    jump_if(a, HD_ASM_JUMP_EQUAL, not_global);
    copy_value(a, loc_symbol(a, fallback), value);
    jump(a, done);
    place_label(a, not_global);
  }

  /* Nothing in the program has bound the name, so the Environment decides:
   * an FFI constant of that name is written through, and only a name nothing
   * knows about binds a slot here. */
  begin_call(a);
  arg_address(a, loc_environment());
  emit_name_args(a, name, length);
  call(a, "EnvGet");
  HDAsmEmit2(a->w, HD_ASM_TEST64, HDAsmReg(HD_X64_RAX), HDAsmReg(HD_X64_RAX));
  jump_if(a, HD_ASM_JUMP_ZERO, bind);
  begin_call(a);
  arg_address(a, loc_environment());
  emit_name_args(a, name, length);
  arg_value(a, value);
  call(a, "EnvSet");
  jump(a, done);

  place_label(a, bind);
  copy_value(a, loc_symbol(a, symbol), value);
  set_bound(a, loc_symbol_bound(a, symbol), 1);
  jump(a, done);

  place_label(a, own);
  copy_value(a, loc_symbol(a, symbol), value);
  place_label(a, done);
}

/* Binds a name to a value already computed, for the two variables a foreach
 * declares each turn. */
static void emit_bind(Asm *a, const HDSymbol *symbol, const char *name,
                      int length, HDAsmOperand value) {
  if (!symbol || symbol->storage == HD_SYMBOL_EXTERNAL) {
    begin_call(a);
    arg_address(a, loc_environment());
    emit_name_args(a, name, length);
    arg_value(a, value);
    call(a, "EnvDefine");
    return;
  }
  copy_value(a, loc_symbol(a, symbol), value);
  if (has_bound_bit(symbol))
    set_bound(a, loc_symbol_bound(a, symbol), 1);
}

/* ---------------- Scratch sizing ------------------------------------------ */

static int scratch_for_expr(Asm *a, ASTNode *node);
static int scratch_for_stmt(Asm *a, ASTNode *node);

static int max_int(int left, int right) { return left > right ? left : right; }

/* Makes room for a call taking the hidden result pointer, then `integers`
 * integer arguments, then `values` HDValues. */
static void reserve_call(Asm *a, int integers, int values) {
  HDX64ArgCursor cursor = HDX64ArgsBegin(a->abi);
  HDX64ArgsHiddenReturn(&cursor);
  for (int i = 0; i < integers; i++)
    HDX64ArgsNext(&cursor, HD_X64_ARG_INTEGER);
  for (int i = 0; i < values; i++)
    HDX64ArgsNext(&cursor, HD_X64_ARG_VALUE);
  a->outgoing_bytes = max_int(a->outgoing_bytes, cursor.stack_bytes);
}

/* Every runtime entry point fits in one of these two shapes: HDNativeX is
 * the widest without HDValue parameters, HDIndexSetX takes the most of them.
 * Every frame has room for both, so only calls whose width depends on the
 * script need sizing one by one. */
static void reserve_runtime_calls(Asm *a) {
  a->outgoing_bytes = 0;
  reserve_call(a, 4, 0);
  reserve_call(a, 0, 3);
}

static int scratch_for_expr(Asm *a, ASTNode *node) {
  if (!node)
    return 0;
  switch (node->type) {
  case AST_NUMBER:
  case AST_FLOAT:
  case AST_STRING:
  case AST_VAR_REF:
    return 0;

  case AST_BINARY_OP: {
    TokenType op = node->as.binary_op.operator_type;
    int children = max_int(scratch_for_expr(a, node->as.binary_op.left),
                           scratch_for_expr(a, node->as.binary_op.right));
    /* Short-circuit reuses one slot for both sides; every other operator
     * needs both operands live at the call. */
    return (op == TOKEN_ANDAND || op == TOKEN_OROR) ? 1 + children
                                                    : 2 + children;
  }

  case AST_UNARY_OP:
    return (node->as.unary_op.operator_type == TOKEN_MINUS ? 2 : 1) +
           scratch_for_expr(a, node->as.unary_op.operand);

  case AST_CAST:
    return 1 + scratch_for_expr(a, node->as.cast.expression);

  case AST_TERNARY_OP:
    return max_int(
        1 + scratch_for_expr(a, node->as.ternary_op.condition),
        max_int(scratch_for_expr(a, node->as.ternary_op.true_expr),
                scratch_for_expr(a, node->as.ternary_op.false_expr)));

  case AST_CALL: {
    int argc = node->as.call.argument_count;
    int inner = 0;
    for (int i = 0; i < argc; i++)
      inner = max_int(inner, scratch_for_expr(a, node->as.call.arguments[i]));
    reserve_call(a, 0, argc);
    return argc + inner;
  }

  case AST_ARRAY_LITERAL: {
    int count = node->as.array_literal.element_count;
    int inner = 0;
    for (int i = 0; i < count; i++)
      inner = max_int(inner,
                      scratch_for_expr(a, node->as.array_literal.elements[i]));
    /* More than HDArrayNewX uses, since it is passed one pointer to all of
     * the elements. Trimming it would only make frames smaller. */
    reserve_call(a, count, 0);
    return count + inner;
  }

  case AST_INDEX:
    return 2 + max_int(scratch_for_expr(a, node->as.index_expr.target),
                       scratch_for_expr(a, node->as.index_expr.index));

  case AST_ARRAY_LEN_EXPR:
    return 1 + scratch_for_expr(a, node->as.array_length_expr.target);

  default:
    return 0;
  }
}

static int scratch_for_stmt(Asm *a, ASTNode *node) {
  if (!node)
    return 0;
  switch (node->type) {
  case AST_VAR_DECL:
    /* Evaluated straight into its slot when it has one; the extra slot is
     * for an external name, which has to be staged for EnvDefine. */
    return 1 + scratch_for_expr(a, node->as.variable_decl.initializer);

  case AST_ASSIGN:
    return 1 + scratch_for_expr(a, node->as.assignment.value);

  case AST_INDEX_ASSIGN:
    return 3 +
           max_int(scratch_for_expr(a, node->as.index_assignment.target),
                   max_int(scratch_for_expr(a, node->as.index_assignment.index),
                           scratch_for_expr(a, node->as.index_assignment.value)));

  case AST_BLOCK: {
    int most = 0;
    for (int i = 0; i < node->as.block.statement_count; i++)
      most = max_int(most, scratch_for_stmt(a, node->as.block.statements[i]));
    return most;
  }

  case AST_IF:
    return max_int(
        1 + scratch_for_expr(a, node->as.if_statement.condition),
        max_int(scratch_for_stmt(a, node->as.if_statement.then_branch),
                scratch_for_stmt(a, node->as.if_statement.else_branch)));

  case AST_WHILE:
    return max_int(1 + scratch_for_expr(a, node->as.while_statement.condition),
                   scratch_for_stmt(a, node->as.while_statement.body));

  case AST_FOR:
    return max_int(
        max_int(scratch_for_stmt(a, node->as.for_statement.initializer),
                1 + scratch_for_expr(a, node->as.for_statement.condition)),
        max_int(scratch_for_stmt(a, node->as.for_statement.body),
                scratch_for_stmt(a, node->as.for_statement.increment)));

  /* Four slots stay reserved for the whole loop: the array, the counter,
   * somewhere to stage each turn's length and element, and the boxed index
   * HDIndexX needs. The body builds above all of them, which is why this
   * adds rather than takes a maximum with them. */
  case AST_FOREACH:
    return 4 + max_int(scratch_for_expr(
                           a, node->as.foreach_statement.array_expression),
                       scratch_for_stmt(a, node->as.foreach_statement.body));

  case AST_RETURN:
    return 1 + scratch_for_expr(a, node->as.return_statement.expression);

  /* A bare string is HolyC's implicit print: one slot for the argument
   * array and one for the discarded result. */
  case AST_STRING:
    return 2;

  case AST_VAR_REF:
    return 1;

  case AST_FUNC_DECL:
  case AST_LABEL:
  case AST_GOTO:
  case AST_BREAK:
  case AST_CONTINUE:
    return 0;

  default:
    return 1 + scratch_for_expr(a, node);
  }
}

/* ---------------- Calls --------------------------------------------------- */

static int binop_code(TokenType op) {
  switch (op) {
  case TOKEN_PLUS: return HD_ADD;
  case TOKEN_MINUS: return HD_SUB;
  case TOKEN_STAR: return HD_MUL;
  case TOKEN_SLASH: return HD_DIV;
  case TOKEN_PERCENT: return HD_MOD;
  case TOKEN_POW: return HD_POW;
  case TOKEN_EQEQ: return HD_EQ;
  case TOKEN_NEQ: return HD_NE;
  case TOKEN_LT: return HD_LT;
  case TOKEN_GT: return HD_GT;
  case TOKEN_LTEQ: return HD_LE;
  case TOKEN_GTEQ: return HD_GE;
  case TOKEN_AMPERSAND: return HD_BAND;
  case TOKEN_OR: return HD_BOR;
  case TOKEN_XOR: return HD_BXOR;
  case TOKEN_SHL: return HD_SHL;
  case TOKEN_SHR: return HD_SHR;
  case TOKEN_USHR: return HD_USHR;
  case TOKEN_TILDE: return HD_CONCAT;
  default: return -1;
  }
}

/* Same precedence the VM uses: print, then native, then user function. */
static void emit_call(Asm *a, ASTNode *node, HDAsmOperand dest, int next) {
  const char *name = node->as.call.callee_name;
  int length = node->as.call.callee_name_length;
  int argc = node->as.call.argument_count;
  int add_newline = 0;
  int index = -1;

  int is_print = is_print_builtin(name, length, &add_newline);
  int is_native = !is_print && ffi_lookup_native(name, length) != NULL;

  if (!is_print && !is_native) {
    index = find_function(a, name, length);
    if (index < 0) {
      /* Deferred to run time, as in the VM: a script that never reaches this
       * call still runs, and its arguments are never evaluated. */
      begin_call(a);
      arg_result(a, dest);
      emit_name_args(a, name, length);
      call(a, "HDUnknownFunctionX");
      return;
    }
    ASTNode *fn = a->functions[index];
    if (fn->as.function_decl.parameter_count != argc) {
      begin_call(a);
      arg_result(a, dest);
      emit_name_args(a, name, length);
      arg_i32(a, fn->as.function_decl.parameter_count);
      arg_i32(a, argc);
      call(a, "HDArityX");
      return;
    }
  }

  /* Arguments land in consecutive scratch slots, left to right: the order
   * the VM evaluates them in, and the contiguous array the runtime's
   * variadic entry points want. */
  for (int i = 0; i < argc; i++)
    emit_expr(a, node->as.call.arguments[i], loc_scratch(a, next + i),
              next + argc);

  HDAsmOperand args = loc_scratch(a, next);

  if (is_print) {
    begin_call(a);
    arg_result(a, dest);
    arg_i32(a, argc);
    arg_address(a, args);
    arg_i32(a, add_newline);
    call(a, "HDPrintN");
    return;
  }
  if (is_native) {
    begin_call(a);
    arg_result(a, dest);
    emit_name_args(a, name, length);
    arg_i32(a, argc);
    arg_address(a, args);
    call(a, "HDNativeX");
    return;
  }

  char symbol[64];
  function_symbol(a, index, symbol, sizeof(symbol));
  begin_call(a);
  arg_result(a, dest);
  for (int i = 0; i < argc; i++)
    arg_value(a, loc_scratch(a, next + i));
  call(a, symbol);
}

static void emit_array_literal(Asm *a, ASTNode *node, HDAsmOperand dest,
                               int next) {
  int count = node->as.array_literal.element_count;
  for (int i = 0; i < count; i++) {
    emit_expr(a, node->as.array_literal.elements[i], loc_scratch(a, next + i),
              next + count);
  }
  begin_call(a);
  arg_result(a, dest);
  arg_i32(a, count);
  arg_address(a, loc_scratch(a, next));
  call(a, "HDArrayNewX");
}

/* ---------------- Expressions --------------------------------------------- */

static void emit_expr(Asm *a, ASTNode *node, HDAsmOperand dest, int next) {
  if (a->had_error)
    return;
  if (!node) {
    begin_call(a);
    arg_result(a, dest);
    arg_i64(a, 0);
    call(a, "int_value");
    return;
  }

  switch (node->type) {
  case AST_NUMBER:
    begin_call(a);
    arg_result(a, dest);
    arg_i64(a, node->as.integer_literal.value);
    call(a, "int_value");
    break;

  case AST_FLOAT: {
    HDAsmOperand constant =
        emit_double_constant(a, node->as.float_literal.value);
    begin_call(a);
    arg_result(a, dest);
    arg_load_f64(a, constant);
    call(a, "float_value");
    break;
  }

  case AST_STRING: {
    HDAsmOperand constant = emit_string_constant(
        a, node->as.string_literal.value, node->as.string_literal.length);
    begin_call(a);
    arg_result(a, dest);
    arg_address(a, constant);
    arg_i32(a, node->as.string_literal.length);
    call(a, "string_value");
    break;
  }

  case AST_VAR_REF:
    emit_load(a, symbol_for(a, node, HD_BINDING_READ),
              node->as.variable_ref.name, node->as.variable_ref.name_length,
              dest);
    break;

  case AST_BINARY_OP: {
    TokenType op = node->as.binary_op.operator_type;

    /* && and || short-circuit through jumps exactly as the VM's do, and
     * yield 0 or 1 like its normalising pushes. */
    if (op == TOKEN_ANDAND || op == TOKEN_OROR) {
      HDAsmOperand slot = loc_scratch(a, next);
      HDAsmLabel settled = new_label(a);
      HDAsmLabel join = new_label(a);

      emit_expr(a, node->as.binary_op.left, slot, next + 1);
      emit_truthy(a, slot);
      jump_if(a,
              op == TOKEN_ANDAND ? HD_ASM_JUMP_ZERO : HD_ASM_JUMP_NOT_ZERO,
              settled);

      emit_expr(a, node->as.binary_op.right, slot, next + 1);
      emit_truthy(a, slot);
      HDAsmEmit1(a->w, HD_ASM_SETNE8, HDAsmReg(HD_X64_RAX));
      HDAsmEmit2(a->w, HD_ASM_MOVZX_32_8, HDAsmReg(HD_X64_RAX),
                 HDAsmReg(HD_X64_RAX));
      jump(a, join);

      place_label(a, settled);
      if (op == TOKEN_ANDAND)
        zero_eax(a);
      else
        HDAsmEmit2(a->w, HD_ASM_MOV32, HDAsmReg(HD_X64_RAX), HDAsmImm(1));

      place_label(a, join);
      begin_call(a);
      HDX64ArgPlace result = HDX64ArgsHiddenReturn(&a->args);
      arg_eax_as_i64(a);
      put_address(a, result, dest);
      call(a, "int_value");
      break;
    }

    int code = binop_code(op);
    if (code < 0) {
      emit_error(a, "unsupported binary operator.");
      break;
    }
    emit_expr(a, node->as.binary_op.left, loc_scratch(a, next), next + 2);
    emit_expr(a, node->as.binary_op.right, loc_scratch(a, next + 1), next + 2);
    begin_call(a);
    arg_result(a, dest);
    arg_i32(a, code);
    arg_value(a, loc_scratch(a, next));
    arg_value(a, loc_scratch(a, next + 1));
    call(a, "HDBinaryX");
    break;
  }

  /* Unary minus is 0 - x rather than its own operation, and negation asks
   * HDNot, which asks HDTruthy , both exactly as the VM does them. */
  case AST_UNARY_OP:
    if (node->as.unary_op.operator_type == TOKEN_MINUS) {
      begin_call(a);
      arg_result(a, loc_scratch(a, next));
      arg_i64(a, 0);
      call(a, "int_value");
      emit_expr(a, node->as.unary_op.operand, loc_scratch(a, next + 1),
                next + 2);
      begin_call(a);
      arg_result(a, dest);
      arg_i32(a, HD_SUB);
      arg_value(a, loc_scratch(a, next));
      arg_value(a, loc_scratch(a, next + 1));
      call(a, "HDBinaryX");
    } else if (node->as.unary_op.operator_type == TOKEN_BANG) {
      emit_expr(a, node->as.unary_op.operand, loc_scratch(a, next), next + 1);
      begin_call(a);
      arg_result(a, dest);
      arg_value(a, loc_scratch(a, next));
      call(a, "HDNot");
    } else {
      emit_error(a, "unsupported unary operator.");
    }
    break;

  case AST_CAST: {
    HDCastKind kind;
    if (!HDCastKindFromTypeSyntax(node->as.cast.target_type, &kind)) {
      emit_error(a, "cast target must be Bool, an integer type, or F64.");
      break;
    }
    emit_expr(a, node->as.cast.expression, loc_scratch(a, next), next + 1);
    begin_call(a);
    arg_result(a, dest);
    arg_i32(a, (int)kind);
    arg_value(a, loc_scratch(a, next));
    call(a, "HDCastX");
    break;
  }

  case AST_TERNARY_OP: {
    HDAsmLabel other = new_label(a);
    HDAsmLabel join = new_label(a);
    emit_expr(a, node->as.ternary_op.condition, loc_scratch(a, next), next + 1);
    emit_truthy(a, loc_scratch(a, next));
    jump_if(a, HD_ASM_JUMP_ZERO, other);
    emit_expr(a, node->as.ternary_op.true_expr, dest, next);
    jump(a, join);
    place_label(a, other);
    emit_expr(a, node->as.ternary_op.false_expr, dest, next);
    place_label(a, join);
    break;
  }

  case AST_CALL:
    emit_call(a, node, dest, next);
    break;

  case AST_ARRAY_LITERAL:
    emit_array_literal(a, node, dest, next);
    break;

  case AST_INDEX:
    emit_expr(a, node->as.index_expr.target, loc_scratch(a, next), next + 2);
    emit_expr(a, node->as.index_expr.index, loc_scratch(a, next + 1), next + 2);
    begin_call(a);
    arg_result(a, dest);
    arg_value(a, loc_scratch(a, next));
    arg_value(a, loc_scratch(a, next + 1));
    call(a, "HDIndexX");
    break;

  case AST_ARRAY_LEN_EXPR:
    emit_expr(a, node->as.array_length_expr.target, loc_scratch(a, next),
              next + 1);
    begin_call(a);
    arg_result(a, dest);
    arg_value(a, loc_scratch(a, next));
    call(a, "HDLengthX");
    break;

  default:
    emit_error(a, "statement used where an expression was expected.");
    break;
  }
}

/* ---------------- Returning ----------------------------------------------- */

static void close_frame(Asm *a) {
  HDAsmEmit0(a->w, HD_ASM_LEAVE);
  HDAsmEmit0(a->w, HD_ASM_RET);
}

/* Through the hidden pointer the caller gave us, which is also what a
 * function returning an HDValue leaves in RAX. */
static void return_value(Asm *a, HDAsmOperand value) {
  load_address(a, COPY_FROM, value);
  move(a, HDAsmReg(COPY_TO), loc_frame(a->sret_off));
  copy_bytes(a);
  move(a, HDAsmReg(HD_X64_RAX), loc_frame(a->sret_off));
  close_frame(a);
}

static void return_from_main(Asm *a) {
  zero_eax(a);
  close_frame(a);
}

/* ---------------- Statements ---------------------------------------------- */

static void emit_body(Asm *a, ASTNode *node, int next) {
  if (!node)
    return;
  if (node->type == AST_BLOCK) {
    for (int i = 0; i < node->as.block.statement_count; i++)
      emit_stmt(a, node->as.block.statements[i], next);
    return;
  }
  emit_stmt(a, node, next);
}

/* A declaration binds its own slot whatever else the name meant. Evaluating
 * straight into the slot is safe even when the initialiser reads the name it
 * declares: the read happens first and finds the slot still unbound, and the
 * runtime writes its result through the destination pointer only on the way
 * out. */
static void emit_define(Asm *a, const HDSymbol *symbol, const char *name,
                        int length, ASTNode *value, int next) {
  if (!symbol || symbol->storage == HD_SYMBOL_EXTERNAL) {
    emit_expr(a, value, loc_scratch(a, next), next + 1);
    emit_bind(a, symbol, name, length, loc_scratch(a, next));
    return;
  }
  emit_expr(a, value, loc_symbol(a, symbol), next);
  if (has_bound_bit(symbol))
    set_bound(a, loc_symbol_bound(a, symbol), 1);
}

static void emit_stmt(Asm *a, ASTNode *node, int next) {
  if (!node || a->had_error)
    return;

  switch (node->type) {
  case AST_VAR_DECL:
    emit_define(a, symbol_for(a, node, HD_BINDING_DECLARATION),
                node->as.variable_decl.name,
                node->as.variable_decl.name_length,
                node->as.variable_decl.initializer, next);
    break;

  case AST_ASSIGN:
    emit_expr(a, node->as.assignment.value, loc_scratch(a, next), next + 1);
    emit_store(a, symbol_for(a, node, HD_BINDING_WRITE),
               node->as.assignment.name, node->as.assignment.name_length,
               loc_scratch(a, next));
    break;

  /* Target, index and value are three ordered evaluations. Elements are
   * reached through the shared elements pointer, so writing through the
   * copy on the stack updates the array the variable holds. */
  case AST_INDEX_ASSIGN:
    emit_expr(a, node->as.index_assignment.target, loc_scratch(a, next),
              next + 3);
    emit_expr(a, node->as.index_assignment.index, loc_scratch(a, next + 1),
              next + 3);
    emit_expr(a, node->as.index_assignment.value, loc_scratch(a, next + 2),
              next + 3);
    begin_call(a);
    arg_value(a, loc_scratch(a, next));
    arg_value(a, loc_scratch(a, next + 1));
    arg_value(a, loc_scratch(a, next + 2));
    call(a, "HDIndexSetX");
    break;

  case AST_BLOCK:
    for (int i = 0; i < node->as.block.statement_count; i++)
      emit_stmt(a, node->as.block.statements[i], next);
    break;

  case AST_IF: {
    HDAsmLabel other = new_label(a);
    HDAsmLabel join = new_label(a);
    emit_expr(a, node->as.if_statement.condition, loc_scratch(a, next),
              next + 1);
    emit_truthy(a, loc_scratch(a, next));
    jump_if(a, HD_ASM_JUMP_ZERO, other);
    emit_body(a, node->as.if_statement.then_branch, next);
    jump(a, join);
    place_label(a, other);
    emit_body(a, node->as.if_statement.else_branch, next);
    place_label(a, join);
    break;
  }

  case AST_WHILE: {
    HDAsmLabel top = new_label(a);
    HDAsmLabel done = new_label(a);
    HDAsmLabel outer_break = a->break_label;
    HDAsmLabel outer_continue = a->continue_label;
    place_label(a, top);
    emit_expr(a, node->as.while_statement.condition, loc_scratch(a, next),
              next + 1);
    emit_truthy(a, loc_scratch(a, next));
    jump_if(a, HD_ASM_JUMP_ZERO, done);
    /* Nothing runs between the body and the test, so continue is the back
     * edge itself. */
    a->break_label = done;
    a->continue_label = top;
    emit_body(a, node->as.while_statement.body, next);
    a->break_label = outer_break;
    a->continue_label = outer_continue;
    jump(a, top);
    place_label(a, done);
    break;
  }

  /* Init, then test, body, increment, in that order, because that is the
   * order the VM runs them in. */
  case AST_FOR: {
    HDAsmLabel top = new_label(a);
    HDAsmLabel done = new_label(a);
    emit_stmt(a, node->as.for_statement.initializer, next);
    place_label(a, top);
    if (node->as.for_statement.condition) {
      emit_expr(a, node->as.for_statement.condition, loc_scratch(a, next),
                next + 1);
      emit_truthy(a, loc_scratch(a, next));
      jump_if(a, HD_ASM_JUMP_ZERO, done);
    }
    HDAsmLabel outer_break = a->break_label;
    HDAsmLabel outer_continue = a->continue_label;
    HDAsmLabel next_turn = new_label(a);
    a->break_label = done;
    a->continue_label = next_turn;
    emit_body(a, node->as.for_statement.body, next);
    a->break_label = outer_break;
    a->continue_label = outer_continue;
    /* In front of the increment, not the test: a continue that skipped it
     * would leave the loop variable alone and spin. */
    place_label(a, next_turn);
    emit_stmt(a, node->as.for_statement.increment, next);
    jump(a, top);
    place_label(a, done);
    break;
  }

  /* The array is snapshotted once and its length re-read each turn, which is
   * what the VM's desugaring does: it stores the array in a temporary and
   * applies BC_ARRAY_LENGTH to that temporary every iteration. The counter
   * is a plain integer in the first eight bytes of a scratch slot. Both stay
   * live for the whole loop, which is why the body builds above them.
   *
   * Nothing may jump into this body from outside; the resolver rejects that,
   * which is what lets the counter be initialised once here. */
  case AST_FOREACH: {
    HDAsmOperand array = loc_scratch(a, next);
    HDAsmOperand counter = loc_scratch(a, next + 1);
    HDAsmOperand staging = loc_scratch(a, next + 2);
    HDAsmOperand boxed = loc_scratch(a, next + 3);
    HDAsmLabel top = new_label(a);
    HDAsmLabel done = new_label(a);

    emit_expr(a, node->as.foreach_statement.array_expression, array, next + 4);
    move(a, counter, HDAsmImm(0));

    place_label(a, top);
    begin_call(a);
    arg_result(a, staging);
    arg_value(a, array);
    call(a, "HDLengthX");
    move(a, HDAsmReg(WORK), counter);
    HDAsmEmit2(a->w, HD_ASM_CMP64, HDAsmReg(WORK),
               loc_frame(scratch_offset(a, next + 2) + HD_VALUE_I64));
    jump_if(a, HD_ASM_JUMP_GREATER_EQUAL, done);

    /* The element is bound before the index, in that order. */
    begin_call(a);
    arg_result(a, boxed);
    arg_load_i64(a, counter);
    call(a, "int_value");
    begin_call(a);
    arg_result(a, staging);
    arg_value(a, array);
    arg_value(a, boxed);
    call(a, "HDIndexX");
    emit_bind(a, symbol_for(a, node, HD_BINDING_FOREACH_VALUE),
              node->as.foreach_statement.variable_name,
              node->as.foreach_statement.variable_name_length, staging);

    if (node->as.foreach_statement.index_name != NULL) {
      begin_call(a);
      arg_result(a, staging);
      arg_load_i64(a, counter);
      call(a, "int_value");
      emit_bind(a, symbol_for(a, node, HD_BINDING_FOREACH_INDEX),
                node->as.foreach_statement.index_name,
                node->as.foreach_statement.index_name_length, staging);
    }

    HDAsmLabel outer_break = a->break_label;
    HDAsmLabel outer_continue = a->continue_label;
    HDAsmLabel next_turn = new_label(a);
    a->break_label = done;
    a->continue_label = next_turn;
    emit_body(a, node->as.foreach_statement.body, next + 4);
    a->break_label = outer_break;
    a->continue_label = outer_continue;

    /* The counter is what ends this loop, so continue lands in front of the
     * bump rather than on the test. */
    place_label(a, next_turn);
    HDAsmEmit1(a->w, HD_ASM_INC64, counter);
    jump(a, top);
    place_label(a, done);
    break;
  }

  case AST_FUNC_DECL:
    break;

  case AST_LABEL:
    place_label(a, (HDAsmLabel){HD_ASM_LABEL_GOTO,
                                HDResolutionLabelIndex(a->resolution, node)});
    break;

  /* The resolver has already refused either outside a loop, so a missing
   * target here would be a bug in this file rather than in the program. */
  case AST_BREAK:
  case AST_CONTINUE: {
    HDAsmLabel target =
        node->type == AST_BREAK ? a->break_label : a->continue_label;
    if (target.number < 0) {
      emit_error(a, "break or continue outside a loop.");
      break;
    }
    jump(a, target);
    break;
  }

  case AST_GOTO: {
    int label_index = HDResolutionGotoLabel(a->resolution, node);
    if (label_index < 0) {
      emit_error(a, "goto was not resolved to a label.");
      break;
    }
    jump(a, (HDAsmLabel){HD_ASM_LABEL_GOTO, label_index});
    break;
  }

  case AST_RETURN:
    emit_expr(a, node->as.return_statement.expression, loc_scratch(a, next),
              next + 1);
    /* The top level is C's main, which returns int. Matching emit_c.c, whose
     * translation of a top-level return is also not a HolyD value. */
    if (a->in_main)
      return_from_main(a);
    else
      return_value(a, loc_scratch(a, next));
    break;

  /* A bare string statement is HolyC's implicit print. */
  case AST_STRING:
    emit_expr(a, node, loc_scratch(a, next), next + 2);
    begin_call(a);
    arg_result(a, loc_scratch(a, next + 1));
    arg_i32(a, 1);
    arg_address(a, loc_scratch(a, next));
    arg_i32(a, 0);
    call(a, "HDPrintN");
    break;

  /* A bare name in statement position is a zero-argument call when it names
   * a function, and an ordinary discarded load otherwise. */
  case AST_VAR_REF:
    if (find_function(a, node->as.variable_ref.name,
                      node->as.variable_ref.name_length) >= 0) {
      ASTNode synthetic;
      synthetic.type = AST_CALL;
      synthetic.as.call.callee_name = node->as.variable_ref.name;
      synthetic.as.call.callee_name_length = node->as.variable_ref.name_length;
      synthetic.as.call.arguments = NULL;
      synthetic.as.call.argument_count = 0;
      emit_call(a, &synthetic, loc_scratch(a, next), next + 1);
    } else {
      emit_expr(a, node, loc_scratch(a, next), next + 1);
    }
    break;

  default:
    emit_expr(a, node, loc_scratch(a, next), next + 1);
    break;
  }
}

/* ---------------- Frames -------------------------------------------------- */

static int align_up(int value, int alignment) {
  int remainder = value % alignment;
  return remainder ? value + (alignment - remainder) : value;
}

/* Carves the frame and writes the prologue. Everything the body needs is
 * reserved here, so no instruction after this one moves RSP , which is what
 * lets outgoing arguments live at fixed offsets from it. */
static void open_frame(Asm *a, int slot_count, int scratch_count) {
  int offset = 0;
  offset -= 8;
  a->sret_off = offset;
  offset -= slot_count * HD_VALUE_SIZE;
  a->locals_base = offset;
  offset -= slot_count * 8;
  a->bound_base = offset;
  offset -= scratch_count * HD_VALUE_SIZE;
  a->scratch_base = offset;

  /* RSP is aligned once RBP is pushed, so a frame that is a whole number of
   * alignment units leaves it aligned at every call. */
  int variables = align_up(-offset, a->abi->stack_alignment);
  int arguments = align_up(a->outgoing_bytes, a->abi->stack_alignment);
  HDAsmEmit1(a->w, HD_ASM_PUSH64, HDAsmReg(HD_X64_RBP));
  move(a, HDAsmReg(HD_X64_RBP), HDAsmReg(HD_X64_RSP));
  HDAsmEmit2(a->w, HD_ASM_SUB64, HDAsmReg(HD_X64_RSP),
             HDAsmImm(variables + arguments));
}

/* Where the callee finds an argument the caller put on the stack: above the
 * return address and the saved RBP. */
static HDAsmOperand incoming(HDX64ArgPlace place) {
  return loc_frame(16 + place.stack_offset);
}

/* Copies one HDValue parameter out of wherever the caller left it. */
static void load_parameter(Asm *a, HDX64ArgPlace place, HDAsmOperand dest) {
  if (!place.by_reference) {
    copy_value(a, dest, incoming(place));
  } else if (place.kind == HD_X64_PLACE_REGISTER) {
    copy_from_pointer(a, place.reg, dest);
  } else {
    move(a, HDAsmReg(WORK), incoming(place));
    copy_from_pointer(a, WORK, dest);
  }
}

/* Every non-parameter slot starts unbound, which is what keeps a
 * declaration from taking effect before it runs. */
static void clear_bound_bits(Asm *a, int slot_count) {
  for (int slot = 0; slot < slot_count; slot++) {
    const HDSymbol *symbol =
        HDResolutionSlotSymbol(a->resolution, a->scope, slot);
    if (symbol && !has_bound_bit(symbol))
      continue;
    set_bound(a, loc_bound_local(a, slot), 0);
  }
}

static void emit_function(Asm *a, int index) {
  ASTNode *fn = a->functions[index];
  const HDResolvedFunction *scope = NULL;
  char symbol[64];
  int slot_count = 0;

  a->scope = HDResolutionFunctionIndex(a->resolution, fn);
  a->in_main = 0;
  if (a->scope >= 0) {
    scope = &a->resolution->functions[a->scope];
    slot_count = scope->frame_slot_count;
  }

  reserve_runtime_calls(a);
  /* At least one, because the implicit `return 0` stages its value in
   * scratch slot 0 even when the body needed none. */
  int scratch = max_int(1, scratch_for_stmt(a, fn->as.function_decl.body));

  function_symbol(a, index, symbol, sizeof(symbol));
  HDAsmEmitBlankLine(a->w);
  HDAsmPlaceSymbol(a->w, symbol);
  open_frame(a, slot_count, scratch);

  /* The hidden pointer to the caller's destination, kept for `return`. */
  HDX64ArgCursor params = HDX64ArgsBegin(a->abi);
  move(a, loc_frame(a->sret_off),
       HDAsmReg(HDX64ArgsHiddenReturn(&params).reg));

  clear_bound_bits(a, slot_count);

  /* Two parameters of the same name share a slot, so copying them in order
   * leaves the later one holding it, as repeated EnvDefine calls did in the
   * VM. */
  for (int i = 0; i < fn->as.function_decl.parameter_count; i++) {
    HDX64ArgPlace place = HDX64ArgsNext(&params, HD_X64_ARG_VALUE);
    int slot = scope && scope->parameter_slots ? scope->parameter_slots[i] : i;
    if (slot < 0 || slot >= slot_count)
      continue;
    load_parameter(a, place, loc_local(a, slot));
  }

  emit_body(a, fn->as.function_decl.body, 0);

  /* Falling off the end is the VM's implicit `return 0`. */
  begin_call(a);
  arg_result(a, loc_scratch(a, 0));
  arg_i64(a, 0);
  call(a, "int_value");
  return_value(a, loc_scratch(a, 0));
  a->scope = -1;
}

/* ---------------- Entry point --------------------------------------------- */

static int calls_name(ASTNode *node, const char *name, int len);

static int any_calls_name(ASTNode **nodes, int count, const char *name,
                          int len) {
  for (int i = 0; i < count; i++)
    if (calls_name(nodes[i], name, len))
      return 1;
  return 0;
}

/* Whether `node` contains a call to `name` anywhere. A bare mention of the
 * name in statement position counts, because that is a zero-argument call. */
static int calls_name(ASTNode *node, const char *name, int len) {
  if (!node)
    return 0;
  switch (node->type) {
  case AST_CALL:
    if (node->as.call.callee_name_length == len &&
        strncmp(node->as.call.callee_name, name, (size_t)len) == 0)
      return 1;
    return any_calls_name(node->as.call.arguments,
                          node->as.call.argument_count, name, len);
  case AST_ARRAY_LITERAL:
    return any_calls_name(node->as.array_literal.elements,
                          node->as.array_literal.element_count, name, len);
  case AST_VAR_REF:
    return node->as.variable_ref.name_length == len &&
           strncmp(node->as.variable_ref.name, name, (size_t)len) == 0;
  case AST_BINARY_OP:
    return calls_name(node->as.binary_op.left, name, len) ||
           calls_name(node->as.binary_op.right, name, len);
  case AST_UNARY_OP:
    return calls_name(node->as.unary_op.operand, name, len);
  case AST_CAST:
    return calls_name(node->as.cast.expression, name, len);
  case AST_TERNARY_OP:
    return calls_name(node->as.ternary_op.condition, name, len) ||
           calls_name(node->as.ternary_op.true_expr, name, len) ||
           calls_name(node->as.ternary_op.false_expr, name, len);
  case AST_INDEX:
    return calls_name(node->as.index_expr.target, name, len) ||
           calls_name(node->as.index_expr.index, name, len);
  case AST_ARRAY_LEN_EXPR:
    return calls_name(node->as.array_length_expr.target, name, len);
  case AST_VAR_DECL:
    return calls_name(node->as.variable_decl.initializer, name, len);
  case AST_ASSIGN:
    return calls_name(node->as.assignment.value, name, len);
  case AST_INDEX_ASSIGN:
    return calls_name(node->as.index_assignment.target, name, len) ||
           calls_name(node->as.index_assignment.index, name, len) ||
           calls_name(node->as.index_assignment.value, name, len);
  case AST_BLOCK:
    return any_calls_name(node->as.block.statements,
                          node->as.block.statement_count, name, len);
  case AST_IF:
    return calls_name(node->as.if_statement.condition, name, len) ||
           calls_name(node->as.if_statement.then_branch, name, len) ||
           calls_name(node->as.if_statement.else_branch, name, len);
  case AST_WHILE:
    return calls_name(node->as.while_statement.condition, name, len) ||
           calls_name(node->as.while_statement.body, name, len);
  case AST_FOR:
    return calls_name(node->as.for_statement.initializer, name, len) ||
           calls_name(node->as.for_statement.condition, name, len) ||
           calls_name(node->as.for_statement.increment, name, len) ||
           calls_name(node->as.for_statement.body, name, len);
  case AST_FOREACH:
    return calls_name(node->as.foreach_statement.array_expression, name, len) ||
           calls_name(node->as.foreach_statement.body, name, len);
  case AST_RETURN:
    return calls_name(node->as.return_statement.expression, name, len);
  default:
    return 0;
  }
}

int HDX64Generate(ASTNode *ast, const HDResolution *resolution,
                  enum HDTarget target, HDAsmWriter *writer) {
  Asm a;
  memset(&a, 0, sizeof(a));
  a.w = writer;
  a.target = target;
  a.abi = HDX64AbiForTarget(target);
  a.resolution = resolution;
  a.scope = -1;
  a.break_label.number = -1;
  a.continue_label.number = -1;

  if (!a.abi) {
    emit_error(&a, "target has no x64 calling convention.");
    return 0;
  }
  if (!HDX64IsCallerSaved(a.abi, WORK) ||
      !HDX64IsCallerSaved(a.abi, COPY_FROM) ||
      !HDX64IsCallerSaved(a.abi, COPY_TO)) {
    emit_error(&a, "a working register is callee-saved on this target.");
    return 0;
  }
  if (!ast || ast->type != AST_BLOCK) {
    emit_error(&a, "program root is not a block.");
    return 0;
  }

  /* Collect functions first: a call can name one declared further down. */
  a.functions = (ASTNode **)malloc(sizeof(ASTNode *) *
                                   (size_t)(ast->as.block.statement_count + 1));
  if (!a.functions) {
    emit_error(&a, "out of memory while collecting functions.");
    return 0;
  }
  for (int i = 0; i < ast->as.block.statement_count; i++) {
    ASTNode *stmt = ast->as.block.statements[i];
    if (stmt && stmt->type == AST_FUNC_DECL)
      a.functions[a.function_count++] = stmt;
  }

  /* The Environment is no longer where variables live. It holds the FFI
   * constants, and it is the last link in a name's fallback chain. Its size
   * comes from the header the runtime is built from, so the two cannot
   * disagree about it. */
  HDAsmEmitBlankLine(writer);
  HDAsmEmitSection(writer, HD_ASM_SECTION_BSS);
  HDAsmEmitAlign(writer, 8);
  HDAsmPlaceSymbol(writer, "hd_globals");
  HDAsmEmitReserve(writer, (int)sizeof(Environment));

  /* One object per global slot, plus the bit saying whether the declaration
   * that binds it has run. .bss is zeroed, so nothing starts bound. */
  for (int slot = 0; slot < resolution->global_slot_count; slot++) {
    char symbol[80];
    global_symbol(&a, slot, symbol, sizeof(symbol));
    HDAsmEmitAlign(writer, 8);
    HDAsmPlaceSymbol(writer, symbol);
    HDAsmEmitReserve(writer, HD_VALUE_SIZE);
    bound_symbol(&a, slot, symbol, sizeof(symbol));
    HDAsmEmitAlign(writer, 8);
    HDAsmPlaceSymbol(writer, symbol);
    HDAsmEmitReserve(writer, 8);
  }

  HDAsmEmitBlankLine(writer);
  HDAsmEmitSection(writer, HD_ASM_SECTION_TEXT);

  for (int i = 0; i < a.function_count; i++)
    emit_function(&a, i);

  /* The top level runs in C's main, exactly as the VM's main chunk does. */
  ASTNode top;
  top.type = AST_BLOCK;
  top.as.block.statements = NULL;
  top.as.block.statement_count = 0;
  {
    int count = 0;
    ASTNode **stmts = (ASTNode **)malloc(
        sizeof(ASTNode *) * (size_t)(ast->as.block.statement_count + 1));
    if (!stmts) {
      emit_error(&a, "out of memory while collecting top-level statements.");
      free(a.functions);
      return 0;
    }
    for (int i = 0; i < ast->as.block.statement_count; i++) {
      ASTNode *stmt = ast->as.block.statements[i];
      if (!stmt || stmt->type == AST_FUNC_DECL)
        continue;
      if (stmt->type == AST_BLOCK && stmt->as.block.statement_count == 0)
        continue;
      stmts[count++] = stmt;
    }
    top.as.block.statements = stmts;
    top.as.block.statement_count = count;
  }

  a.scope = -1;
  a.in_main = 1;
  reserve_runtime_calls(&a);
  /* At least one, for the discarded result of the entry-point call. */
  int scratch = max_int(1, scratch_for_stmt(&a, &top));

  HDAsmEmitBlankLine(writer);
  HDAsmEmitGlobal(writer, "main");
  HDAsmPlaceSymbol(writer, "main");
  open_frame(&a, 0, scratch);
  begin_call(&a);
  arg_address(&a, loc_environment());
  call(&a, "EnvInit");
  /* Before the program, so a script that assigns over EV_KEY_DOWN wins. */
  begin_call(&a);
  arg_address(&a, loc_environment());
  call(&a, "ffi_define_globals");

  for (int i = 0; i < top.as.block.statement_count; i++)
    emit_stmt(&a, top.as.block.statements[i], 0);

  /* Entry point, on the same terms as the VM: main then Main, only when it
   * takes no parameters and the top level has not already called it. */
  int entry = find_function(&a, "main", 4);
  if (entry < 0)
    entry = find_function(&a, "Main", 4);
  if (entry >= 0) {
    ASTNode *fn = a.functions[entry];
    int already = any_calls_name(top.as.block.statements,
                                 top.as.block.statement_count,
                                 fn->as.function_decl.name,
                                 fn->as.function_decl.name_length);
    if (fn->as.function_decl.parameter_count == 0 && !already) {
      char symbol[64];
      function_symbol(&a, entry, symbol, sizeof(symbol));
      begin_call(&a);
      arg_result(&a, loc_scratch(&a, 0));
      call(&a, symbol);
    }
  }

  return_from_main(&a);

  free(top.as.block.statements);
  free(a.functions);
  return !a.had_error;
}
