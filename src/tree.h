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

typedef enum {
  TREE_REJECTED, // the parser rejects a term
  TREE_SKIPPED,  // the lexer finds no match, or .fail
  TREE_UNCLOSED, // the scope does not accept the end of input
} TreeErrorKind;

typedef struct {
  TreeErrorKind kind;
  int32_t scope_id;
  int32_t scope_start; // of its leader. A scope without a rule has no piece, its errors are in the one around it
  int32_t term_id;     // TREE_REJECTED: 0 = the scope ended too early
  int32_t rule_id;     // TREE_REJECTED: the innermost rule that is not complete, 0 = the one of the scope
  int32_t expected;    // TREE_REJECTED: LlSymbol of a token, scope or rule, 0 = none
  Span span;
} TreeError;
typedef TreeError* TreeErrors;

// What the lexer must know to use a piece again after an edit.
typedef struct {
  int32_t scope_id;
  int32_t leader_size;
  int32_t body_bytesize; // of the text behind the leader
  int32_t over;          // codepoints read past the end
  int32_t start_state;   // of the user's hooks
  int32_t end_state;
  bool is_reusable;
} TreeScope;

typedef struct {
  int32_t start;
  uint32_t piece_at;
} TreeChild;

typedef TreeChild* OpenChildren;

typedef struct {
  uint32_t node_at; // the scope's own node in Tree.open_nodes
  int32_t outer_end;
  uint32_t error_at; // its first one in Tree.open_errors
  uint32_t child_at; // its first one in Tree.open_children
  bool has_errors;   // child scopes included
  TreeScope scope;
} OpenPiece;
typedef OpenPiece* OpenPieces;

typedef struct Tree {
  TreeBuffer bytes; // finished pieces, one per scope: never changed
  uint32_t root;    // the last finished version
  TreeBuffer open;  // unfinished pieces, the innermost one on top
  int32_t end;      // of the previous sibling, or the parent's start
  OpenNodes open_nodes;
  OpenPieces open_pieces;
  TreeErrors open_errors;
  OpenChildren open_children;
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
void tree_error(Tree* t, TreeError error);    // in the innermost scope
TreeError* tree_last_error(Tree* t);          // of the innermost scope, NULL = none
TreeScope* tree_scope(Tree* t);               // of the innermost scope, to fill in
int32_t tree_reuse(Tree* t, TreeChild child); // refer to an old piece, returns its end

// --- Read finished pieces ---

typedef struct {
  TreeScope scope;
  int32_t size; // in codepoints, leader included
  bool has_errors;
  uint32_t error_size; // its own ones
  uint32_t errors_at;
  uint32_t children_at;
  uint32_t children_end;
} TreePiece;

// Child scopes in source order, also those of a failed or `sorry` scope.
typedef struct {
  uint32_t at;
  uint32_t end;
  bool has_child;
  TreeChild child;
} TreeChildren;

TreeChild tree_main(const Tree* t, uint32_t version);
TreePiece tree_piece(const Tree* t, uint32_t piece_at);
TreeChildren tree_children(const Tree* t, const TreePiece* piece, int32_t start); // at the first one
void tree_next_child(const Tree* t, TreeChildren* c);

// All errors of a version in source order. Caller frees the darray.
TreeErrors tree_errors(const Tree* t, uint32_t version);

// `at` moves on, or for the backward one from the end to the start of the number.
uint32_t tree_read_varint(const Tree* t, uint32_t* at);
uint32_t tree_read_backward_varint(const Tree* t, uint32_t* at);
