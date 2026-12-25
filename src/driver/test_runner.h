#ifndef HOLYD_TEST_RUNNER_H
#define HOLYD_TEST_RUNNER_H

/* Runs every .hd file in `directory` on the bytecode VM and prints a summary.
 * The directory is a parameter because the tree the scripts ship in differs
 * per host: holyd/tests on the TOS image, tests/ in the standalone
 * repository. Returns 0 if all of them passed, otherwise 1. */
int HDRunTests(const char *directory);

#endif
