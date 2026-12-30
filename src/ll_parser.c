#include "ll_parser.h"
#include "darray.h"
#include "xmalloc.h"

typedef struct {
  int32_t scope_id;
  int32_t start;
  size_t base;      // symbols below belong to the enclosing scopes
  bool is_dropping; // after an error, or `sorry`
  bool has_failed;
} OpenScope;
typedef OpenScope* OpenScopes;

typedef int32_t* Symbols;

struct LlParser {
  const LlCode* code;
  Tree* tree;
  OpenScopes scopes;

  Symbols symbols; // the first `symbol_size` are in use
  size_t symbol_size;

  // What the current term popped, to restore the symbols when it is rejected.
  Symbols popped;
  size_t popped_to;

  int32_t next_start; // of the current term
  int32_t end;        // of the last matched term
};

LlParser* ll_new(const LlCode* code, Tree* tree) {
  LlParser* p = XCALLOC(1, sizeof(LlParser));
  p->code = code;
  p->tree = tree;
  p->scopes = darray_new(sizeof(OpenScope), 0);
  p->symbols = darray_new(sizeof(int32_t), 64);
  p->popped = darray_new(sizeof(int32_t), 0);
  return p;
}

void ll_del(LlParser* p) {
  if (!p) {
    return;
  }
  darray_del(p->scopes);
  darray_del(p->symbols);
  darray_del(p->popped);
  XFREE(p);
}

static OpenScope* _scope(LlParser* p) { return &p->scopes[darray_size(p->scopes) - 1]; }

int64_t ll_push(int64_t parser, int64_t symbol_size) {
  LlParser* p = (LlParser*)parser;
  size_t at = p->symbol_size;
  p->symbol_size += (size_t)symbol_size;
  if (p->symbol_size > darray_size(p->symbols)) {
    p->symbols = darray_grow(p->symbols, p->symbol_size * 2);
  }
  return (int64_t)(p->symbols + at);
}

void ll_enter(int64_t parser, int64_t choice_bytesize) {
  LlParser* p = (LlParser*)parser;
  tree_enter(p->tree, p->next_start, (uint32_t)choice_bytesize);
}

void ll_open(int64_t parser, int64_t choice_bytesize) {
  LlParser* p = (LlParser*)parser;
  tree_open(p->tree, p->next_start, (uint32_t)choice_bytesize);
}

void ll_choose(int64_t parser, int64_t bit_offset, int64_t choice) {
  LlParser* p = (LlParser*)parser;
  tree_choose(p->tree, (uint32_t)bit_offset, (uint32_t)choice);
}

void ll_drop(int64_t parser) { _scope((LlParser*)parser)->is_dropping = true; }

static int32_t _pop(LlParser* p) {
  int32_t symbol = p->symbols[--p->symbol_size];
  if (p->symbol_size < p->popped_to) {
    p->popped_to = p->symbol_size;
    darray_push(p->popped, symbol);
  }
  return symbol;
}

static void _restore(LlParser* p) {
  p->symbol_size = p->popped_to;
  for (size_t i = darray_size(p->popped); i-- > 0;) {
    p->symbols[p->symbol_size++] = p->popped[i];
  }
}

static bool _is_leave(int32_t symbol) { return symbol > 0 && symbol & LL_LEAVE; }

// Expand up to the next term. Returns its symbol, 0 when the scope has nothing left.
static int32_t _next_symbol(LlParser* p, int32_t term_id) {
  p->popped = darray_grow(p->popped, 0);
  p->popped_to = p->symbol_size;
  while (p->symbol_size > _scope(p)->base) {
    int32_t symbol = _pop(p);
    if (_is_leave(symbol)) {
      tree_leave(p->tree, p->end);
    } else if (symbol > 0) {
      return symbol;
    } else {
      p->code->expand((int64_t)p, symbol, term_id);
    }
  }
  return 0;
}

// What a rejected term tells: it went through everything that can be empty, so the last symbol it popped is the first
// one that can't.
static void _expect(const LlParser* p, size_t base, TreeError* error) {
  int32_t symbol = p->popped[darray_size(p->popped) - 1];
  error->expected = symbol > 0 ? symbol & ~LL_NOT_STORED : -symbol <= p->code->rule_size ? symbol : 0;
  size_t at = p->popped_to;
  while (at > base && !_is_leave(p->symbols[at - 1])) {
    at--;
  }
  error->rule_id = at > base ? p->symbols[at - 1] & ~LL_LEAVE : 0;
}

// False if the term can't come next: then the scope has failed. `symbol` stays 0 if nothing was matched.
static bool _fits(LlParser* p, int32_t term_id, Span span, int32_t* symbol, TreeError* error) {
  OpenScope* scope = _scope(p);
  if (scope->is_dropping) {
    return true;
  }
  p->next_start = span.start;
  int32_t next = _next_symbol(p, term_id);
  if ((next & ~LL_NOT_STORED) == term_id) {
    p->end = span.end;
    *symbol = next;
    return true;
  }
  *error = (TreeError){
      .kind = TREE_REJECTED,
      .scope_id = scope->scope_id,
      .scope_start = scope->start,
      .term_id = term_id,
      .span = span,
  };
  if (next) {
    _expect(p, scope->base, error);
  }
  _restore(p);
  scope->is_dropping = true;
  scope->has_failed = true;
  return false;
}

// Returns the matched symbol, 0 when the term is dropped or rejected.
static int32_t _match(LlParser* p, int32_t term_id, Span span) {
  int32_t symbol = 0;
  TreeError error;
  if (!_fits(p, term_id, span, &symbol, &error)) {
    tree_error(p->tree, error);
  }
  return symbol;
}

void ll_begin(LlParser* p, int32_t scope_id, Span leader) {
  if (darray_size(p->scopes)) {
    _match(p, scope_id, leader);
  }
  OpenScope scope = {.scope_id = scope_id, .start = leader.start, .base = p->symbol_size};
  darray_push(p->scopes, scope);
  p->next_start = leader.start;
  p->end = leader.end;
  p->code->expand((int64_t)p, scope_id, 0);
}

void ll_feed(LlParser* p, int32_t token_id, Span span) {
  int32_t symbol = _match(p, token_id, span);
  if (symbol && !(symbol & LL_NOT_STORED)) {
    tree_token(p->tree, span);
  }
}

static void _close_scope(LlParser* p, Span closing) {
  p->end = closing.end;
  if (_scope(p)->is_dropping) {
    tree_drop(p->tree);
  }
  tree_close(p->tree, p->end, _scope(p)->has_failed);
  p->symbol_size = _scope(p)->base;
  p->scopes = darray_grow(p->scopes, darray_size(p->scopes) - 1);
}

void ll_end(LlParser* p, Span closing) {
  _match(p, 0, closing);
  _close_scope(p, closing);
}

void ll_unclosed(LlParser* p, Span closing) {
  _fits(p, 0, closing, &(int32_t){0}, &(TreeError){0});
  _close_scope(p, closing);
}

void ll_reuse(LlParser* p, int32_t scope_id, Span leader, TreeChild child) {
  _match(p, scope_id, leader);
  p->end = tree_reuse(p->tree, child);
}
