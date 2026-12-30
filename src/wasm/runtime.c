// specs/wasm.md: the runtime, and what loader.js calls. For `tokens` it also reports the terms.
#include <stdint.h>

// The ones below are around them.
#define lex_feed _feed
#define lex_begin _begin
#define lex_end _end_scope
#include "../lexer.c"
#undef lex_feed
#undef lex_begin
#undef lex_end

#define IMPORT(name) __attribute__((import_name(#name)))

IMPORT(lex_scan) int64_t lex_scan(int64_t lexer, int64_t scope_id);
IMPORT(lex_look) int64_t lex_look(int64_t lexer, int64_t action_id);
IMPORT(lex_act) void lex_act(int64_t lexer, int64_t action_id);
IMPORT(lex_eof) int64_t lex_eof(int64_t lexer, int64_t scope_id);
IMPORT(ll_expand) void ll_expand(int64_t parser, int64_t symbol, int64_t term_id);
IMPORT(hook) uint32_t hook(int32_t hook_id, int32_t start, int32_t end);
IMPORT(save) int32_t save(void*);
IMPORT(load) void load(void*, int32_t state);

typedef struct {
  int32_t term_id;
  Span span;
} Term;

static Tree* tree;
static int32_t main_scope_id;
static int32_t rule_size;
static bool* is_ignored; // darray, by token id

static bool has_terms; // are they wanted
static Term* terms;    // darray
static size_t* open;   // darray, scopes in `terms` that have not ended
static int32_t text_size;

static bool _is_reported(Lexer* l) { return has_terms && !l->base; } // not in a trial run

static void _add_term(int64_t term_id, int32_t start, int32_t end) {
  Term term = {(int32_t)term_id, {start, end}};
  darray_push(terms, term);
}

void lex_feed(int64_t lexer, int64_t token_id) {
  Lexer* l = (Lexer*)lexer;
  if (_is_reported(l)) {
    _add_term(token_id, l->start, l->end.cp_index);
  }
  if (!is_ignored[token_id]) {
    _feed(lexer, token_id);
  }
}

int64_t lex_begin(int64_t lexer, int64_t scope_id, int64_t has_parser) {
  Lexer* l = (Lexer*)lexer;
  if (_is_reported(l)) {
    darray_push(open, darray_size(terms));
    _add_term(scope_id, l->start, text_size); // if it is not closed
  }
  return _begin(lexer, scope_id, has_parser);
}

int64_t lex_end(int64_t lexer, int64_t is_last) {
  Lexer* l = (Lexer*)lexer;
  size_t open_size = darray_size(open);
  if (_is_reported(l) && open_size) { // it is not `main`
    terms[open[open_size - 1]].span.end = l->end.cp_index;
    open = darray_grow(open, open_size - 1);
  }
  return _end_scope(lexer, is_last);
}

static uint32_t _hook(void*, int32_t hook_id, Span span) { return hook(hook_id, span.start, span.end); }

// --- For the loader ---

static_assert(offsetof(Tree, bytes) == 0 && offsetof(TreeBuffer, data) == 0, "the loader reads the tree");

const Tree* init(int32_t token_size, int32_t main_id, int32_t rules) {
  main_scope_id = main_id;
  rule_size = rules;
  is_ignored = darray_new(sizeof(bool), (size_t)token_size + 1);
  terms = darray_new(sizeof(Term), 0);
  open = darray_new(sizeof(size_t), 0);
  tree = tree_new();
  return tree;
}

void ignore(int32_t token_id) { is_ignored[token_id] = true; }

typedef struct {
  size_t version;
  TreeErrors errors;
  size_t error_size;
  Term* terms;
  size_t term_size;
} Result;

static const Result* _run(Tree* t, const char* text, size_t bytesize, const LexEdit* edit) {
  static Result result;
  darray_del(result.errors);
  terms = darray_grow(terms, 0);
  open = darray_grow(open, 0);

  LexCode lex = {lex_scan, lex_look, lex_act, lex_eof, _hook, main_scope_id};
  LlCode ll = {ll_expand, rule_size};
  char* ustr = ustr_new(bytesize, text);
  text_size = ustr_size(ustr);
  uint32_t version = lex_run(&lex, &ll, t, ustr, edit, (LexUser){NULL, save, load});
  TreeErrors errors = tree_errors(t, version);
  ustr_del(ustr);
  result = (Result){version, errors, darray_size(errors), terms, darray_size(terms)};
  return &result;
}

// `text` is UTF-8. A result is valid until the next call.

const Result* parse(const char* text, size_t bytesize) { return _run(tree, text, bytesize, NULL); }

const Result* edit(const char* text, size_t bytesize, uint32_t version, int32_t start, int32_t end,
                   int32_t inserted_size) {
  LexEdit edit = {version, {start, end}, inserted_size};
  return _run(tree, text, bytesize, &edit);
}

const Result* tokens(const char* text, size_t bytesize) {
  Tree* t = tree_new();
  has_terms = true;
  const Result* result = _run(t, text, bytesize, NULL);
  has_terms = false;
  tree_del(t);
  return result;
}
