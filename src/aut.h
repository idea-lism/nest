#pragma once

#include <stdint.h>

typedef struct Aut Aut;

typedef struct {
  int32_t from_state_id;
  int32_t to_state_id;
  int32_t cp_start;
  int32_t cp_end_inclusive;
} TransitionDef;

#define AUT_MAX_CONDITIONALS 64

typedef struct {
  uint64_t conditionals; // bit i: the i-th smallest conditional action id
  int32_t action_id;     // unconditional fallback, 0 = none
} Accept;

Aut* aut_new(void);
void aut_del(Aut* a);
void aut_transition(Aut* a, TransitionDef tdef);
void aut_epsilon(Aut* a, int32_t from_state, int32_t to_state);
void aut_action(Aut* a, int32_t state, int32_t action_id);
void aut_conditional(Aut* a, int32_t action_id);
void aut_optimize(Aut* a);
int32_t aut_dfa_state_size(Aut* a);

typedef struct {
  Aut* aut;                  // optimized
  const int32_t* action_ids; // what its action ids stand for, [0] = 0. NULL = they are fine.
} AutInput;
