#include "tree.h"
#include "darray.h"
#include "xmalloc.h"

#include <string.h>

#define MAX_VARINT_BYTESIZE 5

Tree* tree_new(void) {
  Tree* t = XCALLOC(1, sizeof(Tree));
  t->bytes = darray_new(sizeof(uint8_t), 64);
  t->open_nodes = darray_new(sizeof(OpenNode), 0);
  return t;
}

void tree_del(Tree* t) {
  if (!t) {
    return;
  }
  darray_del(t->bytes);
  darray_del(t->open_nodes);
  XFREE(t);
}

void tree_fail(Tree* t) {
  darray_del(t->bytes);
  t->bytes = NULL;
  t->size = 0;
}

static void _reserve(Tree* t, uint32_t bytesize) {
  if (t->size + bytesize > darray_size(t->bytes)) {
    t->bytes = darray_grow(t->bytes, ((size_t)t->size + bytesize) * 2);
  }
}

static void _varint(Tree* t, uint32_t value) {
  for (; value > 127; value >>= 7) {
    t->bytes[t->size++] = (uint8_t)(value | 128);
  }
  t->bytes[t->size++] = (uint8_t)value;
}

// Decoded from its last byte back to its first one.
static void _backward_varint(Tree* t, uint32_t value) {
  uint32_t shift = 0;
  while (value >> shift > 127) {
    shift += 7;
  }
  t->bytes[t->size++] = (uint8_t)(value >> shift);
  while (shift) {
    shift -= 7;
    t->bytes[t->size++] = (uint8_t)(value >> shift | 128);
  }
}

// Tokens may share a match, then the gap is negative and wraps.
static void _gap(Tree* t, int32_t start) { _varint(t, (uint32_t)start - (uint32_t)t->end); }

void tree_token(Tree* t, Span span) {
  if (!t->bytes) {
    return;
  }
  _reserve(t, 2 * MAX_VARINT_BYTESIZE);
  _gap(t, span.start);
  _varint(t, (uint32_t)(span.end - span.start));
  t->end = span.end;
}

void tree_enter(Tree* t, int32_t start, uint32_t choice_bytesize) {
  if (!t->bytes) {
    return;
  }
  _reserve(t, MAX_VARINT_BYTESIZE + sizeof(uint32_t) + choice_bytesize);
  _gap(t, start);
  t->end = start;
  OpenNode node = {.size_at = t->size, .start = start};
  darray_push(t->open_nodes, node);
  memset(t->bytes + t->size, 0, sizeof(uint32_t) + choice_bytesize);
  t->size += (uint32_t)sizeof(uint32_t) + choice_bytesize;
}

static OpenNode _innermost(Tree* t) { return t->open_nodes[darray_size(t->open_nodes) - 1]; }

void tree_leave(Tree* t, int32_t end) {
  if (!t->bytes) {
    return;
  }
  OpenNode node = _innermost(t);
  t->open_nodes = darray_grow(t->open_nodes, darray_size(t->open_nodes) - 1);
  t->end = end > node.start ? end : node.start; // an empty node starts at the next token
  _reserve(t, MAX_VARINT_BYTESIZE);
  _backward_varint(t, (uint32_t)(t->end - node.start));
  uint32_t size = t->size - node.size_at - (uint32_t)sizeof(uint32_t);
  memcpy(t->bytes + node.size_at, &size, sizeof(uint32_t));
}

void tree_choose(Tree* t, uint32_t bit_offset, uint32_t choice) {
  if (!t->bytes) {
    return;
  }
  uint8_t* byte = t->bytes + _innermost(t).size_at + sizeof(uint32_t) + bit_offset / 8;
  for (uint64_t bits = (uint64_t)choice << bit_offset % 8; bits; bits >>= 8) {
    *byte++ |= (uint8_t)bits;
  }
}

void tree_drop_children(Tree* t) {
  if (!t->bytes) {
    return;
  }
  t->size = _innermost(t).size_at + (uint32_t)sizeof(uint32_t);
}
