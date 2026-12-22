#include "aut.h"
#include "bitset.h"
#include "darray.h"
#include "xmalloc.h"

#include <assert.h>
#include <string.h>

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

Aut* aut_new(void) {
  Aut* a = XCALLOC(1, sizeof(Aut));
  a->conditional_actions = darray_new(sizeof(int32_t), 0);
  a->max_state = -1;
  return a;
}

void aut_del(Aut* a) {
  if (!a) {
    return;
  }
  darray_del(a->nfa_trans);
  darray_del(a->eps_trans);
  darray_del(a->nfa_actions);
  darray_del(a->conditional_actions);
  for (size_t i = 0; i < darray_size(a->dfa_states); i++) {
    bitset_del(a->dfa_states[i].nfa_states);
  }
  darray_del(a->dfa_states);
  darray_del(a->dfa_trans);
  XFREE(a);
}

static void _track_state(Aut* a, int32_t s) {
  if (s > a->max_state) {
    a->max_state = s;
  }
}

void aut_transition(Aut* a, TransitionDef tdef, DebugInfo di) {
  if (!a->nfa_trans) {
    a->nfa_trans = darray_new(sizeof(NfaTrans), 0);
  }
  darray_push(a->nfa_trans, ((NfaTrans){
                                .from = tdef.from_state_id,
                                .to = tdef.to_state_id,
                                .cp_start = tdef.cp_start,
                                .cp_end = tdef.cp_end_inclusive,
                                .line = di.source_file_line,
                                .col = di.source_file_col,
                            }));
  _track_state(a, tdef.from_state_id);
  _track_state(a, tdef.to_state_id);
}

void aut_epsilon(Aut* a, int32_t from_state, int32_t to_state) {
  if (!a->eps_trans) {
    a->eps_trans = darray_new(sizeof(EpsTrans), 0);
  }
  darray_push(a->eps_trans, ((EpsTrans){from_state, to_state}));
  _track_state(a, from_state);
  _track_state(a, to_state);
}

void aut_action(Aut* a, int32_t state, int32_t action_id) {
  if (action_id == 0) {
    return;
  }
  _track_state(a, state);
  if (!a->nfa_actions) {
    a->nfa_actions = darray_new(sizeof(NfaAction), 0);
  }
  darray_push(a->nfa_actions, ((NfaAction){state, action_id}));
}

static int _cmp_int32(const void* a, const void* b) {
  int32_t x = *(const int32_t*)a;
  int32_t y = *(const int32_t*)b;
  return (x > y) - (x < y);
}

// -1 if the action is unconditional
static int32_t _conditional_bit(Aut* a, int32_t action_id) {
  int32_t* ids = a->conditional_actions;
  int32_t* hit = bsearch(&action_id, ids, darray_size(ids), sizeof(int32_t), _cmp_int32);
  return hit ? (int32_t)(hit - ids) : -1;
}

void aut_conditional(Aut* a, int32_t action_id) {
  if (_conditional_bit(a, action_id) >= 0) {
    return;
  }
  darray_push(a->conditional_actions, action_id);
  size_t size = darray_size(a->conditional_actions);
  assert(size <= AUT_MAX_CONDITIONALS);
  qsort(a->conditional_actions, size, sizeof(int32_t), _cmp_int32);
}

static Bitset* _epsilon_closure(Bitset* states, EpsTrans* eps, int neps, int nstates) {
  Bitset* result = bitset_or(states, states);
  int changed = 1;
  while (changed) {
    changed = 0;
    for (int i = 0; i < neps; i++) {
      uint32_t from = (uint32_t)eps[i].from;
      uint32_t to = (uint32_t)eps[i].to;
      if (from < (uint32_t)nstates && bitset_contains(result, from) && !bitset_contains(result, to)) {
        bitset_add_bit(result, to);
        changed = 1;
      }
    }
  }
  return result;
}

static Accept _accept(Aut* a, Bitset* nfa_states) {
  Accept accept = {0};
  size_t size = darray_size(a->nfa_actions);
  for (size_t i = 0; i < size; i++) {
    NfaAction* n = &a->nfa_actions[i];
    if (bitset_contains(nfa_states, (uint32_t)n->state) && _conditional_bit(a, n->action_id) < 0 &&
        (accept.action_id == 0 || n->action_id < accept.action_id)) {
      accept.action_id = n->action_id;
    }
  }
  // conditionals after the unconditional action can never be chosen
  for (size_t i = 0; i < size; i++) {
    NfaAction* n = &a->nfa_actions[i];
    int32_t bit = _conditional_bit(a, n->action_id);
    if (bit >= 0 && bitset_contains(nfa_states, (uint32_t)n->state) &&
        (accept.action_id == 0 || n->action_id < accept.action_id)) {
      accept.conditionals |= UINT64_C(1) << bit;
    }
  }
  return accept;
}

