#pragma once

#include "aut.h"

#include <stdbool.h>
#include <stddef.h>

// The automaton: built by aut.c, turned into code by aut_gen.c.

typedef struct {
  int32_t from;
  int32_t to;
  int32_t cp_start;
  int32_t cp_end;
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
  int32_t from;
  int32_t to;
  int32_t cp_start;
  int32_t cp_end;
  Accept accept;
} DfaTrans;

typedef int32_t* Numbers;
typedef NfaTrans* NfaTransitions;
typedef EpsTrans* EpsTransitions;
typedef NfaAction* NfaActions;
typedef DfaTrans* DfaTransitions;

struct Aut {
  NfaTransitions nfa_trans;
  EpsTransitions eps_trans;
  NfaActions nfa_actions;
  Numbers conditional_actions; // ascending; index = bit in Accept.conditionals
  int32_t max_state;
  int32_t dfa_state_size;
  DfaTransitions dfa_trans; // by (from, cp_start)
  Accept initial_accept;    // the empty match, transitions carry the rest

  bool is_optimized;
};

// Sets of numbers, each kept once.
typedef struct {
  Numbers numbers; // of all sets
  Numbers starts;  // by set, and the end of the last one
  Numbers slots;   // hash table: 1 + set, 0 = free. Its size is a power of 2.
} Sets;

typedef struct {
  int32_t state;
  int32_t accept_id; // of the empty match
} AutStart;
typedef AutStart* AutStarts;

// Several automata as one, equal states are shared.
typedef struct {
  Aut* aut;         // has accept ids as action ids
  AutStarts starts; // by input
  Sets accepts; // by accept id: the action ids to try in order, the last one is unconditional. {0} = none, its id is 0.
} MergedAut;

// The inputs are optimized.
MergedAut aut_merge(const AutInput* inputs, size_t input_size);
void aut_merged_free(MergedAut* merged);
