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
  aut_transition(a1, (TransitionDef){0, 1, 'a', 'a'}, (DebugInfo){1, 1});
  aut_transition(a1, (TransitionDef){0, 2, 'b', 'b'}, (DebugInfo){1, 5});
  aut_transition(a1, (TransitionDef){1, 3, 'c', 'c'}, (DebugInfo){2, 1});
  aut_action(a1, 3, 1);
  aut_transition(a1, (TransitionDef){2, 4, 'c', 'c'}, (DebugInfo){2, 5});
  aut_action(a1, 4, 1);
  int32_t unoptimized = aut_dfa_nstates(a1);
  aut_del(a1);

  Aut* a2 = aut_new();
  aut_transition(a2, (TransitionDef){0, 1, 'a', 'a'}, (DebugInfo){1, 1});
  aut_transition(a2, (TransitionDef){0, 2, 'b', 'b'}, (DebugInfo){1, 5});
  aut_transition(a2, (TransitionDef){1, 3, 'c', 'c'}, (DebugInfo){2, 1});
  aut_action(a2, 3, 1);
  aut_transition(a2, (TransitionDef){2, 4, 'c', 'c'}, (DebugInfo){2, 5});
  aut_action(a2, 4, 1);
  aut_optimize(a2);
  int32_t optimized = aut_dfa_nstates(a2);
  aut_del(a2);

  assert(optimized < unoptimized);
}

// action of the last transition after feeding input; 0 if rejected
static int32_t _match(Aut* a, const char* input) {
  int32_t state = 0;
  int32_t action = 0;
  for (const char* p = input; *p; p++) {
    DfaTrans* hit = NULL;
    for (size_t i = 0; i < darray_size(a->dfa_trans); i++) {
      DfaTrans* t = &a->dfa_trans[i];
      if (t->from == state && t->cp_start <= *p && *p <= t->cp_end) {
        hit = t;
        break;
      }
    }
    if (!hit) {
      return 0;
    }
    state = hit->to;
    action = hit->action_id;
  }
  return action;
}

TEST(test_backward) {
  // /ab*c/ with epsilons: 0 -a-> 1, 1 ~> 2 -b-> 3 ~> 1, 1 -c-> 4
  Aut* a = aut_new();
  aut_transition(a, (TransitionDef){0, 1, 'a', 'a'}, (DebugInfo){0});
  aut_epsilon(a, 1, 2);
  aut_transition(a, (TransitionDef){2, 3, 'b', 'b'}, (DebugInfo){0});
  aut_epsilon(a, 3, 1);
  aut_transition(a, (TransitionDef){1, 4, 'c', 'c'}, (DebugInfo){0});
  aut_action(a, 4, 7);
  aut_optimize(a);
  assert(_match(a, "abbc") == 7);

  aut_backward(a);
  aut_optimize(a);
  assert(_match(a, "cbba") > 0);
  assert(_match(a, "ca") > 0);
  assert(_match(a, "abbc") == 0);
  assert(_match(a, "cbb") == 0);
  aut_del(a);
}

int main(void) {
  printf("test_aut:\n");
  RUN(test_lifecycle);
  RUN(test_optimize_reduces_states);
  RUN(test_backward);
  printf("all ok\n");
  return 0;
}
