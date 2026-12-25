#ifndef HOLYD_EMIT_ELF_H
#define HOLYD_EMIT_ELF_H

#include "../../frontend/ast/ast.h"
#include <stdio.h>

int HDEmitELF(ASTNode *ast, FILE *out, const char *source_name);

#endif
