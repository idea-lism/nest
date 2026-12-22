#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  int32_t start; // codepoint offsets
  int32_t end;
} Span;

typedef struct {
  uint32_t size_at; // where the node's size goes
  int32_t start;
} OpenNode;
typedef OpenNode* OpenNodes;

typedef struct {
  uint8_t* bytes; // darray, NULL after tree_fail
  uint32_t size;
  int32_t end; // of the previous sibling, or the parent's start
  OpenNodes open_nodes;
} Tree;

Tree* tree_new(void);
void tree_del(Tree* t);

// Discard the tree. Later writes do nothing.
void tree_fail(Tree* t);

void tree_token(Tree* t, Span span);
void tree_enter(Tree* t, int32_t start, uint32_t choice_bytesize);
void tree_leave(Tree* t, int32_t end);

// On the innermost open node.
void tree_choose(Tree* t, uint32_t bit_offset, uint32_t choice);
void tree_drop_children(Tree* t);
