// specs/parse.md
#pragma once

#include "bitset.h"
#include "ll.h"
#include "vpa.h"

typedef char* Bytes;

// `%example "text" .hook = ...`: what `nest p` takes as the result of the hook when it matches the text.
typedef struct {
  Bytes text; // no NUL at the end
  int32_t hook_id;
  VpaActionUnits effects; // NULL = `true`
  uint32_t result;        // set by post_process
  int32_t source_line;
  int32_t source_col;
} HookExample;
typedef HookExample* HookExamples;

typedef struct {
  VpaGenInput vpa; // macros still in place, their scope_id is 0
  LlRules ll_rules;
  HookExamples examples;
  Symtab tags;      // from 1, 0 = untagged
  Bitset* literals; // ids of the tokens written as "...", named `lit.<text>`
  char error[256];  // "line:col: message", empty = none
} ParseState;

// Read `.nest` source, a ustr. Fills in `ps`, false on error. Free `ps` in both cases.
bool parse_nest(ParseState* ps, const char* src);
void parse_state_free(ParseState* ps);
// One line of `nest l`'s definitions, a ustr: what stands between the slashes of a regexp. NULL on error, see
// `ps->error`.
ReIr parse_regexp(ParseState* ps, const char* src, int32_t line, bool ignore_case);
void parse_scope_free(VpaScope* scope);

// Only the first error is kept.
__attribute__((format(printf, 4, 5))) void parse_error(ParseState* ps, int32_t line, int32_t col, const char* fmt, ...);
