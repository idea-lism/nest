// What is written can be read back, for numbers of any size. Nodes are tested by test_ll_parser and test_tree_gen.
#include "../src/darray.h"
#include "../src/tree.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

// Around each change of the length of a varint
static const int32_t NUMBERS[] = {0, 1, 127, 128, 16383, 16384, 2097151, 2097152, 268435455, 268435456, 0x3ffffff0};
#define NUMBER_SIZE (sizeof(NUMBERS) / sizeof(NUMBERS[0]))

static void _expect_scope(TreeScope actual, TreeScope expected) {
  assert(actual.scope_id == expected.scope_id && actual.leader_size == expected.leader_size);
  assert(actual.body_bytesize == expected.body_bytesize && actual.over == expected.over);
  assert(actual.start_state == expected.start_state && actual.end_state == expected.end_state);
  assert(actual.is_reusable == expected.is_reusable);
}

static void test_scopes(void) {
  for (size_t i = 0; i < NUMBER_SIZE; i++) {
    int32_t n = NUMBERS[i];
    TreeScope outer = {.scope_id = 1, .leader_size = n, .body_bytesize = n, .over = n, .is_reusable = i % 2};
    TreeScope inner = {.scope_id = n, .start_state = -n, .end_state = n};
    Tree* t = tree_new();
    tree_open(t, n, 0);
    *tree_scope(t) = outer;
    tree_open(t, n + 5, 0);
    *tree_scope(t) = inner;
    tree_close(t, n + 7, false);
    tree_open(t, 2 * n + 7, 0);
    *tree_scope(t) = inner;
    tree_close(t, 2 * n + 7, true);
    tree_close(t, 2 * n + 9, false);

    TreeChild main = tree_main(t, t->root);
    TreePiece piece = tree_piece(t, main.piece_at);
    assert(main.start == n && piece.size == n + 9 && !piece.has_errors && !piece.error_size);
    _expect_scope(piece.scope, outer);
    TreeChildren children = tree_children(t, &piece, main.start);
    assert(children.has_child && children.child.start == n + 5);
    TreePiece first = tree_piece(t, children.child.piece_at);
    assert(first.size == 2);
    _expect_scope(first.scope, inner);
    tree_next_child(t, &children);
    assert(children.has_child && children.child.start == 2 * n + 7);
    assert(tree_piece(t, children.child.piece_at).size == 0);
    tree_next_child(t, &children);
    assert(!children.has_child);
    tree_del(t);
  }
}

static void _expect_errors(const Tree* t, uint32_t version, const TreeError* expected, size_t size) {
  TreeErrors errors = tree_errors(t, version);
  assert(darray_size(errors) == size);
  for (size_t i = 0; i < size; i++) {
    TreeError a = errors[i];
    TreeError e = expected[i];
    assert(a.kind == e.kind && a.scope_id == e.scope_id && a.scope_start == e.scope_start && a.term_id == e.term_id);
    assert(a.rule_id == e.rule_id && a.expected == e.expected);
    assert(a.span.start == e.span.start && a.span.end == e.span.end);
  }
  darray_del(errors);
}

// Of all kinds, in front of, inside and behind a child scope. A later version refers to the child, somewhere else.
static void test_errors(void) {
  for (size_t i = 0; i < NUMBER_SIZE; i++) {
    int32_t n = NUMBERS[i];
    const TreeError errors[] = {
        {TREE_SKIPPED, 1, 0, 0, 0, 0, {0, n}},
        {TREE_REJECTED, 2, n + 1, n, n, -n, {n + 1, n + 1}},
        {TREE_UNCLOSED, 3, n + 2, 0, 0, 0, {n + 2, n + 2}}, // of a scope without a piece
        {TREE_REJECTED, 1, 0, 0, 0, n, {2 * n + 3, 2 * n + 4}},
    };
    Tree* t = tree_new();
    tree_open(t, 0, 0);
    assert(!tree_last_error(t));
    tree_error(t, errors[0]);
    tree_open(t, n + 1, 0);
    assert(!tree_last_error(t)); // of the innermost scope only
    tree_error(t, errors[1]);
    tree_error(t, errors[2]);
    assert(tree_last_error(t)->kind == TREE_UNCLOSED);
    tree_close(t, n + 2, true);
    assert(tree_last_error(t)->kind == TREE_SKIPPED);
    tree_error(t, errors[3]);
    tree_close(t, 2 * n + 4, true);
    uint32_t version = t->root;
    _expect_errors(t, version, errors, 4);

    TreePiece piece = tree_piece(t, tree_main(t, version).piece_at);
    assert(piece.has_errors && piece.error_size == 2);
    TreeChild child = tree_children(t, &piece, 0).child;
    tree_open(t, 0, 0);
    child.start = 3;
    assert(tree_reuse(t, child) == 4);
    tree_close(t, 9, false);
    const TreeError moved[] = {{TREE_REJECTED, 2, 3, n, n, -n, {3, 3}}, {TREE_UNCLOSED, 3, 4, 0, 0, 0, {4, 4}}};
    _expect_errors(t, t->root, moved, 2);
    _expect_errors(t, version, errors, 4); // the old one stays
    tree_del(t);
  }
}

int main(void) {
  printf("test_tree:\n");
  RUN(test_scopes);
  RUN(test_errors);
  printf("all ok\n");
  return 0;
}
