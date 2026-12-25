#include "driver.h"

#include "../backend/c/emit_c.h"
#include "../backend/pe/emit_pe.h"
#include "../backend/x64/assembly/emit_asm.h"
#include "../frontend/parser/parser.h"
#include "../runtime/eval.h"
#include "../runtime/ffi/ffi.h"
#include "../runtime/vm/compiler.h"
#include "../semantic/resolve.h"
#include "../semantic/typecheck.h"
#include "test_runner.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#endif

/* What the frontend and semantic passes produce and every backend reads. The
 * AST points into `source`, so the source outlives them all. */
typedef struct {
  const char *source_path;
  enum HDTarget target; /* never HD_TARGET_INVALID */
  char *source;
  ASTNode *program;
  HDResolution resolution;
  HDAsmSyntax asm_syntax;
  HDTypeCheck types;
} Compilation;

/* ---- Files ---- */

char *HDReadSourceFile(const char *filename) {
  FILE *file = fopen(filename, "rb");
  if (file == NULL) {
    return NULL;
  }

  fseek(file, 0, SEEK_END);
  long size = ftell(file);
  fseek(file, 0, SEEK_SET);

  if (size < 0) {
    fclose(file);
    return NULL;
  }

  char *content = malloc(size + 1);
  if (content == NULL) {
    fclose(file);
    return NULL;
  }

  size_t bytes_read = fread(content, 1, size, file);
  content[bytes_read] = '\0'; // Null-terminate at actual read position

  fclose(file);
  return content;
}

static int file_exists(const char *path) {
  FILE *file = fopen(path, "rb");
  if (file == NULL)
    return 0;
  fclose(file);
  return 1;
}

/* The first `length` bytes of `path` followed by `suffix`. The caller frees
 * it. */
static char *path_with_suffix(const char *path, size_t length,
                              const char *suffix) {
  size_t suffix_size = strlen(suffix) + 1;
  char *result = malloc(length + suffix_size);
  if (!result)
    return NULL;
  memcpy(result, path, length);
  memcpy(result + length, suffix, suffix_size);
  return result;
}

static const char *output_extension(HDOutputMode mode) {
  switch (mode) {
  case HD_OUTPUT_C:
    return ".c";
  case HD_OUTPUT_ASM:
    return ".s";
  case HD_OUTPUT_EXE:
  case HD_OUTPUT_PE:
  case HD_OUTPUT_RUN_PE:
    return ".exe";
  case HD_OUTPUT_INVALID:
  case HD_OUTPUT_NONE:
    break;
  }
  return "";
}

/* ---- Host toolchain ---- */

/* The native emitter already handles instruction selection and the Win64
 * calling convention. This final host-toolchain step stays here because
 * assembling and linking are host concerns, not AST emission. _spawnvp uses
 * an argv array, so paths containing spaces cannot become compiler options. */
static int assemble_and_link(const char *assembly_path, const char *output_path) {
#ifdef _WIN32
  const char *compiler = getenv("HOLYD_CC");
  if (compiler == NULL || compiler[0] == '\0')
    compiler = "cc";

  /* Keep in step with RUNTIME_SRCS in the Makefile and tools/difftest.sh. */
  const char *arguments[] = {
      compiler,
      "-std=gnu11", "-O2", "-I", "src", assembly_path,
      "src/runtime/runtime.c", "src/runtime/eval.c",
      "src/runtime/ffi/ffi.c", "src/runtime/ffi/ffi_win32.c",
      "src/platform/standalone/gfx.c", "src/platform/standalone/bmp.c",
      "-o", output_path, "-lgdi32", "-luser32", "-lws2_32", NULL};
  intptr_t status = _spawnvp(_P_WAIT, compiler, arguments);
  if (status == -1) {
    printf("holyd: could not start '%s' (set HOLYD_CC to choose a C toolchain).\n",
           compiler);
    return 0;
  }
  if (status != 0) {
    printf("holyd: assembler/linker failed while creating '%s'.\n", output_path);
    return 0;
  }
  return 1;
#else
  (void)assembly_path;
  (void)output_path;
  printf("holyd: --emit-exe is currently implemented for the Windows host build.\n");
  return 0;
#endif
}

/* ---- Backends. Each returns 0 on failure, having printed why. ---- */

/* Assembles through a temporary beside the output. Refusing to reuse an
 * existing file means cleanup can only remove one this invocation created. */
