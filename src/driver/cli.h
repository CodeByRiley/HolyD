#ifndef HOLYD_CLI_H
#define HOLYD_CLI_H

/* Where --test looks when it is not told. The TOS image keeps the scripts
 * under holyd/tests; the standalone repository has them at tests/. */
#include "backend/x64/assembly/asm_writer.h"
#ifndef HOLYD_DEFAULT_TEST_DIR
#define HOLYD_DEFAULT_TEST_DIR "holyd/tests"
#endif

#include "../backend/target.h"

/* What the program is turned into. At most one per invocation. The option
 * names that select each one are in cli.c's output_options table. */
typedef enum {
  HD_OUTPUT_INVALID = -1, /* a failed lookup; never stored in HDOptions */
  HD_OUTPUT_NONE = 0,     /* execute it here, on the VM or the AST walker */
  HD_OUTPUT_C,
  HD_OUTPUT_ASM,
  HD_OUTPUT_EXE,          /* assembly, through the host toolchain */
  HD_OUTPUT_PE,           /* written directly */
  HD_OUTPUT_RUN_PE        /* a temporary direct PE, run and then removed */
} HDOutputMode;

/* Everything the command line decides. Strings point into argv. */
typedef struct {
  const char *source_path;
  const char *output_path;    /* NULL: derive it from source_path */
  const char *test_directory; /* non-NULL selects --test; no source is read */
  HDOutputMode output_mode;

  /* Each of these prints one stage and stops there. If several are given,
   * the earliest stage wins. */
  int dump_tokens;
  int dump_ast;
  int dump_symbols;
  int dump_types;

  /* Target Options */
  int supported_targets;
  enum HDTarget target;

  HDAsmSyntax asm_syntax;

  /* These only apply to HD_OUTPUT_NONE. */
  int use_interpreter;
  int dump_bytecode;
} HDOptions;

typedef enum {
  HD_CLI_PROCEED,   /* options are valid; hand them to the driver */
  HD_CLI_EXIT_OK,   /* fully answered already, as --help is */
  HD_CLI_EXIT_ERROR /* rejected, with the reason printed */
} HDCliResult;

HDCliResult HDParseOptions(int argc, char **argv, HDOptions *options);

#endif
