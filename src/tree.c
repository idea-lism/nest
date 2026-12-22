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
  OpenPiece piece = {.node_at = (uint32_t)darray_size(t->open_nodes), .outer_end = t->end};
  darray_push(t->open_pieces, piece);
  _open_node(t, start, choice_bytesize);
}

void tree_drop(Tree* t) {
  OpenPiece piece = t->open_pieces[darray_size(t->open_pieces) - 1];
  t->open_nodes = darray_grow(t->open_nodes, (size_t)piece.node_at + 1);
  t->open.size = t->open_nodes[piece.node_at].at;
}

void tree_close(Tree* t, int32_t end, bool has_failed) {
  size_t last = darray_size(t->open_pieces) - 1;
  OpenPiece piece = t->open_pieces[last];
  t->open_pieces = darray_grow(t->open_pieces, last);
  OpenNode node = _pop_node(t);

  uint32_t piece_at = t->bytes.size;
  _varint(&t->bytes, (uint32_t)(end - node.start) << 1 | has_failed);
  _append(&t->bytes, t->open.data + node.at, t->open.size - node.at);
  t->open.size = node.at;

  TreeBuffer* outer = &t->open;
  t->end = piece.outer_end;
  if (last == 0) {
    outer = &t->bytes;
    t->end = 0;
    t->root = t->bytes.size;
  }
  _varint(outer, (uint32_t)node.start - (uint32_t)t->end);
  _append(outer, &piece_at, sizeof(uint32_t));
  t->end = end;
}
