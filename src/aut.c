#include "aut_intern.h"
#include "darray.h"
#include "xmalloc.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

Aut* aut_new(void) {
  Aut* a = XCALLOC(1, sizeof(Aut));
  a->nfa_actions = darray_new(sizeof(NfaAction), 0);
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

// --- Sets of numbers ---

static Sets _sets_new(void) {
  Sets sets = {
      .numbers = darray_new(sizeof(int32_t), 0),
      .starts = darray_new(sizeof(int32_t), 1),
      .slots = darray_new(sizeof(int32_t), 64),
  };
  sets.starts[0] = 0;
  memset(sets.slots, 0, 64 * sizeof(int32_t));
  return sets;
}

static void _sets_del(Sets* sets) {
  darray_del(sets->numbers);
  darray_del(sets->starts);
  darray_del(sets->slots);
}

static int32_t _sets_size(Sets* sets) { return (int32_t)darray_size(sets->starts) - 1; }

// The slot of the set, or the free one where it belongs.
static size_t _find_slot(Sets* sets, const int32_t* numbers, size_t size) {
  uint64_t hash = 14695981039346656037u;
  for (size_t i = 0; i < size; i++) {
    hash = (hash ^ (uint32_t)numbers[i]) * 1099511628211u;
  }
  size_t mask = darray_size(sets->slots) - 1;
  for (size_t slot = (hash ^ hash >> 32) & mask;; slot = (slot + 1) & mask) {
    int32_t set = sets->slots[slot] - 1;
    if (set < 0) {
      return slot;
    }
    const int32_t* other = sets->numbers + sets->starts[set];
    size_t other_size = (size_t)(sets->starts[set + 1] - sets->starts[set]);
    if (other_size == size && memcmp(other, numbers, size * sizeof(int32_t)) == 0) {
      return slot;
    }
  }
}

static void _rehash(Sets* sets) {
  size_t slot_size = darray_size(sets->slots) * 2;
  sets->slots = darray_grow(sets->slots, slot_size);
  memset(sets->slots, 0, slot_size * sizeof(int32_t));
  for (int32_t set = 0; set < _sets_size(sets); set++) {
    int32_t start = sets->starts[set];
    sets->slots[_find_slot(sets, sets->numbers + start, (size_t)(sets->starts[set + 1] - start))] = set + 1;
  }
}

// Sets are numbered in the order they are added.
static int32_t _sets_add(Sets* sets, Numbers numbers) {
  size_t size = darray_size(numbers);
  size_t slot = _find_slot(sets, numbers, size);
  if (sets->slots[slot]) {
    return sets->slots[slot] - 1;
  }
  int32_t set = _sets_size(sets);
  size_t start = darray_size(sets->numbers);
  sets->slots[slot] = set + 1;
  sets->numbers = darray_grow(sets->numbers, start + size);
  if (size) {
    memcpy(sets->numbers + start, numbers, size * sizeof(int32_t));
  }
  darray_push(sets->starts, (int32_t)(start + size));
  if ((size_t)_sets_size(sets) * 2 > darray_size(sets->slots)) {
    _rehash(sets);
  }
  return set;
}

// --- NFA to DFA ---

typedef struct {
  Aut* aut;
  Numbers trans_starts; // by NFA state, in nfa_trans
  Numbers eps_starts;   // by NFA state, in eps_trans
  Accept* accepts;      // by NFA state
  bool* is_seen;        // by NFA state
  Sets sets;            // of NFA states, a set is a DFA state
  Accept* set_accepts;  // darray, by set
} Determinizer;

static bool _accept_equal(Accept x, Accept y) { return x.conditionals == y.conditionals && x.action_id == y.action_id; }

static void _accept_merge(Accept* accept, Accept other) {
  accept->conditionals |= other.conditionals;
  if (!accept->action_id || (other.action_id && other.action_id < accept->action_id)) {
    accept->action_id = other.action_id;
  }
}

static Accept* _nfa_accepts(Aut* a, size_t state_size) {
  Accept* accepts = darray_new(sizeof(Accept), state_size);
  memset(accepts, 0, state_size * sizeof(Accept));
  for (size_t i = 0; i < darray_size(a->nfa_actions); i++) {
    NfaAction* n = &a->nfa_actions[i];
    int32_t bit = _conditional_bit(a, n->action_id);
    Accept accept = bit < 0 ? (Accept){.action_id = n->action_id} : (Accept){.conditionals = UINT64_C(1) << bit};
    _accept_merge(&accepts[n->state], accept);
  }
  return accepts;
}

static int _cmp_nfa_trans(const void* a, const void* b) {
  const NfaTrans* x = a;
  const NfaTrans* y = b;
  return (x->from > y->from) - (x->from < y->from);
}

static int _cmp_eps_trans(const void* a, const void* b) {
  const EpsTrans* x = a;
  const EpsTrans* y = b;
  return (x->from > y->from) - (x->from < y->from);
}

// Where the transitions of each state start, and the end of the last one.
#define INDEX_BY_STATE(starts, trans, state_size)                                                                      \
  do {                                                                                                                 \
    (starts) = darray_new(sizeof(int32_t), (state_size) + 1);                                                          \
    size_t _at = 0;                                                                                                    \
    for (size_t _state = 0; _state <= (state_size); _state++) {                                                        \
      while (_at < darray_size(trans) && (size_t)(trans)[_at].from < _state) {                                         \
        _at++;                                                                                                         \
      }                                                                                                                \
      (starts)[_state] = (int32_t)_at;                                                                                 \
    }                                                                                                                  \
  } while (0)

static void _see(Determinizer* d, Numbers* states, int32_t state) {
  if (!d->is_seen[state]) {
    d->is_seen[state] = true;
    darray_push(*states, state);
  }
}

// Add what epsilons reach, and return the DFA state. `states` is empty afterwards.
static int32_t _close(Determinizer* d, Numbers* states) {
  for (size_t i = 0; i < darray_size(*states); i++) {
    int32_t state = (*states)[i];
    for (int32_t j = d->eps_starts[state]; j < d->eps_starts[state + 1]; j++) {
      _see(d, states, d->aut->eps_trans[j].to);
    }
  }
  size_t size = darray_size(*states);
  Accept accept = {0};
  for (size_t i = 0; i < size; i++) {
    d->is_seen[(*states)[i]] = false;
    _accept_merge(&accept, d->accepts[(*states)[i]]);
  }
  // conditionals after the unconditional action can never be chosen
  for (size_t bit = 0; accept.action_id && bit < darray_size(d->aut->conditional_actions); bit++) {
    if (d->aut->conditional_actions[bit] > accept.action_id) {
      accept.conditionals &= ~(UINT64_C(1) << bit);
    }
  }
  qsort(*states, size, sizeof(int32_t), _cmp_int32);
  int32_t set = _sets_add(&d->sets, *states);
  if ((size_t)set == darray_size(d->set_accepts)) {
    darray_push(d->set_accepts, accept);
  }
  *states = darray_grow(*states, 0);
  return set;
}

// Transitions are added from left to right: extend the last one if possible.
static void _push_trans(DfaTrans** transitions, DfaTrans trans) {
  size_t size = darray_size(*transitions);
  DfaTrans* last = size ? &(*transitions)[size - 1] : NULL;
  if (last && last->from == trans.from && last->to == trans.to && last->cp_end + 1 == trans.cp_start &&
      _accept_equal(last->accept, trans.accept)) {
    last->cp_end = trans.cp_end;
  } else {
    darray_push(*transitions, trans);
  }
}

static void _add_dfa_trans(Determinizer* d, int32_t from, NfaTrans* moves, Numbers* splits, Numbers* states) {
  *splits = darray_grow(*splits, 0);
  for (size_t i = 0; i < darray_size(moves); i++) {
    darray_push(*splits, moves[i].cp_start);
    darray_push(*splits, moves[i].cp_end + 1);
  }
  qsort(*splits, darray_size(*splits), sizeof(int32_t), _cmp_int32);
  for (size_t i = 0; i + 1 < darray_size(*splits); i++) {
    int32_t cp_start = (*splits)[i];
    int32_t cp_end = (*splits)[i + 1] - 1;
    if (cp_end < cp_start) {
      continue;
    }
    for (size_t j = 0; j < darray_size(moves); j++) {
      if (moves[j].cp_start <= cp_start && cp_end <= moves[j].cp_end) {
        _see(d, states, moves[j].to);
      }
    }
    if (darray_size(*states)) {
      int32_t to = _close(d, states);
      _push_trans(&d->aut->dfa_trans, (DfaTrans){from, to, cp_start, cp_end, d->set_accepts[to]});
    }
  }
}

static void _determinize(Aut* a) {
  size_t state_size = (size_t)a->max_state + 1;
  Determinizer d = {
      .aut = a,
      .accepts = _nfa_accepts(a, state_size),
      .is_seen = XCALLOC(state_size, sizeof(bool)),
      .sets = _sets_new(),
      .set_accepts = darray_new(sizeof(Accept), 0),
  };
  if (a->nfa_trans) {
    qsort(a->nfa_trans, darray_size(a->nfa_trans), sizeof(NfaTrans), _cmp_nfa_trans);
  }
  if (a->eps_trans) {
    qsort(a->eps_trans, darray_size(a->eps_trans), sizeof(EpsTrans), _cmp_eps_trans);
  }
  INDEX_BY_STATE(d.trans_starts, a->nfa_trans, state_size);
  INDEX_BY_STATE(d.eps_starts, a->eps_trans, state_size);
  darray_del(a->dfa_trans);
  a->dfa_trans = darray_new(sizeof(DfaTrans), 0);

  Numbers states = darray_new(sizeof(int32_t), 0);
  Numbers splits = darray_new(sizeof(int32_t), 0);
  NfaTrans* moves = darray_new(sizeof(NfaTrans), 0);
  _see(&d, &states, 0);
  _close(&d, &states);
  a->initial_accept = d.set_accepts[0];
  for (int32_t from = 0; from < _sets_size(&d.sets); from++) {
    moves = darray_grow(moves, 0);
    for (int32_t i = d.sets.starts[from]; i < d.sets.starts[from + 1]; i++) {
      int32_t state = d.sets.numbers[i];
      for (int32_t j = d.trans_starts[state]; j < d.trans_starts[state + 1]; j++) {
        darray_push(moves, a->nfa_trans[j]);
      }
    }
    _add_dfa_trans(&d, from, moves, &splits, &states);
  }
  a->dfa_state_size = _sets_size(&d.sets);

  darray_del(states);
  darray_del(splits);
  darray_del(moves);
  darray_del(d.accepts);
  darray_del(d.set_accepts);
  darray_del(d.trans_starts);
  darray_del(d.eps_starts);
  _sets_del(&d.sets);
  XFREE(d.is_seen);
}

// --- Minimization: split classes of states until all states of a class behave the same ---

// The transitions of each state, to classes instead of states.
static DfaTrans* _class_trans(Aut* a, const int32_t* classes) {
  DfaTrans* transitions = darray_new(sizeof(DfaTrans), 0);
  for (size_t i = 0; i < darray_size(a->dfa_trans); i++) {
    DfaTrans trans = a->dfa_trans[i];
    trans.to = classes[trans.to];
    _push_trans(&transitions, trans);
  }
  return transitions;
}

// Split by behaviour, returns the number of classes. Classes are numbered in the order of their first states.
static int32_t _split(Aut* a, int32_t* classes) {
  DfaTrans* transitions = _class_trans(a, classes);
  Sets behaviours = _sets_new();
  Numbers behaviour = darray_new(sizeof(int32_t), 0);
  size_t at = 0;
  for (int32_t state = 0; state < a->dfa_state_size; state++) {
    behaviour = darray_grow(behaviour, 0);
    darray_push(behaviour, classes[state]);
    for (; at < darray_size(transitions) && transitions[at].from == state; at++) {
      DfaTrans* t = &transitions[at];
      const int32_t numbers[] = {t->to,
                                 t->cp_start,
                                 t->cp_end,
                                 t->accept.action_id,
                                 (int32_t)(uint32_t)t->accept.conditionals,
                                 (int32_t)(uint32_t)(t->accept.conditionals >> 32)};
      for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        darray_push(behaviour, numbers[i]);
      }
    }
    classes[state] = _sets_add(&behaviours, behaviour); // transitions have the old classes already
  }
  int32_t class_size = _sets_size(&behaviours);
  darray_del(transitions);
  darray_del(behaviour);
  _sets_del(&behaviours);
  return class_size;
}

