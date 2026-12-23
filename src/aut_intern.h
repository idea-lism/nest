#pragma once

#include "aut.h"

#include <stddef.h>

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
  int32_t from;
  int32_t to;
  int32_t cp_start;
  int32_t cp_end;
  Accept accept;
} DfaTrans;

struct Aut {
  NfaTrans* nfa_trans;
  EpsTrans* eps_trans;
  NfaAction* nfa_actions;
  int32_t* conditional_actions; // ascending; index = bit in Accept.conditionals
  int32_t max_state;
  int32_t dfa_state_size;
  DfaTrans* dfa_trans;   // darray, by (from, cp_start)
  Accept initial_accept; // the empty match, transitions carry the rest

  int optimized;
};

// Sets of numbers, each kept once.
typedef int32_t* Numbers; // darray
typedef struct {
  Numbers numbers; // of all sets
  Numbers starts;  // by set, and the end of the last one
  Numbers slots;   // hash table: 1 + set, 0 = free. Its size is a power of 2.
} Sets;

typedef struct {
  int32_t state;
  int32_t accept_id; // of the empty match
} AutStart;

// Several automata as one, equal states are shared.
typedef struct {
  Aut* aut;         // has accept ids as action ids
  AutStart* starts; // darray, by input
  Sets accepts; // by accept id: the action ids to try in order, the last one is unconditional. {0} = none, its id is 0.
} MergedAut;

// The inputs are optimized.
MergedAut aut_merge(const AutInput* inputs, size_t input_size);
void aut_merged_free(MergedAut* merged);