static int build_executable(Compilation *c, const char *output_path) {
  char *assembly_path =
      path_with_suffix(output_path, strlen(output_path), ".holyd.tmp.s");
  if (assembly_path == NULL) {
    printf("Error: out of memory choosing a temporary assembly name.\n");
    return 0;
  }

  if (file_exists(assembly_path)) {
    printf("Error: temporary assembly path '%s' already exists; refusing to replace it.\n",
           assembly_path);
    free(assembly_path);
    return 0;
  }

  FILE *assembly = fopen(assembly_path, "wb");
  if (assembly == NULL) {
    printf("Error: could not open '%s' for writing\n", assembly_path);
    free(assembly_path);
    return 0;
  }

  int emitted =
      HDEmitAsmForTarget(c->program, &c->resolution, c->target,
                         HD_ASM_SYNTAX_GNU, assembly, c->source_path);
  fclose(assembly);
  int linked = emitted && assemble_and_link(assembly_path, output_path);
  remove(assembly_path);
  free(assembly_path);
  return linked;
}

/* The backends that write their output file directly. */
static int emit_file(Compilation *c, HDOutputMode mode, const char *output_path) {
  FILE *out = fopen(output_path, "wb");
  if (out == NULL) {
    printf("Error: could not open '%s' for writing\n", output_path);
    return 0;
  }

  int ok = 0;
  switch (mode) {
  case HD_OUTPUT_C:
    ok = HDEmitC(c->program, &c->resolution, &c->types, out, c->source_path);
    break;
  case HD_OUTPUT_ASM:
    ok = HDEmitAsmForTarget(c->program, &c->resolution, c->target,
    												c->asm_syntax, out, c->source_path);
    break;
  case HD_OUTPUT_PE:
    ok = HDEmitPE(c->program, out, c->source_path);
    break;
  case HD_OUTPUT_INVALID:
  case HD_OUTPUT_NONE:
  case HD_OUTPUT_EXE:
  case HD_OUTPUT_RUN_PE:
    break; /* not single-file emitters; see run_pipeline */
  }
  fclose(out);
  return ok;
}

/* Without -o the output is the source with its extension swapped, so
 * `holyd --emit-c samples/gui.hd` lands at samples/gui.c. */
static int write_output(Compilation *c, const HDOptions *options) {
  char *derived = NULL;
  const char *output_path = options->output_path;
  if (output_path == NULL) {
    derived = path_with_suffix(c->source_path,
                               strlen(c->source_path) - strlen(".hd"),
                               output_extension(options->output_mode));
    if (derived == NULL) {
      printf("Error: out of memory choosing an output name.\n");
      return 0;
    }
    output_path = derived;
  }

  int ok = options->output_mode == HD_OUTPUT_EXE
               ? build_executable(c, output_path)
               : emit_file(c, options->output_mode, output_path);
  if (ok)
    printf("holyd: wrote %s\n", output_path);
  free(derived);
  return ok;
}

/* -run owns its executable and deletes it after the child exits. Refusing an
 * existing path keeps cleanup confined to an artifact this invocation made.
 * On success `*exit_code` is the child's. */
static int run_direct_pe(Compilation *c, int *exit_code) {
#ifdef _WIN32
  char *executable_path = path_with_suffix(
      c->source_path, strlen(c->source_path), ".holyd-run.exe");
  if (executable_path == NULL) {
    printf("Error: out of memory choosing a temporary executable name.\n");
    return 0;
  }

  if (file_exists(executable_path)) {
    printf("Error: run executable path '%s' already exists; refusing to replace it.\n",
           executable_path);
    free(executable_path);
    return 0;
  }

  if (!emit_file(c, HD_OUTPUT_PE, executable_path)) {
    remove(executable_path);
    free(executable_path);
    return 0;
  }

  const char *arguments[] = {executable_path, NULL};
  intptr_t status = _spawnv(_P_WAIT, executable_path, arguments);
  remove(executable_path);
  if (status == -1)
    printf("holyd: could not start direct executable '%s'.\n", executable_path);
  else
    *exit_code = (int)status;
  free(executable_path);
  return status != -1;
#else
  (void)c;
  (void)exit_code;
  printf("holyd: -run is currently implemented for the Windows direct-PE backend.\n");
  return 0;
#endif
}

/* ---- Execution in this process ---- */

static void run_interpreter(Compilation *c) {
  /* The AST walker has no FFI, so the Win* calls are unavailable here.
   * The constants are still defined so a script that names one gets an
   * "unknown function" on the call rather than an undefined variable
   * several lines earlier. */
  Environment env;
  EnvInit(&env);
  ffi_define_globals(&env);
  EvalNode(c->program, &env);
}

static int run_bytecode(Compilation *c, int dump_bytecode) {
  HDProgram bytecode;
  HDProgramInit(&bytecode);
  if (!HDCompileProgram(c->program, &c->resolution, &bytecode))
    return 0;
  if (dump_bytecode)
    HDDumpProgram(&bytecode);
  return HDRunProgram(&bytecode);
}

/* ---- Pipeline ---- */

/* Classes are presently lowered by the C backend. Keep the bytecode,
 * interpreter, assembly and tiny direct-PE backends from treating a class as
 * an invisible no-op while those backends gain object support. */
