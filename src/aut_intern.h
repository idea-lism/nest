#pragma once

#include "aut.h"
#include "bitset.h"

// The automaton: built by aut.c, turned into code by aut_gen.c.

typedef struct {
  int32_t from;
  int32_t to;
  int32_t cp_start;
  int32_t cp_end;
  int32_t line;
  int32_t col;
} NfaTrans;

typedef struct {
  int32_t from;
  int32_t to;
} EpsTrans;

typedef struct {
  int32_t state;
  int32_t action_id;
} NfaAction;

typedef struct {
  Bitset* nfa_states;
} DfaState;

typedef struct {
  int32_t from;
  int32_t to;
  int32_t cp_start;
  int32_t cp_end;
  Accept accept;
  int32_t line;
  int32_t col;
} DfaTrans;

struct Aut {
  NfaTrans* nfa_trans;
  EpsTrans* eps_trans;
  NfaAction* nfa_actions;
  int32_t* conditional_actions; // ascending; index = bit in Accept.conditionals
  int32_t max_state;
  DfaState* dfa_states;
  DfaTrans* dfa_trans;
  Accept initial_accept; // the empty match, transitions carry the rest

  int optimized;
};