// Returns the new number of each state.
static int32_t* _minimize(Aut* a) {
  int32_t* classes = XCALLOC((size_t)a->dfa_state_size, sizeof(int32_t));
  int32_t class_size = 1;
  for (int32_t old_size = 0; old_size != class_size;) {
    old_size = class_size;
    class_size = _split(a, classes);
  }
  // The first state of each class stays.
  DfaTrans* transitions = _class_trans(a, classes);
  size_t size = 0;
  int32_t next_class = 0;
  size_t at = 0;
  for (int32_t state = 0; state < a->dfa_state_size; state++) {
    bool is_first = classes[state] == next_class;
    next_class += is_first;
    for (; at < darray_size(transitions) && transitions[at].from == state; at++) {
      if (is_first) {
        transitions[size] = transitions[at];
        transitions[size++].from = classes[state];
      }
    }
  }
  darray_del(a->dfa_trans);
  a->dfa_trans = darray_grow(transitions, size);
  a->dfa_state_size = class_size;
  return classes;
}

void aut_optimize(Aut* a) {
  if (a->max_state >= 0) {
    _determinize(a);
    XFREE(_minimize(a));
  }
  a->optimized = 1;
}

int32_t aut_dfa_nstates(Aut* a) {
  if (!a->optimized) {
    _determinize(a);
  }
  return a->dfa_state_size;
}

