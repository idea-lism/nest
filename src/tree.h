#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  int32_t start; // codepoint offsets
  int32_t end;
} Span;

typedef struct {
  uint8_t* data; // darray, the first `size` bytes are in use
  uint32_t size;
} TreeBuffer;

typedef struct {
  uint32_t at; // of its choices in Tree.open
  int32_t start;
} OpenNode;
typedef OpenNode* OpenNodes;

typedef struct {
  uint32_t node_at; // the scope's own node in Tree.open_nodes
  int32_t outer_end;
} OpenPiece;
typedef OpenPiece* OpenPieces;

typedef struct Tree {
  TreeBuffer bytes; // finished pieces, one per scope: never changed
  uint32_t root;    // the last finished version
  TreeBuffer open;  // unfinished pieces, the innermost one on top
  int32_t end;      // of the previous sibling, or the parent's start
  OpenNodes open_nodes;
  OpenPieces open_pieces;
} Tree;

Tree* tree_new(void);
void tree_del(Tree* t);

void tree_token(Tree* t, Span span);
void tree_enter(Tree* t, int32_t start, uint32_t choice_bytesize);
void tree_leave(Tree* t, int32_t end);
void tree_choose(Tree* t, uint32_t bit_offset, uint32_t choice); // in the innermost node

// A scope: its own piece, and a reference to it in the enclosing one, or a new root.
void tree_open(Tree* t, int32_t start, uint32_t choice_bytesize);
void tree_drop(Tree* t); // what the innermost scope has so far
void tree_close(Tree* t, int32_t end, bool has_failed);
