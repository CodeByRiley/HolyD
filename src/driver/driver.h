#ifndef HOLYD_DRIVER_H
#define HOLYD_DRIVER_H

#include "cli.h"

/* Carries out one invocation: source through the frontend and semantic
 * passes, then to whichever backend or execution path `options` selects.
 * Returns the process exit status. */
int HDDriverRun(const HDOptions *options);

/* Reads a whole file as a NUL-terminated string. Returns NULL if it cannot
 * be read. The caller frees it. */
char *HDReadSourceFile(const char *filename);

#endif
