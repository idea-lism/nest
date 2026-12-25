// specs/codegen.md: a grammar in memory, by MIR's JIT
#pragma once

#include "lexer.h"
#include "parse.h"

#include <mir.h>

typedef struct {
  MIR_context_t ctx;
  LexCode lex;
  LlCode ll;
} Jit;

// The grammar went through post_process.
Jit jit_new(ParseState* ps, uint32_t (*hook)(void* user, int32_t hook_id, Span span));
void jit_del(Jit* jit);
