#include "tree.h"
#include "darray.h"
#include "xmalloc.h"

#include <string.h>

#define MAX_VARINT_BYTESIZE 5

Tree* tree_new(void) {
  Tree* t = XCALLOC(1, sizeof(Tree));
  t->bytes.data = darray_new(sizeof(uint8_t), 64);
  t->open.data = darray_new(sizeof(uint8_t), 64);
  t->open_nodes = darray_new(sizeof(OpenNode), 0);
  t->open_pieces = darray_new(sizeof(OpenPiece), 0);
  t->open_errors = darray_new(sizeof(TreeError), 0);
  t->open_children = darray_new(sizeof(TreeChild), 0);
  return t;
}

void tree_del(Tree* t) {
  if (!t) {
    return;
  }
  darray_del(t->bytes.data);
  darray_del(t->open.data);
  darray_del(t->open_nodes);
  darray_del(t->open_pieces);
  darray_del(t->open_errors);
  darray_del(t->open_children);
  XFREE(t);
}

static void _reserve(TreeBuffer* b, uint32_t bytesize) {
  if (b->size + bytesize > darray_size(b->data)) {
    b->data = darray_grow(b->data, ((size_t)b->size + bytesize) * 2);
  }
}

static void _varint(TreeBuffer* b, uint32_t value) {
  _reserve(b, MAX_VARINT_BYTESIZE);
  for (; value > 127; value >>= 7) {
    b->data[b->size++] = (uint8_t)(value | 128);
  }
  b->data[b->size++] = (uint8_t)value;
}

// Decoded from its last byte back to its first one.
static void _backward_varint(TreeBuffer* b, uint32_t value) {
  _reserve(b, MAX_VARINT_BYTESIZE);
  uint32_t shift = 0;
  while (value >> shift > 127) {
    shift += 7;
  }
  b->data[b->size++] = (uint8_t)(value >> shift);
  while (shift) {
    shift -= 7;
    b->data[b->size++] = (uint8_t)(value >> shift | 128);
  }
}

static void _append(TreeBuffer* b, const void* data, uint32_t bytesize) {
  _reserve(b, bytesize);
  memcpy(b->data + b->size, data, bytesize);
  b->size += bytesize;
}

// Tokens may share a match, then the gap is negative and wraps.
static void _gap(Tree* t, int32_t start) { _varint(&t->open, (uint32_t)start - (uint32_t)t->end); }

void tree_token(Tree* t, Span span) {
  _gap(t, span.start);
  _varint(&t->open, (uint32_t)(span.end - span.start));
  t->end = span.end;
}

static void _open_node(Tree* t, int32_t start, uint32_t choice_bytesize) {
  OpenNode node = {.at = t->open.size, .start = start};
  darray_push(t->open_nodes, node);
  t->end = start;
  _append(&t->open, &(uint32_t){0}, choice_bytesize); // at most 32 bits
}

static OpenNode _pop_node(Tree* t) {
  size_t last = darray_size(t->open_nodes) - 1;
  OpenNode node = t->open_nodes[last];
  t->open_nodes = darray_grow(t->open_nodes, last);
  return node;
}

void tree_enter(Tree* t, int32_t start, uint32_t choice_bytesize) {
  _gap(t, start);
  _append(&t->open, &(uint32_t){0}, sizeof(uint32_t)); // the size
  _open_node(t, start, choice_bytesize);
}

void tree_leave(Tree* t, int32_t end) {
  OpenNode node = _pop_node(t);
  t->end = end > node.start ? end : node.start; // an empty node starts at the next token
  _backward_varint(&t->open, (uint32_t)(t->end - node.start));
  uint32_t size = t->open.size - node.at;
  memcpy(t->open.data + node.at - sizeof(uint32_t), &size, sizeof(uint32_t));
}

void tree_choose(Tree* t, uint32_t bit_offset, uint32_t choice) {
  uint8_t* byte = t->open.data + t->open_nodes[darray_size(t->open_nodes) - 1].at + bit_offset / 8;
  for (uint64_t bits = (uint64_t)choice << bit_offset % 8; bits; bits >>= 8) {
    *byte++ |= (uint8_t)bits;
  }
}

void tree_open(Tree* t, int32_t start, uint32_t choice_bytesize) {
  OpenPiece piece = {
      .node_at = (uint32_t)darray_size(t->open_nodes),
      .outer_end = t->end,
      .error_at = (uint32_t)darray_size(t->open_errors),
      .child_at = (uint32_t)darray_size(t->open_children),
  };
  darray_push(t->open_pieces, piece);
  _open_node(t, start, choice_bytesize);
}

static OpenPiece* _innermost(Tree* t) { return &t->open_pieces[darray_size(t->open_pieces) - 1]; }

void tree_drop(Tree* t) {
  OpenPiece piece = *_innermost(t);
  t->open_nodes = darray_grow(t->open_nodes, (size_t)piece.node_at + 1);
  t->open.size = t->open_nodes[piece.node_at].at;
}

