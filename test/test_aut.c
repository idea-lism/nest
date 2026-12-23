#include "../src/aut.c" // walks the DFA internals
#include <assert.h>
#include <stdio.h>

#define TEST(name) static void name(void)
#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

TEST(test_lifecycle) {
  Aut* a = aut_new();
  assert(a);
  aut_del(a);
}

TEST(test_optimize_reduces_states) {
  Aut* a1 = aut_new();
  aut_transition(a1, (TransitionDef){0, 1, 'a', 'a'});
  aut_transition(a1, (TransitionDef){0, 2, 'b', 'b'});
  aut_transition(a1, (TransitionDef){1, 3, 'c', 'c'});
  aut_action(a1, 3, 1);
  aut_transition(a1, (TransitionDef){2, 4, 'c', 'c'});
  aut_action(a1, 4, 1);
  int32_t unoptimized = aut_dfa_state_size(a1);
  aut_del(a1);

  Aut* a2 = aut_new();
  aut_transition(a2, (TransitionDef){0, 1, 'a', 'a'});
  aut_transition(a2, (TransitionDef){0, 2, 'b', 'b'});
  aut_transition(a2, (TransitionDef){1, 3, 'c', 'c'});
  aut_action(a2, 3, 1);
  aut_transition(a2, (TransitionDef){2, 4, 'c', 'c'});
  aut_action(a2, 4, 1);
  aut_optimize(a2);
  int32_t optimized = aut_dfa_state_size(a2);
  aut_del(a2);

  assert(optimized < unoptimized);
}

// Accept after feeding all of input; empty if the DFA gets stuck.
static Accept _dfa_match(Aut* a, const char* input) {
  int32_t state = 0;
  Accept accept = a->initial_accept;
  for (const char* p = input; *p; p++) {
    DfaTrans* hit = NULL;
    for (size_t i = 0; i < darray_size(a->dfa_trans); i++) {
      DfaTrans* t = &a->dfa_trans[i];
      if (t->from == state && t->cp_start <= *p && *p <= t->cp_end) {
        assert(!hit); // deterministic
        hit = t;
      }
    }
    if (!hit) {
      return (Accept){0};
    }
    state = hit->to;
    accept = hit->accept;
  }
  return accept;
}

static void _assert_actions(Aut* a, const char* input, const int32_t* expected, size_t expected_size) {
  Accept accept = _dfa_match(a, input);
  size_t size = 0;
  for (int32_t bit = 0; bit < AUT_MAX_CONDITIONALS; bit++) {
    if (accept.conditionals >> bit & 1) {
      assert(size < expected_size && a->conditional_actions[bit] == expected[size]);
      size++;
    }
  }
  if (accept.action_id) {
    assert(size < expected_size && accept.action_id == expected[size]);
    size++;
  }
  assert(size == expected_size);
}

#define ASSERT_ACTIONS(a, input, ...)                                                                                  \
  _assert_actions(a, input, (int32_t[]){__VA_ARGS__}, sizeof((int32_t[]){__VA_ARGS__}) / sizeof(int32_t))

// 'a' accepts every given action, each on its own NFA state
static Aut* _overlapping(const int32_t* actions, int32_t action_size) {
  Aut* a = aut_new();
  for (int32_t i = 0; i < action_size; i++) {
    aut_transition(a, (TransitionDef){0, i + 1, 'a', 'a'});
    aut_action(a, i + 1, actions[i]);
  }
  return a;
}

// No transitions, no actions: one state, which accepts nothing. Merged, it stays apart from its neighbours.
TEST(test_empty) {
  Aut* a = aut_new();
  assert(aut_dfa_state_size(a) == 1);
  aut_optimize(a);
  assert(aut_dfa_state_size(a) == 1);
  assert(!_dfa_match(a, "").action_id);
  Aut* b = _overlapping((int32_t[]){1}, 1);
  aut_optimize(b);
  MergedAut merged = aut_merge((AutInput[]){{a, NULL}, {b, NULL}, {a, NULL}}, 3);
  assert(merged.starts[0].state == merged.starts[2].state && merged.starts[0].state != merged.starts[1].state);
  aut_merged_free(&merged);
  aut_del(a);
  aut_del(b);
}

