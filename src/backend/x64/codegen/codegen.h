#ifndef HOLYD_X64_CODEGEN_H
#define HOLYD_X64_CODEGEN_H

#include "../../../frontend/ast/ast.h"
#include "../../../semantic/resolve.h"
#include "../../target.h"
#include "../assembly/asm_writer.h"

/* Writes the data, functions and `main` for `ast` through `writer`, following
 * the calling convention abi/ describes for `target`. The writer decides the
 * syntax; the two choices are independent.
 *
 * Works for any target with a description, supported or not. Refusing an
 * unsupported one is up to the caller, as HDEmitAsmForTarget does.
 *
 * Returns 0 on failure, having printed why. */
int HDX64Generate(ASTNode *ast, const HDResolution *resolution,
                  enum HDTarget target, HDAsmWriter *writer);

#endif
