#include "abi.h"
#include "../../../runtime/eval.h" /* HDValue */
#include <stddef.h>

/* Both descriptions rely on this. A smaller struct could travel in registers
 * under System V, and would need its fields classified. */
_Static_assert(sizeof(HDValue) > 16, "HDValue must be passed in memory");
_Static_assert(sizeof(HDValue) % 8 == 0 && _Alignof(HDValue) <= 8,
               "HDValue must fill whole stack slots without padding");

#define REG_BIT(reg) (1u << (reg))

static const HDX64Abi win64_abi = {
    .name = "Win64",
    .integer_args = {HD_X64_RCX, HD_X64_RDX, HD_X64_R8, HD_X64_R9},
    .integer_arg_count = 4,
    .float_arg_count = 4,
    .positional_args = true,
    .value_passing = HD_X64_VALUE_BY_REFERENCE,
    .shadow_space = 32,
    .stack_alignment = 16,
    .callee_saved = REG_BIT(HD_X64_RBX) | REG_BIT(HD_X64_RBP) |
                    REG_BIT(HD_X64_RSI) | REG_BIT(HD_X64_RDI) |
                    REG_BIT(HD_X64_R12) | REG_BIT(HD_X64_R13) |
                    REG_BIT(HD_X64_R14) | REG_BIT(HD_X64_R15),
};

static const HDX64Abi system_v_abi = {
    .name = "System V",
    .integer_args = {HD_X64_RDI, HD_X64_RSI, HD_X64_RDX, HD_X64_RCX, HD_X64_R8,
                     HD_X64_R9},
    .integer_arg_count = 6,
    .float_arg_count = 8,
    .positional_args = false,
    .value_passing = HD_X64_VALUE_ON_STACK,
    .shadow_space = 0,
    .stack_alignment = 16,
    .callee_saved = REG_BIT(HD_X64_RBX) | REG_BIT(HD_X64_RBP) |
                    REG_BIT(HD_X64_R12) | REG_BIT(HD_X64_R13) |
                    REG_BIT(HD_X64_R14) | REG_BIT(HD_X64_R15),
};

/* gaia-x64 is left out until its convention is written down. Guessing System
 * V here would look like a decision somebody had made. */
static const HDX64Abi *const target_abis[HD_TARGET_COUNT] = {
    [HD_TARGET_WINDOWS_X64] = &win64_abi,
    [HD_TARGET_LINUX_X64] = &system_v_abi,
};

const HDX64Abi *HDX64AbiForTarget(enum HDTarget target) {
  if (target <= HD_TARGET_INVALID || target >= HD_TARGET_COUNT)
    return NULL;
  return target_abis[target];
}

bool HDX64IsCallerSaved(const HDX64Abi *abi, HDX64Reg reg) {
  return reg != HD_X64_RSP && !(abi->callee_saved & REG_BIT(reg));
}

HDX64ArgCursor HDX64ArgsBegin(const HDX64Abi *abi) {
  return (HDX64ArgCursor){.abi = abi, .stack_bytes = abi->shadow_space};
}

static HDX64ArgPlace take_stack(HDX64ArgCursor *cursor, int size) {
  HDX64ArgPlace place = {.kind = HD_X64_PLACE_STACK,
                         .stack_offset = cursor->stack_bytes};
  cursor->stack_bytes += size;
  return place;
}

HDX64ArgPlace HDX64ArgsNext(HDX64ArgCursor *cursor, HDX64ArgClass arg_class) {
  const HDX64Abi *abi = cursor->abi;
  bool by_reference = false;

  if (arg_class == HD_X64_ARG_VALUE) {
    if (abi->value_passing == HD_X64_VALUE_ON_STACK)
      return take_stack(cursor, (int)sizeof(HDValue));
    by_reference = true;
  }

  bool is_float = arg_class == HD_X64_ARG_FLOAT;
  int index = is_float ? cursor->floats_used : cursor->integers_used;
  int available = is_float ? abi->float_arg_count : abi->integer_arg_count;

  if (is_float || abi->positional_args)
    cursor->floats_used++;
  if (!is_float || abi->positional_args)
    cursor->integers_used++;

  HDX64ArgPlace place;
  if (index >= available)
    place = take_stack(cursor, 8);
  else if (is_float)
    place = (HDX64ArgPlace){.kind = HD_X64_PLACE_XMM, .xmm = index};
  else
    place = (HDX64ArgPlace){.kind = HD_X64_PLACE_REGISTER,
                            .reg = abi->integer_args[index]};
  place.by_reference = by_reference;
  return place;
}

HDX64ArgPlace HDX64ArgsHiddenReturn(HDX64ArgCursor *cursor) {
  return HDX64ArgsNext(cursor, HD_X64_ARG_INTEGER);
}