// 0 is no action, and codepoints can be any
TEST(test_actions_and_ranges) {
  Aut* a = aut_new();
  aut_transition(a, (TransitionDef){0, 1, 0x4e00, 0x4e0f});
  aut_transition(a, (TransitionDef){0, 1, 0x4e10, 0x10ffff});
  aut_transition(a, (TransitionDef){0, 2, 'a', 'a'});
  aut_action(a, 1, 3);
  aut_action(a, 2, 0);
  aut_optimize(a);
  assert(darray_size(a->dfa_trans) == 2); // the adjacent ranges are one
  assert(a->dfa_trans[1].cp_start == 0x4e00 && a->dfa_trans[1].cp_end == 0x10ffff);
  assert(!_dfa_match(a, "a").action_id);
  aut_del(a);
}

TEST(test_min_rule) {
  Aut* a = _overlapping((int32_t[]){3, 1, 2}, 3);
  aut_optimize(a);
  ASSERT_ACTIONS(a, "a", 1);
  aut_del(a);
}

TEST(test_conditional_keeps_fallbacks) {
  Aut* a = _overlapping((int32_t[]){4, 2, 3, 1, 2}, 5);
  aut_conditional(a, 1);
  aut_conditional(a, 2);
  aut_optimize(a);
  ASSERT_ACTIONS(a, "a", 1, 2, 3); // sorted, deduplicated, cut at the first unconditional
  aut_del(a);
}

TEST(test_all_conditional) {
  Aut* a = _overlapping((int32_t[]){2, 1}, 2);
  aut_conditional(a, 1);
  aut_conditional(a, 2);
  aut_optimize(a);
  ASSERT_ACTIONS(a, "a", 1, 2);
  aut_del(a);
}

TEST(test_max_conditionals) {
  int32_t actions[AUT_MAX_CONDITIONALS + 1];
  for (int32_t i = 0; i <= AUT_MAX_CONDITIONALS; i++) {
    actions[i] = 1000 + i; // ids are not limited, only their count
  }
  Aut* a = _overlapping(actions, AUT_MAX_CONDITIONALS + 1);
  for (int32_t i = AUT_MAX_CONDITIONALS - 1; i >= 0; i--) {
    aut_conditional(a, actions[i]);
    aut_conditional(a, actions[i]); // marking twice takes one bit
  }
  aut_optimize(a);
  _assert_actions(a, "a", actions, AUT_MAX_CONDITIONALS + 1);
  aut_del(a);
}

TEST(test_empty_match) {
  Aut* a = aut_new();
  aut_transition(a, (TransitionDef){0, 1, 'a', 'a'});
  aut_epsilon(a, 0, 2);
  aut_action(a, 1, 3);
  aut_action(a, 2, 1);
  aut_action(a, 0, 2);
  aut_conditional(a, 1);
  aut_optimize(a);
  ASSERT_ACTIONS(a, "", 1, 2);
  ASSERT_ACTIONS(a, "a", 3);
  aut_del(a);
}

TEST(test_only_empty_match) {
  Aut* a = aut_new();
  aut_action(a, 0, 1);
  aut_optimize(a);
  ASSERT_ACTIONS(a, "", 1);
  aut_del(a);
}

// 0 -a-> 1 -c-> 3 [1]
// 0 -b-> 2 -c-> 4 [1] and 5 [2]
static int32_t _nstates_with_shadowed_action(bool conditional) {
  Aut* a = aut_new();
  aut_transition(a, (TransitionDef){0, 1, 'a', 'a'});
  aut_transition(a, (TransitionDef){0, 2, 'b', 'b'});
  aut_transition(a, (TransitionDef){1, 3, 'c', 'c'});
  aut_transition(a, (TransitionDef){2, 4, 'c', 'c'});
  aut_transition(a, (TransitionDef){2, 5, 'c', 'c'});
  aut_action(a, 3, 1);
  aut_action(a, 4, 1);
  aut_action(a, 5, 2);
  if (conditional) {
    aut_conditional(a, 1);
  }
  aut_optimize(a);
  int32_t state_size = aut_dfa_state_size(a);
  aut_del(a);
  return state_size;
}

TEST(test_only_reachable_fallbacks_block_merging) {
  assert(_nstates_with_shadowed_action(false) + 1 == _nstates_with_shadowed_action(true));
}

#define FUZZ_STATES 6
#define FUZZ_ACTIONS 4
#define FUZZ_INPUT_SIZE 5

typedef struct {
  TransitionDef trans[10];
  int32_t eps[3][2];
  int32_t actions[5][2];
  bool conditional[FUZZ_ACTIONS + 1];
} FuzzNfa;

static uint32_t _rand(uint32_t* seed, uint32_t bound) {
  *seed = *seed * 1103515245u + 12345u;
  return (*seed >> 16) % bound;
}

