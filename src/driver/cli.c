#include "cli.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define ARRAY_COUNT(array) (sizeof(array) / sizeof((array)[0]))

/* The tables below are the only place an option is named. Parsing and --help
 * both read them, so a new option is a new row. */

typedef enum {
  OPTION_HELP,
  OPTION_TEST,
  OPTION_TARGET,
  OPTION_ASM_SYNTAX,
  OPTION_OUTPUT_PATH,
  OPTION_FLAG /* sets the int in HDOptions at `field` */
} OptionKind;

typedef struct {
  OptionKind kind;
  const char *name;
  const char *argument; /* shown in --help only */
  size_t field;
  const char *description;
} GeneralOption;

static const GeneralOption general_options[] = {
    {OPTION_HELP, "--help", "", 0, "Show this list and exit"},
    {OPTION_TEST, "--test", " [dir]", 0,
     "Run every .hd file under dir (default " HOLYD_DEFAULT_TEST_DIR "/)"},
    {OPTION_FLAG, "-tokens", "", offsetof(HDOptions, dump_tokens),
     "Print the token stream and exit"},
    {OPTION_FLAG, "-ast", "", offsetof(HDOptions, dump_ast),
     "Print the parsed AST and exit"},
    {OPTION_ASM_SYNTAX, "--asm-syntax", " <syntax>", 0,
     "Select assembly syntax (gnu, nasm)"},
    {OPTION_TARGET, "--target", "<target>", 0, "Select the compilation target"},
    {OPTION_FLAG, "--supported-targets", "",
     offsetof(HDOptions, supported_targets),
     "List supported compilation targets"},
    {OPTION_FLAG, "--dump-symbols", "", offsetof(HDOptions, dump_symbols),
     "Print resolved names and frame slots, then exit"},
    {OPTION_FLAG, "--dump-types", "", offsetof(HDOptions, dump_types),
     "Print inferred semantic types, then exit"},
    {OPTION_FLAG, "--interpret", "", offsetof(HDOptions, use_interpreter),
     "Walk the AST instead of running bytecode"},
    {OPTION_FLAG, "--dump-bytecode", "", offsetof(HDOptions, dump_bytecode),
     "Disassemble the program before running it"},
    {OPTION_OUTPUT_PATH, "-o", " <file>", 0,
     "Name the output file (default: beside the source)"},
};

typedef struct {
  HDOutputMode mode;
  const char *aliases[4]; /* unused entries are NULL */
  const char *description;
} HDOutputOption;

static const HDOutputOption output_options[] = {
    {HD_OUTPUT_ASM,
     {"--emit-asm", "-S"},
     "Generate x86-64 assembly (Win64 ABI)"},
    {HD_OUTPUT_C, {"--emit-c"}, "Generate C source"},
    {HD_OUTPUT_EXE,
     {"--emit-exe"},
     "Build an executable with the host toolchain (Windows host only)"},
    {HD_OUTPUT_PE,
     {"--emit-pe"},
     "Generate a PE executable directly, without a toolchain"},
    {HD_OUTPUT_RUN_PE,
     {"-run"},
     "Build and run a temporary direct PE (Windows host only)"},
};

/* Recognised so they can be refused with a reason, which is a different
 * message from an unknown option. docs/roadmap.md section 1 has the plans. */
typedef struct {
  const char *name;
  size_t prefix_length; /* match only this much of the name; 0 for all of it */
  const char *reason;
} PlannedOption;

static const PlannedOption planned_options[] = {
    {"-obj", 0, "it needs a native code backend"},
    {"-lib", 0, "it needs a native code backend"},
    {"-clibs", 0, "it needs a native code backend"},
    {"-D<var>", 2, "it needs a preprocessor"},
    {"-cfg", 0, "control flow graphs are not built yet"},
    {"-cfg-png", 0,
     "control flow graphs are not built yet, and these also need graphviz"},
    {"-cfg-svg", 0,
     "control flow graphs are not built yet, and these also need graphviz"},
};

static const GeneralOption *find_general_option(const char *arg) {
  for (size_t i = 0; i < ARRAY_COUNT(general_options); i++) {
    if (strcmp(arg, general_options[i].name) == 0)
      return &general_options[i];
  }
  return NULL;
}

static HDOutputMode parse_output_mode(const char *arg) {
  for (size_t i = 0; i < ARRAY_COUNT(output_options); i++) {
    const HDOutputOption *option = &output_options[i];
    for (size_t j = 0; j < ARRAY_COUNT(option->aliases) && option->aliases[j];
         j++) {
      if (strcmp(arg, option->aliases[j]) == 0)
        return option->mode;
    }
  }
  return HD_OUTPUT_INVALID;
}

static const PlannedOption *find_planned_option(const char *arg) {
  for (size_t i = 0; i < ARRAY_COUNT(planned_options); i++) {
    const PlannedOption *option = &planned_options[i];
    int matches = option->prefix_length
                      ? strncmp(arg, option->name, option->prefix_length) == 0
                      : strcmp(arg, option->name) == 0;
    if (matches)
      return option;
  }
  return NULL;
}

