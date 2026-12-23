// Records what the lexer does, instead of parsing. The tree gets empty scopes, to hold the errors. Used by the test,
// and by the C it generates.
#pragma once

#include "../src/darray.h"
#include "../src/lexer.h"
#include "../src/ustr.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static char trace[65536];
static size_t trace_size;

static void _trace(const char* format, ...) {
  va_list args;
  va_start(args, format);
  trace_size += (size_t)vsnprintf(trace + trace_size, sizeof(trace) - trace_size, format, args);
  va_end(args);
}

LlParser* ll_new(const LlCode* code, Tree* tree) {
  (void)code;
  return (LlParser*)tree;
}

void ll_del(LlParser* p) { (void)p; }

void ll_begin(LlParser* p, int32_t scope_id, Span leader) {
  _trace("%c[%d,%d]( ", 'A' + scope_id - 27, leader.start, leader.end);
  if (p) {
    tree_open((Tree*)p, leader.start, 0);
  }
}

void ll_feed(LlParser* p, int32_t token_id, Span span) {
  (void)p;
  _trace("%c[%d,%d] ", 'a' + token_id - 1, span.start, span.end);
}

void ll_end(LlParser* p, Span closing) {
  _trace(")[%d,%d] ", closing.start, closing.end);
  if (p) {
    tree_close((Tree*)p, closing.end, false);
  }
}

void ll_unclosed(LlParser* p, Span closing) { ll_end(p, closing); }

void ll_reuse(LlParser* p, int32_t scope_id, Span leader, TreeChild child) {
  (void)scope_id;
  (void)leader;
  tree_reuse((Tree*)p, child);
}

// Returns *user, or something from 0 to 3.
static uint32_t _trace_hook(void* user, int32_t hook_id, Span span) {
  _trace(".%c[%d,%d] ", 'a' + hook_id - 4, span.start, span.end);
  return (uint32_t)(user ? *(int32_t*)user : (span.start * 3 + span.end * 5 + hook_id) % 4);
}

static void _trace_run(const LexCode* code, const char* text, void* user) {
  trace_size = 0;
  trace[0] = 0;
  char* s = ustr_new(strlen(text), text);
  Tree* tree = tree_new();
  TreeErrors errors = tree_errors(tree, lex_run(code, NULL, tree, s, NULL, (LexUser){.data = user}));
  for (size_t i = 0; i < darray_size(errors); i++) {
    _trace("%s %c[%d,%d] ", errors[i].kind == TREE_SKIPPED ? "skipped" : "unclosed", 'A' + errors[i].scope_id - 27,
           errors[i].span.start, errors[i].span.end);
  }
  darray_del(errors);
  tree_del(tree);
  ustr_del(s);
}
