#include "target.h"
#include <stdio.h>

typedef struct {
  const char *name;
  bool supported;
} HDTargetOption;

static const HDTargetOption target_options[HD_TARGET_COUNT] = {
    [HD_TARGET_WINDOWS_X64] = {"windows-x64", true},
    [HD_TARGET_LINUX_X64] = {"linux-x64", false},
    [HD_TARGET_GAIA_X64] = {"gaia-x64", false},

    // Fuck x86
    [HD_TARGET_WINDOWS_X86] = {"windows-x86", false},
    [HD_TARGET_LINUX_X86] = {"linux-x86", false},
    [HD_TARGET_GAIA_X86] = {"gaia-x86", false},
};

bool HDIsTargetSupported(enum HDTarget target) {
  if (target <= HD_TARGET_INVALID || target >= HD_TARGET_COUNT)
    return false;

  return target_options[target].supported;
}

const char *HDGetTargetName(enum HDTarget target) {
  if (target <= HD_TARGET_INVALID || target >= HD_TARGET_COUNT)
    return NULL;

  return target_options[target].name;
}

enum HDTarget HDParseTarget(const char *name) {
  if (!name)
    return HD_TARGET_INVALID;

  for (int i = HD_TARGET_INVALID + 1; i < HD_TARGET_COUNT; ++i) {
    if (target_options[i].name && strcmp(target_options[i].name, name) == 0)
      return (enum HDTarget)i;
  }

  return HD_TARGET_INVALID;
}

void HDPrintSupportedTargets(void) {
  printf("Supported targets:\n");

  for (int i = HD_TARGET_INVALID + 1; i < HD_TARGET_COUNT; ++i) {
    enum HDTarget target = (enum HDTarget)i;

    if (HDIsTargetSupported(target))
      printf("  %s\n", HDGetTargetName(target));
  }
}