// A reference to a finished piece: in the innermost scope, or a new root.
static void _refer(Tree* t, TreeChild child, int32_t end, bool has_errors) {
  TreeBuffer* outer = &t->open;
  if (darray_size(t->open_pieces)) {
    _innermost(t)->has_errors |= has_errors;
    darray_push(t->open_children, child);
  } else {
    outer = &t->bytes;
    t->end = 0;
    t->root = t->bytes.size;
  }
  _varint(outer, (uint32_t)child.start - (uint32_t)t->end);
  _append(outer, &child.piece_at, sizeof(uint32_t));
  t->end = end;
}

enum { IS_REUSABLE = 1, HAS_ERRORS = 2, HAS_OWN_ERRORS = 4, HAS_STATES = 8 };

// In front of a piece, for edits and errors. Its own size comes last, to find it from the piece.
static void _write_record(Tree* t, const OpenPiece* piece, int32_t start) {
  TreeBuffer* b = &t->bytes;
  const TreeScope* scope = &piece->scope;
  uint32_t record_at = b->size;
  size_t error_size = darray_size(t->open_errors) - piece->error_at;
  bool has_states = scope->start_state || scope->end_state;
  _varint(b, (scope->is_reusable ? IS_REUSABLE : 0) | (piece->has_errors ? HAS_ERRORS : 0) |
                 (error_size ? HAS_OWN_ERRORS : 0) | (has_states ? HAS_STATES : 0));
  _varint(b, (uint32_t)scope->scope_id);
  _varint(b, (uint32_t)scope->leader_size);
  _varint(b, (uint32_t)scope->body_bytesize);
  _varint(b, (uint32_t)scope->over);
  if (has_states) {
    _varint(b, (uint32_t)scope->start_state);
    _varint(b, (uint32_t)scope->end_state);
  }
  if (error_size) {
    _varint(b, (uint32_t)error_size);
  }
  int32_t from = start;
  for (size_t i = piece->error_at; i < darray_size(t->open_errors); i++) {
    TreeError error = t->open_errors[i];
    _varint(b, error.kind);
    _varint(b, (uint32_t)error.scope_id);
    _varint(b, (uint32_t)(error.scope_start - start));
    _varint(b, (uint32_t)error.term_id);
    _varint(b, (uint32_t)error.rule_id);
    _varint(b, (uint32_t)error.expected);
    _varint(b, (uint32_t)error.span.start - (uint32_t)from);
    _varint(b, (uint32_t)(error.span.end - error.span.start));
    from = error.span.start;
  }
  from = start;
  for (size_t i = piece->child_at; i < darray_size(t->open_children); i++) {
    TreeChild child = t->open_children[i];
    _varint(b, (uint32_t)child.start - (uint32_t)from);
    _append(b, &child.piece_at, sizeof(uint32_t));
    from = child.start;
  }
  _backward_varint(b, b->size - record_at);
}

void tree_close(Tree* t, int32_t end, bool has_failed) {
  OpenPiece piece = *_innermost(t);
  t->open_pieces = darray_grow(t->open_pieces, darray_size(t->open_pieces) - 1);
  OpenNode node = _pop_node(t);

  _write_record(t, &piece, node.start);
  t->open_errors = darray_grow(t->open_errors, piece.error_at);
  t->open_children = darray_grow(t->open_children, piece.child_at);

  TreeChild child = {.start = node.start, .piece_at = t->bytes.size};
  _varint(&t->bytes, (uint32_t)(end - node.start) << 1 | has_failed);
  _append(&t->bytes, t->open.data + node.at, t->open.size - node.at);
  t->open.size = node.at;
  t->end = piece.outer_end;
  _refer(t, child, end, piece.has_errors);
}

void tree_error(Tree* t, TreeError error) {
  _innermost(t)->has_errors = true;
  darray_push(t->open_errors, error);
}

TreeError* tree_last_error(Tree* t) {
  size_t size = darray_size(t->open_errors);
  return size > _innermost(t)->error_at ? &t->open_errors[size - 1] : NULL;
}

TreeScope* tree_scope(Tree* t) { return &_innermost(t)->scope; }

int32_t tree_reuse(Tree* t, TreeChild child) {
  TreePiece piece = tree_piece(t, child.piece_at);
  int32_t end = child.start + piece.size;
  _refer(t, child, end, piece.has_errors);
  return end;
}

// --- Read finished pieces ---

uint32_t tree_read_varint(const Tree* t, uint32_t* at) {
  uint32_t value = 0;
  for (int32_t shift = 0;; shift += 7) {
    uint8_t byte = t->bytes.data[(*at)++];
    value |= (uint32_t)(byte & 127) << shift;
    if (byte < 128) {
      return value;
    }
  }
}