static FuzzNfa _fuzz_nfa(uint32_t* seed) {
  FuzzNfa n = {0};
  for (size_t i = 0; i < 10; i++) {
    int32_t start = 'a' + (int32_t)_rand(seed, 3);
    int32_t end = start + (int32_t)_rand(seed, (uint32_t)('d' - start));
    n.trans[i] = (TransitionDef){(int32_t)_rand(seed, FUZZ_STATES), (int32_t)_rand(seed, FUZZ_STATES), start, end};
  }
  for (size_t i = 0; i < 3; i++) {
    n.eps[i][0] = (int32_t)_rand(seed, FUZZ_STATES);
    n.eps[i][1] = (int32_t)_rand(seed, FUZZ_STATES);
  }
  for (size_t i = 0; i < 5; i++) {
    n.actions[i][0] = (int32_t)_rand(seed, FUZZ_STATES);
    n.actions[i][1] = 1 + (int32_t)_rand(seed, FUZZ_ACTIONS);
  }
  for (size_t i = 1; i <= FUZZ_ACTIONS; i++) {
    n.conditional[i] = _rand(seed, 2);
  }
  return n;
}

static Aut* _fuzz_aut(const FuzzNfa* n) {
  Aut* a = aut_new();
  for (size_t i = 0; i < 10; i++) {
    aut_transition(a, n->trans[i]);
  }
  for (size_t i = 0; i < 3; i++) {
    aut_epsilon(a, n->eps[i][0], n->eps[i][1]);
  }
  for (size_t i = 0; i < 5; i++) {
    aut_action(a, n->actions[i][0], n->actions[i][1]);
  }
  for (int32_t i = 1; i <= FUZZ_ACTIONS; i++) {
    if (n->conditional[i]) {
      aut_conditional(a, i);
    }
  }
  return a;
}

static uint32_t _fuzz_closure(const FuzzNfa* n, uint32_t states) {
  for (size_t round = 0; round < 3; round++) {
    for (size_t i = 0; i < 3; i++) {
      if (states >> n->eps[i][0] & 1) {
        states |= 1u << n->eps[i][1];
      }
    }
  }
  return states;
}

// Reference matcher: simulate the NFA with a bitmask, apply MIN-RULE literally.
static size_t _fuzz_expected(const FuzzNfa* n, const char* input, int32_t* out) {
  uint32_t states = _fuzz_closure(n, 1);
  for (const char* p = input; *p; p++) {
    uint32_t next = 0;
    for (size_t i = 0; i < 10; i++) {
      const TransitionDef* t = &n->trans[i];
      if ((states >> t->from_state_id & 1) && t->cp_start <= *p && *p <= t->cp_end_inclusive) {
        next |= 1u << t->to_state_id;
      }
    }
    states = _fuzz_closure(n, next);
  }
  size_t size = 0;
  for (int32_t id = 1; id <= FUZZ_ACTIONS; id++) {
    bool present = false;
    for (size_t i = 0; i < 5; i++) {
      present |= n->actions[i][1] == id && (states >> n->actions[i][0] & 1);
    }
    if (present) {
      out[size++] = id;
      if (!n->conditional[id]) {
        break;
      }
    }
  }
  return size;
}

// PRESERVING-RULE: every input over {a,b,c} up to FUZZ_INPUT_SIZE gives the NFA's list
static void _fuzz_check(Aut* a, const FuzzNfa* n) {
  for (int32_t size = 0, count = 1; size <= FUZZ_INPUT_SIZE; size++, count *= 3) {
    for (int32_t code = 0; code < count; code++) {
      char input[FUZZ_INPUT_SIZE + 1] = {0};
      for (int32_t i = 0, rest = code; i < size; i++, rest /= 3) {
        input[i] = (char)('a' + rest % 3);
      }
      int32_t expected[FUZZ_ACTIONS];
      size_t expected_size = _fuzz_expected(n, input, expected);
      _assert_actions(a, input, expected, expected_size);
    }
  }
}

TEST(test_preserves_accepts) {
  uint32_t seed = 1;
  for (int32_t round = 0; round < 500; round++) {
    FuzzNfa n = _fuzz_nfa(&seed);
    Aut* a = _fuzz_aut(&n);
    aut_dfa_state_size(a); // determinize only
    _fuzz_check(a, &n);
    aut_optimize(a);
    _fuzz_check(a, &n);
    aut_del(a);
  }
}

