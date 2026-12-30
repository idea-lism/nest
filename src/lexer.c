#include "lexer.h"
#include "darray.h"
#include "ustr.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct {
  int32_t scope_id;
  bool has_parser;
  int32_t start;
  int32_t body_at;  // byte behind the leader
  int32_t read_end; // the furthest the lexer has read in it
} LexScope;
typedef LexScope* LexScopes;

typedef TreeChildren* OldChildren;

typedef struct {
  const LexCode* code;
  LlParser* parser;
  Tree* tree;
  const LexEdit* edit;
  LexUser user;
  LexScopes scopes;
  size_t base;      // how many scopes are around the trial run, 0 = this is none
  OldChildren olds; // per open piece: child scopes of the old one, from the current position on
  int32_t start;    // of the match
  UstrIter end;     // of the match
  UstrIter next;    // what the scanner reads
  bool has_failed;
} Lexer;

static Span _match(Lexer* l) { return (Span){l->start, l->end.cp_index}; }

static LexScope* _scope(Lexer* l) { return &l->scopes[darray_size(l->scopes) - 1]; }

static bool _is_eof(UstrIter it) { return it.byte_index == it.bytesize; }

static void _read_to(Lexer* l, int32_t end) {
  LexScope* scope = _scope(l);
  scope->read_end = end > scope->read_end ? end : scope->read_end;
}

// At the end of input, seeing the end counts as reading one more.
static void _note_read(Lexer* l) { _read_to(l, l->next.cp_index + _is_eof(l->next)); }

int64_t lex_next(int64_t lexer) { return ustr_iter_next(&((Lexer*)lexer)->next); }

void lex_accept(int64_t lexer) {
  Lexer* l = (Lexer*)lexer;
  l->end = l->next;
}

int64_t lex_holds(int64_t lexer, int64_t action_id) {
  Lexer* l = (Lexer*)lexer;
  _note_read(l); // of the match, or of the lookahead before this one
  UstrIter end = l->end;
  l->next = end;
  int64_t holds = l->code->look(lexer, action_id);
  l->end = end; // a regexp lookahead is a match of its own
  return holds;
}

int64_t lex_retreat(int64_t lexer) {
  Lexer* l = (Lexer*)lexer;
  if (l->end.cp_index == l->start) {
    return 0;
  }
  ustr_iter_seek(&l->end, l->start);
  return 1;
}

void lex_feed(int64_t lexer, int64_t token_id) {
  Lexer* l = (Lexer*)lexer;
  if (!l->base) {
    ll_feed(l->parser, (int32_t)token_id, _match(l));
  }
}

static int32_t _save(Lexer* l) { return l->user.save ? l->user.save(l->user.data) : 0; }

static void _load(Lexer* l, int32_t state) {
  if (l->user.load) {
    l->user.load(l->user.data, state);
  }
}

// The old scope that started here, if any.
static TreeChildren* _find_old(Lexer* l) {
  int32_t start = l->start;
  Span replaced = l->edit->replaced;
  if (start >= replaced.start + l->edit->inserted_size) {
    start += replaced.end - replaced.start - l->edit->inserted_size;
  } else if (start >= replaced.start) {
    return NULL;
  }
  TreeChildren* olds = &l->olds[darray_size(l->olds) - 1];
  while (olds->has_child && olds->child.start < start) {
    tree_next_child(l->tree, olds);
  }
  return olds->has_child && olds->child.start == start ? olds : NULL;
}

// Its text is outside of the edit, and everything it depends on is the same.
static bool _still_holds(Lexer* l, const TreePiece* piece, int32_t old_start, int32_t scope_id, int32_t state) {
  const TreeScope* scope = &piece->scope;
  Span replaced = l->edit->replaced;
  bool is_outside = old_start + piece->size + scope->over <= replaced.start || old_start >= replaced.end;
  return is_outside && scope->is_reusable && scope->scope_id == scope_id &&
         scope->leader_size == l->end.cp_index - l->start && scope->start_state == state;
}

static void _reuse(Lexer* l, const TreePiece* piece, uint32_t piece_at) {
  ll_reuse(l->parser, piece->scope.scope_id, _match(l), (TreeChild){l->start, piece_at});
  l->end.cp_index = l->start + piece->size;
  l->end.byte_index += piece->scope.body_bytesize;
  _read_to(l, l->end.cp_index + piece->scope.over);
  _load(l, piece->scope.end_state);
}

static void _open(Lexer* l, int32_t scope_id, bool has_parser) {
  LexScope scope = {
      .scope_id = scope_id,
      .has_parser = has_parser,
      .start = l->start,
      .body_at = l->end.byte_index,
      .read_end = l->end.cp_index,
  };
  darray_push(l->scopes, scope);
}

static void _open_piece(Lexer* l, int32_t scope_id, int32_t state, TreeChildren olds) {
  _open(l, scope_id, true);
  ll_begin(l->parser, scope_id, _match(l));
  *tree_scope(l->tree) = (TreeScope){
      .scope_id = scope_id,
      .leader_size = l->end.cp_index - l->start,
      .start_state = state,
  };
  darray_push(l->olds, olds);
}