static void print_usage(void) {
  printf("Usage: holyd [options] <source.hd>\n");
  printf("       holyd --test [dir]\n");

  printf("\nOptions:\n");
  for (size_t i = 0; i < ARRAY_COUNT(general_options); i++) {
    const GeneralOption *option = &general_options[i];
    int width = printf("  %s%s", option->name, option->argument);
    printf("%*s %s\n", 18 - width, "", option->description);
  }

  printf("\nOutput modes (at most one; the default is to run the program):\n");
  for (size_t i = 0; i < ARRAY_COUNT(output_options); i++) {
    const HDOutputOption *option = &output_options[i];
    int width = printf("  %s", option->aliases[0]);
    for (size_t j = 1; j < ARRAY_COUNT(option->aliases) && option->aliases[j];
         j++)
      width += printf(", %s", option->aliases[j]);
    printf("%*s %s\n", 18 - width, "", option->description);
  }

  printf("\nNot implemented yet:\n");
  for (size_t i = 0; i < ARRAY_COUNT(planned_options); i++)
    printf("  %-16s %s\n", planned_options[i].name, planned_options[i].reason);
}

static int has_hd_extension(const char *filename) {
  const char *ext = strrchr(filename, '.');
  return ext && strcmp(ext, ".hd") == 0;
}

HDCliResult HDParseOptions(int argc, char **argv, HDOptions *options) {
  int run_tests = 0;
  int conflicting_modes = 0;

  memset(options, 0, sizeof(*options));

  if (argc < 2) {
    print_usage();
    return HD_CLI_EXIT_ERROR;
  }

  for (int i = 1; i < argc; i++) {
    const char *arg = argv[i];

    const GeneralOption *option = find_general_option(arg);
    if (option != NULL) {
      switch (option->kind) {
      case OPTION_HELP:
        print_usage();
        return HD_CLI_EXIT_OK;
      case OPTION_TEST:
        run_tests = 1;
        break;
      case OPTION_TARGET:
        if (i + 1 >= argc) {
          fprintf(stderr, "error: --target requires a target\n");
          return HD_CLI_EXIT_ERROR;
        }
        options->target = HDParseTarget(argv[++i]);
        if (options->target == HD_TARGET_INVALID) {
          fprintf(stderr, "error: unknown target '%s'\n", argv[i]);
          return HD_CLI_EXIT_ERROR;
        }
        break;
      case OPTION_ASM_SYNTAX:
        if (i + 1 >= argc) {
          fprintf(stderr, "error: --asm-syntax requires a syntax\n");
          return HD_CLI_EXIT_ERROR;
        }

        const char *syntax = argv[++i];

        if (strcmp(syntax, "gnu") == 0) {
          options->asm_syntax = HD_ASM_SYNTAX_GNU;
        } else if (strcmp(syntax, "nasm") == 0) {
          options->asm_syntax = HD_ASM_SYNTAX_NASM;
        } else {
          fprintf(stderr, "error: unknown assembly syntax '%s'\n", syntax);
          return HD_CLI_EXIT_ERROR;
        }

        break;
      case OPTION_OUTPUT_PATH:
        if (i + 1 >= argc) {
          printf("holyd: %s needs a file name\n", arg);
          return HD_CLI_EXIT_ERROR;
        }
        options->output_path = argv[++i];
        break;
      case OPTION_FLAG:
        *(int *)((char *)options + option->field) = 1;
        break;
      }
      continue;
    }

    HDOutputMode mode = parse_output_mode(arg);
    if (mode != HD_OUTPUT_INVALID) {
      /* Aliases of one mode, or a repeat of it, do not conflict. */
      if (options->output_mode != HD_OUTPUT_NONE &&
          options->output_mode != mode)
        conflicting_modes = 1;
      options->output_mode = mode;
      continue;
    }

    // Anything else starting with '-' is a flag we do not run. Saying so beats
    // quietly taking an unknown flag as the source path.
    if (arg[0] == '-') {
      const PlannedOption *planned = find_planned_option(arg);
      if (planned != NULL) {
        printf("holyd: '%s' is not implemented: %s\n", arg, planned->reason);
      } else {
        printf("holyd: unknown option '%s'\n", arg);
      }
      printf("Run 'holyd --help' for the full list.\n");
      return HD_CLI_EXIT_ERROR;
    }

    if (options->source_path != NULL) {
      printf("holyd: one source file at a time (already have '%s')\n",
             options->source_path);
      return HD_CLI_EXIT_ERROR;
    }
    options->source_path = arg;
  }

  if (options->supported_targets) {
    HDPrintSupportedTargets();
    return HD_CLI_EXIT_OK;
  }

  if (run_tests) {
    /* A path given alongside --test names the directory to scan rather than
     * a script to run. */
    options->test_directory = options->source_path != NULL
                                  ? options->source_path
                                  : HOLYD_DEFAULT_TEST_DIR;
    options->source_path = NULL;
    return HD_CLI_PROCEED;
  }

  if (conflicting_modes) {
    printf("holyd: choose only one output mode.\n");
    return HD_CLI_EXIT_ERROR;
  }
  if (options->output_mode == HD_OUTPUT_RUN_PE &&
      options->output_path != NULL) {
    printf("holyd: -run owns a temporary executable and does not accept -o.\n");
    return HD_CLI_EXIT_ERROR;
  }

  if (options->source_path == NULL) {
    print_usage();
    return HD_CLI_EXIT_ERROR;
  }
  if (!has_hd_extension(options->source_path)) {
    printf("Error: File '%s' must have .hd extension\n", options->source_path);
    return HD_CLI_EXIT_ERROR;
  }
  return HD_CLI_PROCEED;
}
