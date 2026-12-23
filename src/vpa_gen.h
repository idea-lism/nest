#pragma once

#include "vpa.h"

#include <mir.h>

// For LexCode of lexer.h.
typedef struct {
  MIR_item_t scan;
  MIR_item_t look;
  MIR_item_t act;
  MIR_item_t eof;
} VpaFuncs;

// Add `lex_scan`, `lex_look`, `lex_act`, `lex_eof` to the current module. The input went through post_process.
VpaFuncs vpa_gen(MIR_context_t ctx, VpaGenInput* input);

int32_t vpa_main_scope_id(VpaGenInput* input);