static bool _accept_equal(Accept x, Accept y) {
  return x.conditionals == y.conditionals && x.action_id == y.action_id;
}

static int _cmp_dfa_trans(const void* a, const void* b) {
  const DfaTrans* x = (const DfaTrans*)a;
  const DfaTrans* y = (const DfaTrans*)b;
  if (x->from != y->from) {
    return (x->from > y->from) - (x->from < y->from);
  }
  return (x->cp_start > y->cp_start) - (x->cp_start < y->cp_start);
}

static void _determinize(Aut* a, Bitset* initial, NfaTrans* nfa, int nnfa, EpsTrans* eps, int neps, int nstates) {
  for (size_t i = 0; i < darray_size(a->dfa_states); i++) {
    bitset_del(a->dfa_states[i].nfa_states);
  }
  if (a->dfa_states) {
    a->dfa_states = darray_grow(a->dfa_states, 0);
  } else {
    a->dfa_states = darray_new(sizeof(DfaState), 0);
  }
  if (a->dfa_trans) {
    a->dfa_trans = darray_grow(a->dfa_trans, 0);
  } else {
    a->dfa_trans = darray_new(sizeof(DfaTrans), 0);
  }

  Bitset* start = _epsilon_closure(initial, eps, neps, nstates);
  darray_push(a->dfa_states, ((DfaState){.nfa_states = start}));
  a->initial_accept = _accept(a, start);

  int32_t* splits = darray_new(sizeof(int32_t), 0);
  for (int i = 0; i < nnfa; i++) {
    darray_push(splits, nfa[i].cp_start);
    darray_push(splits, (nfa[i].cp_end + 1));
  }
  int nsplits = (int)darray_size(splits);
  qsort(splits, (size_t)nsplits, sizeof(int32_t), _cmp_int32);
  int dedup = 0;
  for (int i = 0; i < nsplits; i++) {
    if (dedup == 0 || splits[dedup - 1] != splits[i]) {
      splits[dedup++] = splits[i];
    }
  }
  nsplits = dedup;

  int worklist_head = 0;
  while (worklist_head < (int)darray_size(a->dfa_states)) {
    int cur_dfa = worklist_head++;
    Bitset* cur_set = a->dfa_states[cur_dfa].nfa_states;

    for (int si = 0; si + 1 < nsplits; si++) {
      int32_t lo = splits[si];
      int32_t hi = splits[si + 1] - 1;

      Bitset* target = bitset_new();
      int32_t best_line = 0, best_col = 0;
      int has_line = 0;

      for (int t = 0; t < nnfa; t++) {
        if (nfa[t].cp_start <= lo && nfa[t].cp_end >= hi) {
          uint32_t from = (uint32_t)nfa[t].from;
          if (from < (uint32_t)nstates && bitset_contains(cur_set, from)) {
            bitset_add_bit(target, (uint32_t)nfa[t].to);
            if (!has_line) {
              best_line = nfa[t].line;
              best_col = nfa[t].col;
              has_line = 1;
            }
          }
        }
      }

      if (bitset_size(target) == 0) {
        bitset_del(target);
        continue;
      }

      Bitset* closed = _epsilon_closure(target, eps, neps, nstates);
      Accept accept = _accept(a, closed);
      bitset_del(target);

      int found = -1;
      for (int d = 0; d < (int)darray_size(a->dfa_states); d++) {
        if (bitset_equal(a->dfa_states[d].nfa_states, closed)) {
          found = d;
          break;
        }
      }
      if (found < 0) {
        found = (int)darray_size(a->dfa_states);
        darray_push(a->dfa_states, ((DfaState){.nfa_states = closed}));
      } else {
        bitset_del(closed);
      }

      darray_push(a->dfa_trans, ((DfaTrans){
                                    .from = cur_dfa,
                                    .to = found,
                                    .cp_start = lo,
                                    .cp_end = hi,
                                    .accept = accept,
                                    .line = best_line,
                                    .col = best_col,
                                }));
    }
  }

  darray_del(splits);
}

static void _simple_determinize(Aut* a) {
  int nstates = a->max_state + 1;
  Bitset* init = bitset_new();
  bitset_add_bit(init, 0);
  _determinize(a, init, a->nfa_trans, (int)darray_size(a->nfa_trans), a->eps_trans, (int)darray_size(a->eps_trans),
               nstates);
  bitset_del(init);
}

