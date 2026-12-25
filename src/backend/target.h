#ifndef HOLYD_TARGET_H
#define HOLYD_TARGET_H

#include <stdbool.h>
#include <string.h>

enum HDTarget {
  HD_TARGET_INVALID = 0,

  HD_TARGET_WINDOWS_X64,
  HD_TARGET_LINUX_X64,
  HD_TARGET_GAIA_X64,

  // Fuck x86
  HD_TARGET_WINDOWS_X86,
  HD_TARGET_LINUX_X86,
  HD_TARGET_GAIA_X86,

  HD_TARGET_COUNT
};

bool HDIsTargetSupported(enum HDTarget target);
const char *HDGetTargetName(enum HDTarget target);
enum HDTarget HDParseTarget(const char *name);

void HDPrintSupportedTargets(void);

#endif // HOLYD_TARGET_H