uint32_t tree_read_backward_varint(const Tree* t, uint32_t* at) {
  uint32_t value = 0;
  for (int32_t shift = 0;; shift += 7) {
    uint8_t byte = t->bytes.data[--*at];
    value |= (uint32_t)(byte & 127) << shift;
    if (byte < 128) {
      return value;
    }
  }
}

static TreeChild _read_reference(const Tree* t, uint32_t* at, int32_t from) {
  TreeChild child;
  child.start = (int32_t)((uint32_t)from + tree_read_varint(t, at));
  memcpy(&child.piece_at, t->bytes.data + *at, sizeof(uint32_t));
  *at += (uint32_t)sizeof(uint32_t);
  return child;
}

static TreeError _read_error(const Tree* t, uint32_t* at, int32_t from) {
  TreeError error;
  error.kind = (TreeErrorKind)tree_read_varint(t, at);
  error.scope_id = (int32_t)tree_read_varint(t, at);
  error.scope_start = (int32_t)tree_read_varint(t, at); // from the start of the piece
  error.term_id = (int32_t)tree_read_varint(t, at);
  error.rule_id = (int32_t)tree_read_varint(t, at);
  error.expected = (int32_t)tree_read_varint(t, at);
  error.span.start = (int32_t)((uint32_t)from + tree_read_varint(t, at));
  error.span.end = error.span.start + (int32_t)tree_read_varint(t, at);
  return error;
}

TreeChild tree_main(const Tree* t, uint32_t version) { return _read_reference(t, &version, 0); }

TreePiece tree_piece(const Tree* t, uint32_t piece_at) {
  TreePiece piece = {.children_end = piece_at};
  uint32_t record_size = tree_read_backward_varint(t, &piece.children_end);
  piece.size = (int32_t)(tree_read_varint(t, &piece_at) >> 1);

  uint32_t at = piece.children_end - record_size;
  uint32_t flags = tree_read_varint(t, &at);
  piece.has_errors = flags & HAS_ERRORS;
  piece.scope.is_reusable = flags & IS_REUSABLE;
  piece.scope.scope_id = (int32_t)tree_read_varint(t, &at);
  piece.scope.leader_size = (int32_t)tree_read_varint(t, &at);
  piece.scope.body_bytesize = (int32_t)tree_read_varint(t, &at);
  piece.scope.over = (int32_t)tree_read_varint(t, &at);
  if (flags & HAS_STATES) {
    piece.scope.start_state = (int32_t)tree_read_varint(t, &at);
    piece.scope.end_state = (int32_t)tree_read_varint(t, &at);
  }
  piece.error_size = flags & HAS_OWN_ERRORS ? tree_read_varint(t, &at) : 0;
  piece.errors_at = at;
  for (uint32_t i = 0; i < piece.error_size; i++) {
    _read_error(t, &at, 0);
  }
  piece.children_at = at;
  return piece;
}

void tree_next_child(const Tree* t, TreeChildren* c) {
  c->has_child = c->at < c->end;
  if (c->has_child) {
    c->child = _read_reference(t, &c->at, c->child.start);
  }
}

TreeChildren tree_children(const Tree* t, const TreePiece* piece, int32_t start) {
  TreeChildren c = {.at = piece->children_at, .end = piece->children_end, .child.start = start};
  tree_next_child(t, &c);
  return c;
}

typedef struct {
  int32_t start;
  TreeChildren children;
  uint32_t errors_at;
  uint32_t error_size; // left, `error` included
  TreeError error;
} ErrorFrame;

static ErrorFrame _error_frame(const Tree* t, TreeChild child) {
  TreePiece piece = tree_piece(t, child.piece_at);
  ErrorFrame f = {.start = child.start, .errors_at = piece.errors_at, .error_size = piece.error_size};
  if (piece.has_errors) {
    f.children = tree_children(t, &piece, child.start);
  }
  if (f.error_size) {
    f.error = _read_error(t, &f.errors_at, child.start);
  }
  return f;
}

TreeErrors tree_errors(const Tree* t, uint32_t version) {
  TreeErrors errors = darray_new(sizeof(TreeError), 0);
  ErrorFrame* stack = darray_new(sizeof(ErrorFrame), 0);
  ErrorFrame main = _error_frame(t, tree_main(t, version));
  darray_push(stack, main);
  while (darray_size(stack)) {
    ErrorFrame* f = &stack[darray_size(stack) - 1];
    if (f->error_size && (!f->children.has_child || f->error.span.start <= f->children.child.start)) {
      f->error.scope_start += f->start;
      darray_push(errors, f->error);
      if (--f->error_size) {
        f->error = _read_error(t, &f->errors_at, f->error.span.start);
      }
    } else if (f->children.has_child) {
      TreeChild child = f->children.child;
      tree_next_child(t, &f->children);
      ErrorFrame inner = _error_frame(t, child);
      darray_push(stack, inner);
    } else {
      stack = darray_grow(stack, darray_size(stack) - 1);
    }
  }
  darray_del(stack);
  return errors;
}