// The same language, but the states of an odd and of an even number of steps are different ones.
static Aut* _unrolled_aut(const FuzzNfa* n) {
  Aut* a = _fuzz_aut(n);
  for (size_t i = 0; i < 10; i++) {
    TransitionDef t = n->trans[i];
    aut_transition(a, (TransitionDef){t.from_state_id, t.to_state_id + FUZZ_STATES, t.cp_start, t.cp_end_inclusive});
    aut_transition(a, (TransitionDef){t.from_state_id + FUZZ_STATES, t.to_state_id, t.cp_start, t.cp_end_inclusive});
  }
  for (size_t i = 0; i < 3; i++) {
    aut_epsilon(a, n->eps[i][0] + FUZZ_STATES, n->eps[i][1] + FUZZ_STATES);
  }
  for (size_t i = 0; i < 5; i++) {
    aut_action(a, n->actions[i][0] + FUZZ_STATES, n->actions[i][1]);
  }
  return a;
}

// The automaton of one input, with the action ids of `list`: accept ids stand for them.
static void _merged_check(MergedAut* merged, int32_t input, const FuzzNfa* n, const int32_t* action_ids) {
  for (int32_t code = 0; code < 243; code++) { // inputs of 5 letters, prefixes included
    char text[FUZZ_INPUT_SIZE + 1] = {0};
    int32_t state = merged->starts[input].state;
    int32_t accept_id = merged->starts[input].accept_id;
    for (int32_t i = 0, rest = code;; i++, rest /= 3) {
      int32_t expected[FUZZ_ACTIONS + 1];
      size_t size = _fuzz_expected(n, text, expected);
      if (!size || n->conditional[expected[size - 1]]) {
        expected[size++] = 0;
      }
      int32_t* actual = merged->accepts.numbers + merged->accepts.starts[accept_id];
      assert((size_t)(merged->accepts.starts[accept_id + 1] - merged->accepts.starts[accept_id]) == size);
      for (size_t j = 0; j < size; j++) {
        assert(actual[j] == action_ids[expected[j]]);
      }
      if (i == FUZZ_INPUT_SIZE) {
        break;
      }
      text[i] = (char)('a' + rest % 3);
      DfaTrans* next = NULL;
      for (size_t j = 0; j < darray_size(merged->aut->dfa_trans); j++) {
        DfaTrans* t = &merged->aut->dfa_trans[j];
        next = t->from == state && t->cp_start <= text[i] && text[i] <= t->cp_end ? t : next;
      }
      if (!next) {
        assert(!_fuzz_expected(n, text, expected));
        break;
      }
      state = next->to;
      accept_id = next->accept.action_id;
    }
  }
}

TEST(test_merge) {
  uint32_t seed = 7;
  const int32_t ids[] = {0, 9, 3, 7, 5}; // not in the order of the actions
  const int32_t other_ids[] = {0, 1, 3, 2, 4};
  int32_t shared = 0;
  for (int32_t round = 0; round < 300; round++) {
    FuzzNfa n[] = {_fuzz_nfa(&seed), _fuzz_nfa(&seed)};
    AutInput inputs[] = {
        {_fuzz_aut(&n[0]), ids}, {_unrolled_aut(&n[0]), ids}, {_fuzz_aut(&n[0]), other_ids}, {_fuzz_aut(&n[1]), ids}};
    int32_t state_size = 0;
    for (size_t i = 0; i < 4; i++) {
      aut_optimize(inputs[i].aut);
      state_size += i == 1 ? 0 : aut_dfa_state_size(inputs[i].aut);
    }
    MergedAut merged = aut_merge(inputs, 4);
    assert(merged.starts[0].state == merged.starts[1].state); // the same language, so nothing is left of the other one
    assert(aut_dfa_state_size(merged.aut) <= state_size);
    shared += aut_dfa_state_size(merged.aut) < state_size;
    _merged_check(&merged, 0, &n[0], ids);
    _merged_check(&merged, 1, &n[0], ids);
    _merged_check(&merged, 2, &n[0], other_ids);
    _merged_check(&merged, 3, &n[1], ids);
    aut_merged_free(&merged);
    for (size_t i = 0; i < 4; i++) {
      aut_del(inputs[i].aut);
    }
  }
  assert(shared > 100);
}

int main(void) {
  printf("test_aut:\n");
  RUN(test_lifecycle);
  RUN(test_optimize_reduces_states);
  RUN(test_empty);
  RUN(test_actions_and_ranges);
  RUN(test_min_rule);
  RUN(test_conditional_keeps_fallbacks);
  RUN(test_all_conditional);
  RUN(test_max_conditionals);
  RUN(test_empty_match);
  RUN(test_only_empty_match);
  RUN(test_only_reachable_fallbacks_block_merging);
  RUN(test_preserves_accepts);
  RUN(test_merge);
  printf("all ok\n");
  return 0;
}
