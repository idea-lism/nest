// Runtime for test_aut_gen: called by the JIT code, and included by the generated C.
#pragma once

#include <stdint.h>
#include <stdio.h>

typedef struct {
  const int32_t* input;
  int32_t size;
  int32_t at;
  int32_t start;
  int32_t end; // of the match
  int32_t reads;
} RtLexer;

static inline int64_t lex_next(int64_t lexer) {
  RtLexer* l = (RtLexer*)lexer;
  l->reads++;
  return l->at < l->size ? l->input[l->at++] : -1;
}

static inline void lex_accept(int64_t lexer) { ((RtLexer*)lexer)->end = ((RtLexer*)lexer)->at; }

// An arbitrary lookahead: about half of the positions, different ones per action.
static inline int64_t rt_holds(int32_t end, int64_t action_id) { return (end * 7 + action_id * 5) % 4 < 2; }

static inline int64_t lex_holds(int64_t lexer, int64_t action_id) {
  return rt_holds(((RtLexer*)lexer)->end, action_id);
}

static inline int64_t lex_retreat(int64_t lexer) {
  RtLexer* l = (RtLexer*)lexer;
  int64_t can_retreat = l->end > l->start;
  l->end = l->start;
  return can_retreat;
}