// --- Several automata as one ---

static int32_t _accept_id(MergedAut* merged, const AutInput* input, Accept accept, Numbers* action_ids) {
  *action_ids = darray_grow(*action_ids, 0);
  for (size_t bit = 0; bit < darray_size(input->aut->conditional_actions); bit++) {
    if (accept.conditionals >> bit & 1) {
      darray_push(*action_ids, input->aut->conditional_actions[bit]);
    }
  }
  darray_push(*action_ids, accept.action_id);
  for (size_t i = 0; input->action_ids && i < darray_size(*action_ids); i++) {
    (*action_ids)[i] = input->action_ids[(*action_ids)[i]];
  }
  return _sets_add(&merged->accepts, *action_ids);
}

MergedAut aut_merge(const AutInput* inputs, size_t input_size) {
  MergedAut merged = {.aut = aut_new(), .starts = darray_new(sizeof(AutStart), input_size), .accepts = _sets_new()};
  Aut* all = merged.aut;
  all->dfa_trans = darray_new(sizeof(DfaTrans), 0);
  Numbers action_ids = darray_new(sizeof(int32_t), 1);
  action_ids[0] = 0;
  _sets_add(&merged.accepts, action_ids);
  for (size_t i = 0; i < input_size; i++) {
    Aut* aut = inputs[i].aut;
    int32_t first = all->dfa_state_size;
    merged.starts[i] = (AutStart){first, _accept_id(&merged, &inputs[i], aut->initial_accept, &action_ids)};
    for (size_t j = 0; j < darray_size(aut->dfa_trans); j++) {
      DfaTrans trans = aut->dfa_trans[j];
      trans.from += first;
      trans.to += first;
      trans.accept = (Accept){.action_id = _accept_id(&merged, &inputs[i], trans.accept, &action_ids)};
      darray_push(all->dfa_trans, trans);
    }
    all->dfa_state_size += aut->dfa_state_size;
  }
  int32_t* classes = _minimize(all);
  all->optimized = 1;
  for (size_t i = 0; i < input_size; i++) {
    merged.starts[i].state = classes[merged.starts[i].state];
  }
  XFREE(classes);
  darray_del(action_ids);
  return merged;
}

void aut_merged_free(MergedAut* merged) {
  aut_del(merged->aut);
  darray_del(merged->starts);
  _sets_del(&merged->accepts);
}
