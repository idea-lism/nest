// specs/codegen.md: the lexer and parser of a grammar as one MIR module
#pragma once

#include "parse.h"
#include "vpa_gen.h"

typedef struct {
  MIR_module_t module; // finished
  VpaFuncs lexer;
  MIR_item_t expand;
} GrammarModule;

// The grammar went through post_process.
GrammarModule module_gen(MIR_context_t ctx, ParseState* ps);