static int program_has_classes(const ASTNode *program) {
  if (!program || program->type != AST_BLOCK)
    return 0;
  for (int i = 0; i < program->as.block.statement_count; i++) {
    const ASTNode *statement = program->as.block.statements[i];
    if (statement && statement->type == AST_CLASS_DECL)
      return 1;
  }
  return 0;
}

// Runs the lexer alone, so this still works on a file the parser rejects.
static void dump_tokens(const char *source) {
  Lexer lexer;
  LexerInit(&lexer, source);

  for (;;) {
    Token token = LexerNextToken(&lexer);

    // A newline token would otherwise break the one-token-per-line layout,
    // and EOF has no text to show at all.
    if (token.type == TOKEN_NEWLINE) {
      printf("%4zu:%-3zu %-16s '\\n'\n", token.span.start_line,
             token.span.start_column, TokenTypeToString(token.type));
    } else if (token.type == TOKEN_EOF) {
      printf("%4zu:%-3zu %-16s\n", token.span.start_line,
             token.span.start_column, TokenTypeToString(token.type));
      break;
    } else {
      printf("%4zu:%-3zu %-16s '%.*s'\n", token.span.start_line,
             token.span.start_column, TokenTypeToString(token.type),
             (int)token.length, token.start);
    }
  }
}

/* Whether `mode` produces code for one particular target. Generated C is
 * portable and the VM runs here, so neither depends on the choice. */
static int is_native_output(HDOutputMode mode) {
  switch (mode) {
  case HD_OUTPUT_ASM:
  case HD_OUTPUT_EXE:
  case HD_OUTPUT_PE:
  case HD_OUTPUT_RUN_PE:
    return 1;
  case HD_OUTPUT_INVALID:
  case HD_OUTPUT_NONE:
  case HD_OUTPUT_C:
    break;
  }
  return 0;
}

/* Takes c->source through every stage `options` asks for. Returns the process
 * exit status; compile_file releases whatever was built on the way. */
static int run_pipeline(Compilation *c, const HDOptions *options) {
  if (options->dump_tokens) {
    dump_tokens(c->source);
    return 0;
  }

  Parser parser;
  ParserInit(&parser, c->source);
  c->program = ParseProgram(&parser);
  if (c->program == NULL) {
    printf("Error: Failed to parse file.\n");
    return 1;
  }
  if (options->dump_ast) {
    ASTPrint(c->program, 0);
    return 0;
  }

  if (!HDResolveProgram(c->program, &c->resolution))
    return 1;
  if (options->dump_symbols) {
    HDResolutionPrint(&c->resolution);
    return 0;
  }

  if (!HDTypeCheckProgram(c->program, &c->resolution, &c->types))
    return 1;
  if (program_has_classes(c->program) && options->output_mode != HD_OUTPUT_C) {
    printf("Error: classes currently execute through --emit-c only.\n");
    return 1;
  }
  if (options->dump_types) {
    HDTypeCheckPrint(&c->types, &c->resolution, c->program);
    return 0;
  }

  /* Checked before any output file is opened, so a refusal cannot truncate
   * one that is already there. */
  if (is_native_output(options->output_mode) &&
      !HDIsTargetSupported(c->target)) {
    printf("Error: target '%s' is not supported yet.\n",
           HDGetTargetName(c->target));
    return 1;
  }

  switch (options->output_mode) {
  case HD_OUTPUT_C:
  case HD_OUTPUT_ASM:
  case HD_OUTPUT_EXE:
  case HD_OUTPUT_PE:
    return write_output(c, options) ? 0 : 1;
  case HD_OUTPUT_RUN_PE: {
    int exit_code = 0;
    return run_direct_pe(c, &exit_code) ? exit_code : 1;
  }
  case HD_OUTPUT_INVALID:
  case HD_OUTPUT_NONE:
    break;
  }

  if (options->use_interpreter) {
    run_interpreter(c);
    return 0;
  }
  return run_bytecode(c, options->dump_bytecode) ? 0 : 1;
}

static int compile_file(const HDOptions *options) {
  Compilation c;
  c.source_path = options->source_path;
  /* Without --target, native output is for windows-x64 whatever the host is,
   * because it is the only target implemented. */
  c.target = options->target != HD_TARGET_INVALID ? options->target
                                                  : HD_TARGET_WINDOWS_X64;
  c.asm_syntax = options->asm_syntax;
  c.program = NULL;
  HDResolutionInit(&c.resolution);
  HDTypeCheckInit(&c.types);

  c.source = HDReadSourceFile(options->source_path);
  if (c.source == NULL) {
    printf("Error: Could not open or read file '%s'\n", options->source_path);
    return 1;
  }

  int status = run_pipeline(&c, options);

  HDTypeCheckFree(&c.types);
  HDResolutionFree(&c.resolution);
  free(c.source);
  return status;
}

int HDDriverRun(const HDOptions *options) {
  if (options->test_directory != NULL)
    return HDRunTests(options->test_directory);
  return compile_file(options);
}
