#include "lexer.h"
#include "darray.h"
#include "ustr.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct {
  int32_t scope_id;
  bool has_parser;
} LexScope;
typedef LexScope* LexScopes;

typedef struct {
  const LexCode* code;
  LlParser* parser;
  LexErrors* errors;
  void* user;
  LexScopes scopes;
  int32_t start; // of the match
  UstrIter end;  // of the match
  UstrIter next; // what the scanner reads
  bool has_failed;
} Lexer;

static Span _match(Lexer* l) { return (Span){l->start, l->end.cp_index}; }

int64_t lex_next(int64_t lexer) { return ustr_iter_next(&((Lexer*)lexer)->next); }

void lex_accept(int64_t lexer) {
  Lexer* l = (Lexer*)lexer;
  l->end = l->next;
}

int64_t lex_holds(int64_t lexer, int64_t action_id) {
  Lexer* l = (Lexer*)lexer;
  UstrIter end = l->end;
  l->next = end;
  int64_t holds = l->code->look(lexer, action_id);
  l->end = end; // a regexp lookahead is a match of its own
  return holds;
}

void lex_feed(int64_t lexer, int64_t token_id) {
  Lexer* l = (Lexer*)lexer;
  ll_feed(l->parser, (int32_t)token_id, _match(l));
}

void lex_begin(int64_t lexer, int64_t scope_id, int64_t has_parser) {
  Lexer* l = (Lexer*)lexer;
  LexScope scope = {.scope_id = (int32_t)scope_id, .has_parser = has_parser};
  darray_push(l->scopes, scope);
  if (has_parser) {
    ll_begin(l->parser, scope.scope_id, _match(l));
  }
}

void lex_end(int64_t lexer) {
  Lexer* l = (Lexer*)lexer;
  size_t last = darray_size(l->scopes) - 1;
  if (l->scopes[last].has_parser) {
    ll_end(l->parser, _match(l));
  }
  l->scopes = darray_grow(l->scopes, last);
}

void lex_fail(int64_t lexer) { ((Lexer*)lexer)->has_failed = true; }

int64_t lex_hook(int64_t lexer, int64_t hook_id) {
  Lexer* l = (Lexer*)lexer;
  return l->code->hook(l->user, (int32_t)hook_id, _match(l));
}

void lex_undeclared(int64_t lexer, int64_t hook_id) {
  Span span = _match((Lexer*)lexer);
  fprintf(stderr, "hook %d returned an undeclared effect at %d-%d\n", (int)hook_id, span.start, span.end);
  abort();
}

// Skip what .fail matched, or one codepoint.
static void _skip(Lexer* l, int32_t scope_id) {
  if (l->end.cp_index == l->start) {
    ustr_iter_next(&l->end);
  }
  size_t size = darray_size(*l->errors);
  LexError* last = size ? &(*l->errors)[size - 1] : NULL;
  if (last && last->kind == LEX_SKIPPED && last->span.end == l->start) {
    last->span.end = l->end.cp_index;
  } else {
    LexError error = {.kind = LEX_SKIPPED, .scope_id = scope_id, .span = _match(l)};
    darray_push(*l->errors, error);
  }
}

static void _step(Lexer* l) {
  int64_t lexer = (int64_t)l;
  size_t depth = darray_size(l->scopes);
  int32_t scope_id = l->scopes[depth - 1].scope_id;
  bool is_eof = l->end.byte_index == l->end.bytesize;
  int64_t eof_action = is_eof ? l->code->eof(lexer, scope_id) : 0;
  l->start = l->end.cp_index;
  l->next = l->end;
  int64_t action_id = eof_action ? eof_action : l->code->scan(lexer, scope_id);
  l->has_failed = !action_id;
  if (action_id) {
    l->code->act(lexer, action_id);
  }
  if (!l->has_failed) {
    if (eof_action && darray_size(l->scopes) == depth) {
      lex_end(lexer); // there is nothing left, even without .end
    }
  } else if (is_eof) {
    LexError error = {.kind = LEX_UNCLOSED, .scope_id = scope_id, .span = _match(l)};
    darray_push(*l->errors, error);
    lex_end(lexer);
  } else {
    _skip(l, scope_id);
  }
}

void lex_run(const LexCode* code, const char* text, LlParser* parser, LexErrors* errors, void* user) {
  Lexer l = {.code = code, .parser = parser, .errors = errors, .user = user};
  l.scopes = darray_new(sizeof(LexScope), 0);
  ustr_iter_init(&l.end, text, 0);
  lex_begin((int64_t)&l, code->main_scope_id, true);
  while (darray_size(l.scopes)) {
    _step(&l);
  }
  darray_del(l.scopes);
}
