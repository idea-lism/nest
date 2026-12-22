// specs/parse.md
#pragma once

#include "bitset.h"
#include "ll.h"
#include "vpa.h"

typedef struct {
  VpaGenInput vpa; // macros still in place, their scope_id is 0
  LlRules ll_rules;
  Symtab tags;      // from 1, 0 = untagged
  Bitset* literals; // ids of the tokens written as "...", named `lit.<text>`
  char error[256];  // "line:col: message", empty = none
} ParseState;

// Read `.nest` source, a ustr. Fills in `ps`, false on error. Free `ps` in both cases.
bool parse_nest(ParseState* ps, const char* src);
void parse_state_free(ParseState* ps);
void parse_scope_free(VpaScope* scope);

// Only the first error is kept.
__attribute__((format(printf, 4, 5))) void parse_error(ParseState* ps, int32_t line, int32_t col, const char* fmt, ...);