int64_t lex_begin(int64_t lexer, int64_t scope_id, int64_t has_parser) {
  Lexer* l = (Lexer*)lexer;
  if (!has_parser || l->base) {
    _open(l, (int32_t)scope_id, false);
    return 0;
  }
  int32_t state = _save(l);
  TreeChildren* old = l->edit ? _find_old(l) : NULL;
  TreeChildren olds = {0};
  if (old) {
    TreePiece piece = tree_piece(l->tree, old->child.piece_at);
    if (_still_holds(l, &piece, old->child.start, (int32_t)scope_id, state)) {
      _reuse(l, &piece, old->child.piece_at);
      return 1;
    }
    olds = tree_children(l->tree, &piece, old->child.start);
  }
  _open_piece(l, (int32_t)scope_id, state, olds);
  return 0;
}

static void _pop(Lexer* l) {
  int32_t read_end = _scope(l)->read_end;
  l->scopes = darray_grow(l->scopes, darray_size(l->scopes) - 1);
  if (darray_size(l->scopes)) {
    _read_to(l, read_end);
  }
}

// `end`: ll_end or ll_unclosed
static void _end(Lexer* l, bool is_last, void (*end)(LlParser*, Span)) {
  LexScope scope = *_scope(l);
  if (scope.has_parser) {
    TreeScope* piece = tree_scope(l->tree);
    piece->body_bytesize = l->end.byte_index - scope.body_at;
    piece->over = scope.read_end - l->end.cp_index;
    piece->end_state = _save(l);
    piece->is_reusable = is_last;
    end(l->parser, _match(l));
    l->olds = darray_grow(l->olds, darray_size(l->olds) - 1);
  }
  _pop(l);
}

int64_t lex_end(int64_t lexer, int64_t is_last) {
  Lexer* l = (Lexer*)lexer;
  _end(l, is_last, ll_end);
  return darray_size(l->scopes) == l->base;
}

void lex_fail(int64_t lexer) { ((Lexer*)lexer)->has_failed = true; }

int64_t lex_hook(int64_t lexer, int64_t hook_id) {
  Lexer* l = (Lexer*)lexer;
  return l->code->hook(l->user.data, (int32_t)hook_id, _match(l));
}

void lex_undeclared(int64_t lexer, int64_t hook_id) {
  Span span = _match((Lexer*)lexer);
  fprintf(stderr, "hook %d returned an undeclared effect at %d-%d\n", (int32_t)hook_id, span.start, span.end);
  abort();
}

// `scope`: where the step began. The action may have opened or closed some.
static void _error(Lexer* l, TreeErrorKind kind, const LexScope* scope) {
  tree_error(l->tree, (TreeError){
                          .kind = kind,
                          .scope_id = scope->scope_id,
                          .scope_start = scope->start,
                          .span = _match(l),
                      });
}

// Skip what .fail matched, or one codepoint.
static void _skip(Lexer* l, const LexScope* scope) {
  if (l->end.cp_index == l->start) {
    ustr_iter_next(&l->end);
  }
  TreeError* last = tree_last_error(l->tree);
  if (last && last->kind == TREE_SKIPPED && last->scope_id == scope->scope_id && last->span.end == l->start) {
    last->span.end = l->end.cp_index;
  } else {
    _error(l, TREE_SKIPPED, scope);
  }
}

static void _step(Lexer* l) {
  int64_t lexer = (int64_t)l;
  LexScope scope = *_scope(l);
  bool is_eof = _is_eof(l->end);
  l->start = l->end.cp_index;
  l->next = l->end;
  int64_t action_id = is_eof ? l->code->eof(lexer, scope.scope_id) : 0;
  if (!action_id) {
    action_id = l->code->scan(lexer, scope.scope_id);
  }
  _note_read(l);
  l->has_failed = !action_id;
  if (action_id) {
    l->code->act(lexer, action_id);
  }
  if (!l->has_failed || l->base) {
    return; // a failed trial needs no error, only the answer
  }
  if (is_eof) {
    _error(l, TREE_UNCLOSED, &scope);
    _end(l, true, ll_unclosed);
  } else {
    _skip(l, &scope);
  }
}

int64_t lex_try(int64_t lexer, int64_t scope_id) {
  Lexer* l = (Lexer*)lexer;
  int32_t start = l->start;
  size_t base = l->base;
  int32_t state = _save(l);
  l->base = darray_size(l->scopes);
  _open(l, (int32_t)scope_id, false);
  do {
    _step(l);
  } while (!l->has_failed && darray_size(l->scopes) > l->base);
  while (darray_size(l->scopes) > l->base) {
    _pop(l);
  }
  _load(l, state);
  l->base = base;
  l->start = start;
  return !l->has_failed;
}

uint32_t lex_run(const LexCode* code, const LlCode* parser_code, Tree* tree, const char* text, const LexEdit* edit,
                 LexUser user) {
  Lexer l = {.code = code, .parser = ll_new(parser_code, tree), .tree = tree, .edit = edit, .user = user};
  l.scopes = darray_new(sizeof(LexScope), 0);
  l.olds = darray_new(sizeof(TreeChildren), 0);
  ustr_iter_init(&l.end, text, 0);
  TreeChildren olds = {0};
  if (edit) {
    TreeChild old = tree_main(tree, edit->version);
    TreePiece piece = tree_piece(tree, old.piece_at);
    olds = tree_children(tree, &piece, old.start);
    _load(&l, piece.scope.start_state);
  }
  _open_piece(&l, code->main_scope_id, _save(&l), olds);
  while (darray_size(l.scopes)) {
    _step(&l);
  }
  darray_del(l.scopes);
  darray_del(l.olds);
  ll_del(l.parser);
  return tree->root;
}
