#ifndef HOLYD_X64_ABI_H
#define HOLYD_X64_ABI_H

#include "../../target.h"
#include "registers.h"
#include <stdbool.h>

/* What a calling convention decides, as data. Nothing here writes code: the
 * code generator asks where an argument goes and does the moving itself.
 *
 * Win64 and System V agree on part of what this backend needs, and that part
 * is not described per ABI:
 *
 *   - An HDValue is too large for registers, so a function returning one is
 *     given a hidden pointer to the result as its first integer argument, and
 *     hands that pointer back in RAX.
 *   - Integers and pointers return in RAX.
 *   - RBP is callee-saved and the stack grows down in eight-byte slots.
 *
 * They do not agree on how an HDValue is passed. Win64 passes the address of
 * a copy, which takes an ordinary integer argument position. System V puts
 * all 56 bytes in the stack argument area and uses no register. */
typedef enum {
  HD_X64_VALUE_BY_REFERENCE,
  HD_X64_VALUE_ON_STACK
} HDX64ValuePassing;

typedef struct {
  const char *name;

  HDX64Reg integer_args[6];
  int integer_arg_count;
  int float_arg_count; /* always XMM0 upwards */
  /* Win64 numbers registers by argument position, so an argument of either
   * class uses up that position in both. System V counts each class alone. */
  bool positional_args;

  HDX64ValuePassing value_passing;

  int shadow_space; /* bytes the caller reserves below its stack arguments */
  int stack_alignment; /* of RSP at each call instruction */

  /* Bit n is HDX64Reg n. Everything else but RSP is caller-saved. */
  unsigned callee_saved;
} HDX64Abi;

/* NULL for a target with no x64 calling convention described here. A
 * description does not make a target supported; HDIsTargetSupported does. */
const HDX64Abi *HDX64AbiForTarget(enum HDTarget target);

/* Whether a function may overwrite `reg` without restoring it. */
bool HDX64IsCallerSaved(const HDX64Abi *abi, HDX64Reg reg);

/* ---- Argument placement ---- */

typedef enum {
  HD_X64_ARG_INTEGER, /* integers, and pointers including `HDValue *` */
  HD_X64_ARG_FLOAT,
  HD_X64_ARG_VALUE /* an HDValue parameter, passed by value in C terms */
} HDX64ArgClass;

typedef enum {
  HD_X64_PLACE_REGISTER,
  HD_X64_PLACE_XMM,
  HD_X64_PLACE_STACK
} HDX64PlaceKind;

typedef struct {
  HDX64PlaceKind kind;
  HDX64Reg reg; /* HD_X64_PLACE_REGISTER */
  int xmm;      /* HD_X64_PLACE_XMM */
  /* HD_X64_PLACE_STACK: bytes above RSP at the call instruction. The callee
   * finds it past the return address and whatever it has pushed since. */
  int stack_offset;
  /* The place holds the address of an HDValue rather than its bytes. */
  bool by_reference;
} HDX64ArgPlace;

/* Walks one signature from left to right. A caller and a callee that ask for
 * the same classes in the same order get the same places. */
typedef struct {
  const HDX64Abi *abi;
  int integers_used;
  int floats_used;
  int stack_bytes; /* outgoing area needed so far, shadow space included */
} HDX64ArgCursor;

HDX64ArgCursor HDX64ArgsBegin(const HDX64Abi *abi);
HDX64ArgPlace HDX64ArgsNext(HDX64ArgCursor *cursor, HDX64ArgClass arg_class);

/* The hidden result pointer. Must be taken before any declared argument. */
HDX64ArgPlace HDX64ArgsHiddenReturn(HDX64ArgCursor *cursor);

#endif