void aut_optimize(Aut* a) {
  if (a->max_state < 0) {
    a->optimized = 1;
    return;
  }

  _simple_determinize(a);

  int n = (int)darray_size(a->dfa_states);
  if (n <= 1) {
    a->optimized = 1;
    return;
  }

  int dfa_ntrans = (int)darray_size(a->dfa_trans);

  int32_t* splits = darray_new(sizeof(int32_t), 0);
  for (int t = 0; t < dfa_ntrans; t++) {
    darray_push(splits, a->dfa_trans[t].cp_start);
    darray_push(splits, (a->dfa_trans[t].cp_end + 1));
  }
  int nsplits = (int)darray_size(splits);
  qsort(splits, (size_t)nsplits, sizeof(int32_t), _cmp_int32);
  int dedup = 0;
  for (int i = 0; i < nsplits; i++) {
    if (dedup == 0 || splits[dedup - 1] != splits[i]) {
      splits[dedup++] = splits[i];
    }
  }
  nsplits = dedup;
  int nintervals = nsplits > 1 ? nsplits - 1 : 0;

  int32_t* tgt = XCALLOC((size_t)(n * nintervals), sizeof(int32_t));
  Accept* act = XCALLOC((size_t)(n * nintervals), sizeof(Accept));
  for (int i = 0; i < n * nintervals; i++) {
    tgt[i] = -1;
  }

  for (int t = 0; t < dfa_ntrans; t++) {
    int s = a->dfa_trans[t].from;
    for (int si = 0; si < nintervals; si++) {
      int32_t lo = splits[si];
      int32_t hi = splits[si + 1] - 1;
      if (a->dfa_trans[t].cp_start <= lo && a->dfa_trans[t].cp_end >= hi) {
        tgt[s * nintervals + si] = a->dfa_trans[t].to;
        act[s * nintervals + si] = a->dfa_trans[t].accept;
      }
    }
  }

  int32_t* partition = XCALLOC((size_t)n, sizeof(int32_t));
  int npartitions = 0;

  for (int i = 0; i < n; i++) {
    partition[i] = -1;
  }
  for (int i = 0; i < n; i++) {
    if (partition[i] >= 0) {
      continue;
    }
    partition[i] = npartitions;
    for (int j = i + 1; j < n; j++) {
      if (partition[j] >= 0) {
        continue;
      }
      int same = 1;
      for (int si = 0; si < nintervals; si++) {
        if (!_accept_equal(act[i * nintervals + si], act[j * nintervals + si])) {
          same = 0;
          break;
        }
      }
      if (same) {
        partition[j] = npartitions;
      }
    }
    npartitions++;
  }

  int changed = 1;
  while (changed) {
    changed = 0;
    for (int p = 0; p < npartitions; p++) {
      int pcount = 0;
      for (int s = 0; s < n; s++) {
        if (partition[s] == p) {
          pcount++;
        }
      }
      if (pcount <= 1) {
        continue;
      }
      int first = -1;
      for (int s = 0; s < n; s++) {
        if (partition[s] == p) {
          first = s;
          break;
        }
      }
      for (int s = first + 1; s < n; s++) {
        if (partition[s] != p) {
          continue;
        }
        int differs = 0;
        for (int si = 0; si < nintervals; si++) {
          int32_t t1 = tgt[first * nintervals + si];
          int32_t t2 = tgt[s * nintervals + si];
          int32_t p1 = (t1 >= 0) ? partition[t1] : -1;
          int32_t p2 = (t2 >= 0) ? partition[t2] : -1;
          if (p1 != p2) {
            differs = 1;
            break;
          }
        }
        if (differs) {
          int found_part = -1;
          for (int s2 = first + 1; s2 < s; s2++) {
            if (partition[s2] < p || partition[s2] == p) {
              continue;
            }
            int match = 1;
            for (int si = 0; si < nintervals; si++) {
              int32_t t1 = tgt[s * nintervals + si];
              int32_t t2 = tgt[s2 * nintervals + si];
              int32_t p1 = (t1 >= 0) ? partition[t1] : -1;
              int32_t p2 = (t2 >= 0) ? partition[t2] : -1;
              if (p1 != p2 || !_accept_equal(act[s * nintervals + si], act[s2 * nintervals + si])) {
                match = 0;
                break;
              }
            }
            if (match) {
              found_part = partition[s2];
              break;
            }
          }
          if (found_part >= 0) {
            partition[s] = found_part;
          } else {
            partition[s] = npartitions++;
          }
          changed = 1;
        }
      }
    }
  }

  int32_t* repr = XCALLOC((size_t)n, sizeof(int32_t));
  int32_t* new_id = XCALLOC((size_t)n, sizeof(int32_t));
  for (int i = 0; i < n; i++) {
    repr[i] = -1;
    new_id[i] = -1;
  }
  int new_nstates = 0;
  for (int s = 0; s < n; s++) {
    if (repr[partition[s]] < 0) {
      repr[partition[s]] = s;
    }
  }
  int32_t start_repr = repr[partition[0]];
  new_id[start_repr] = new_nstates++;
  for (int p = 0; p < npartitions; p++) {
    if (repr[p] >= 0 && new_id[repr[p]] < 0) {
      new_id[repr[p]] = new_nstates++;
    }
  }

  int new_ntrans = 0;
  DfaTrans* new_trans = XMALLOC((size_t)(dfa_ntrans > 0 ? dfa_ntrans : 1) * sizeof(DfaTrans));
  for (int t = 0; t < dfa_ntrans; t++) {
    int old_from = a->dfa_trans[t].from;
    int old_to = a->dfa_trans[t].to;
    int32_t nf = new_id[repr[partition[old_from]]];
    int32_t nt = new_id[repr[partition[old_to]]];
    if (repr[partition[old_from]] != old_from) {
      continue;
    }
    new_trans[new_ntrans++] = (DfaTrans){
        .from = nf,
        .to = nt,
        .cp_start = a->dfa_trans[t].cp_start,
        .cp_end = a->dfa_trans[t].cp_end,
        .accept = a->dfa_trans[t].accept,
        .line = a->dfa_trans[t].line,
        .col = a->dfa_trans[t].col,
    };
  }

  for (int i = 0; i < n; i++) {
    bitset_del(a->dfa_states[i].nfa_states);
  }
  a->dfa_states = darray_grow(a->dfa_states, (size_t)new_nstates);
  for (int i = 0; i < new_nstates; i++) {
    a->dfa_states[i] = (DfaState){.nfa_states = bitset_new()};
  }

  darray_del(a->dfa_trans);
  a->dfa_trans = darray_new(sizeof(DfaTrans), (size_t)new_ntrans);
  memcpy(a->dfa_trans, new_trans, (size_t)new_ntrans * sizeof(DfaTrans));
  XFREE(new_trans);

  XFREE(partition);
  XFREE(repr);
  XFREE(new_id);
  XFREE(tgt);
  XFREE(act);
  darray_del(splits);

  // Sort transitions by (from, cp_start) so the coalescing pass can merge adjacent ranges.
  // After minimization, transitions from merged states may be scattered in the array.
  int final_ntrans = (int)darray_size(a->dfa_trans);
  qsort(a->dfa_trans, (size_t)final_ntrans, sizeof(DfaTrans), _cmp_dfa_trans);

  // Deduplicate identical transitions (same from, to, cp_start, cp_end)
  int dedup_n = 0;
  for (int i = 0; i < final_ntrans; i++) {
    if (dedup_n > 0 && a->dfa_trans[dedup_n - 1].from == a->dfa_trans[i].from &&
        a->dfa_trans[dedup_n - 1].to == a->dfa_trans[i].to &&
        a->dfa_trans[dedup_n - 1].cp_start == a->dfa_trans[i].cp_start &&
        a->dfa_trans[dedup_n - 1].cp_end == a->dfa_trans[i].cp_end) {
      continue;
    }
    a->dfa_trans[dedup_n++] = a->dfa_trans[i];
  }
  final_ntrans = dedup_n;
  a->dfa_trans = darray_grow(a->dfa_trans, (size_t)final_ntrans);
  for (int i = 0; i < final_ntrans; i++) {
    for (int j = i + 1; j < final_ntrans; j++) {
      if (a->dfa_trans[i].from == a->dfa_trans[j].from && a->dfa_trans[i].to == a->dfa_trans[j].to &&
          _accept_equal(a->dfa_trans[i].accept, a->dfa_trans[j].accept) &&
          a->dfa_trans[i].cp_end + 1 == a->dfa_trans[j].cp_start) {
        a->dfa_trans[i].cp_end = a->dfa_trans[j].cp_end;
        memmove(&a->dfa_trans[j], &a->dfa_trans[j + 1], (size_t)(final_ntrans - j - 1) * sizeof(DfaTrans));
        final_ntrans--;
        j--;
      }
    }
  }
  a->dfa_trans = darray_grow(a->dfa_trans, (size_t)final_ntrans);

  a->optimized = 1;
}

int32_t aut_dfa_nstates(Aut* a) {
  if (!a->optimized) {
    _simple_determinize(a);
  }
  return (int32_t)darray_size(a->dfa_states);
}

