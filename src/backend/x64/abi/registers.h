#ifndef HOLYD_X64_REGISTERS_H
#define HOLYD_X64_REGISTERS_H

/* General-purpose registers, numbered as the hardware encodes them so an
 * instruction encoder can use the values directly. */
typedef enum {
  HD_X64_RAX = 0,
  HD_X64_RCX,
  HD_X64_RDX,
  HD_X64_RBX,
  HD_X64_RSP,
  HD_X64_RBP,
  HD_X64_RSI,
  HD_X64_RDI,
  HD_X64_R8,
  HD_X64_R9,
  HD_X64_R10,
  HD_X64_R11,
  HD_X64_R12,
  HD_X64_R13,
  HD_X64_R14,
  HD_X64_R15,

  HD_X64_REG_COUNT
} HDX64Reg;

#endif
