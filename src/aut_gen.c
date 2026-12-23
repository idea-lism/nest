#include "aut_gen.h"
#include "aut_intern.h"
#include "codegen.h"
#include "darray.h"

#include <stdio.h>

// Where a transition goes. The action is on the way, since states with different actions may have been merged.
typedef struct {
  int32_t state;
  int32_t accept_id;
  MIR_label_t label;
} Edge;
typedef Edge* Edges;

typedef struct {
  MIR_label_t label;
  MIR_label_t branches; // behind the read
  CodegenRanges ranges; // NULL if it can't move
  bool is_shared;       // others may jump to its branches
} State;
typedef State* States;

typedef struct {
  MIR_context_t ctx;
  MergedAut merged;
  MIR_item_t func;
  MIR_item_t next_proto;
  MIR_item_t next;
  MIR_item_t accept_proto;
  MIR_item_t accept;
  MIR_item_t holds_proto;
  MIR_item_t holds;
  MIR_item_t retreat;
  MIR_op_t lexer;
  MIR_op_t cp;
  MIR_op_t accepted; // the last accept id
  MIR_op_t empty;    // accept id of the empty match
  MIR_op_t is_held;
  Edges edges;
  States states; // by state id
  MIR_label_t done;
} Gen;

static void _emit(Gen* g, MIR_insn_t insn) { MIR_append_insn(g->ctx, g->func, insn); }

static MIR_op_t _int(Gen* g, int64_t value) { return MIR_new_int_op(g->ctx, value); }

static MIR_op_t _label(Gen* g, MIR_label_t label) { return MIR_new_label_op(g->ctx, label); }

static MIR_op_t _ref(Gen* g, MIR_item_t item) { return MIR_new_ref_op(g->ctx, item); }

static MIR_item_t _proto(MIR_context_t ctx, const char* scanner, const char* name, size_t ret_size, size_t arg_size) {
  char proto_name[256];
  snprintf(proto_name, sizeof(proto_name), "p_%s_%s", scanner, name); // unlike imports, they can't be repeated
  MIR_type_t ret = MIR_T_I64;
  MIR_var_t args[] = {{MIR_T_I64, "lexer", 0}, {MIR_T_I64, "action_id", 0}};
  return MIR_new_proto_arr(ctx, proto_name, ret_size, &ret, arg_size, args);
}

static MIR_op_t _reg(Gen* g, const char* name) {
  return MIR_new_reg_op(g->ctx, MIR_new_func_reg(g->ctx, g->func->u.func, MIR_T_I64, name));
}

static MIR_label_t _edge(Gen* g, DfaTrans* trans) {
  int32_t accept_id = trans->accept.action_id;
  for (size_t i = 0; i < darray_size(g->edges); i++) {
    if (g->edges[i].state == trans->to && g->edges[i].accept_id == accept_id) {
      return g->edges[i].label;
    }
  }
  Edge edge = {trans->to, accept_id, MIR_new_label(g->ctx)};
  darray_push(g->edges, edge);
  return edge.label;
}

static void _add_range(CodegenRanges* ranges, int32_t last, MIR_label_t target) {
  size_t size = darray_size(*ranges);
  if (size && (*ranges)[size - 1].target == target) {
    (*ranges)[size - 1].last = last;
  } else {
    darray_push(*ranges, ((CodegenRange){last, target}));
  }
}

static void _add_states(Gen* g) {
  DfaTransitions transitions = g->merged.aut->dfa_trans;
  size_t trans_size = darray_size(transitions);
  size_t trans = 0;
  for (int32_t id = 0; id < (int32_t)darray_size(g->states); id++) {
    State* state = &g->states[id];
    *state = (State){.label = MIR_new_label(g->ctx), .branches = MIR_new_label(g->ctx)};
    if (trans == trans_size || transitions[trans].from != id) {
      continue;
    }
    state->ranges = darray_new(sizeof(CodegenRange), 0);
    int32_t last = INT32_MIN;
    for (; trans < trans_size && transitions[trans].from == id; trans++) {
      DfaTrans* t = &transitions[trans];
      if (t->cp_start > last + 1) {
        _add_range(&state->ranges, t->cp_start - 1, g->done);
      }
      _add_range(&state->ranges, t->cp_end, _edge(g, t));
      last = t->cp_end;
    }
    _add_range(&state->ranges, INT32_MAX, g->done);
  }
}

// What `state` does differently, the rest is left to the branches of `other`.
static void _differences(State* state, State* other, CodegenRanges* ranges) {
  *ranges = darray_grow(*ranges, 0);
  CodegenRange* a = state->ranges;
  CodegenRange* b = other->ranges;
  for (size_t i = 0, j = 0; i < darray_size(a);) {
    int32_t last = a[i].last < b[j].last ? a[i].last : b[j].last;
    _add_range(ranges, last, a[i].target == b[j].target ? other->branches : a[i].target);
    i += a[i].last == last;
    j += b[j].last == last;
  }
}

// Most states are inside of a keyword: one letter goes on, everything else is the same as in any other word.
static void _shortest(Gen* g, State* state, CodegenRanges* ranges) {
  State* shortest = state;
  size_t size = darray_size(state->ranges);
  for (State* other = g->states; other < state; other++) {
    if (!other->is_shared) {
      continue;
    }
    _differences(state, other, ranges);
    if (darray_size(*ranges) < size) {
      size = darray_size(*ranges);
      shortest = other;
    }
  }
  state->is_shared = shortest == state; // so there is at most one jump to another state's branches
  if (!state->is_shared) {
    _differences(state, shortest, ranges);
  }
}

static void _state(Gen* g, State* state) {
  _emit(g, state->label);
  if (!state->ranges) {
    _emit(g, MIR_new_insn(g->ctx, MIR_JMP, _label(g, g->done))); // can't move, so don't read
    return;
  }
  _emit(g, MIR_new_call_insn(g->ctx, 4, _ref(g, g->next_proto), _ref(g, g->next), g->cp, g->lexer));
  CodegenRanges ranges = darray_new(sizeof(CodegenRange), 0);
  _shortest(g, state, &ranges);
  _emit(g, state->branches);
  codegen_branch(g->ctx, g->func, g->cp, state->is_shared ? state->ranges : ranges);
  darray_del(ranges);
}

static void _edges(Gen* g) {
  for (size_t i = 0; i < darray_size(g->edges); i++) {
    Edge* edge = &g->edges[i];
    _emit(g, edge->label);
    if (edge->accept_id) {
      _emit(g, MIR_new_insn(g->ctx, MIR_MOV, g->accepted, _int(g, edge->accept_id)));
      _emit(g, MIR_new_call_insn(g->ctx, 3, _ref(g, g->accept_proto), _ref(g, g->accept), g->lexer));
    }
    _emit(g, MIR_new_insn(g->ctx, MIR_JMP, _label(g, g->states[edge->state].label)));
  }
}

// Jump to where each input starts.
static void _starts(Gen* g, MIR_op_t input) {
  AutStart* starts = g->merged.starts;
  CodegenRanges ranges = darray_new(sizeof(CodegenRange), 0);
  for (size_t i = 0; i < darray_size(starts); i++) {
    darray_push(ranges, ((CodegenRange){(int32_t)i, MIR_new_label(g->ctx)}));
  }
  codegen_branch(g->ctx, g->func, input, ranges);
  for (size_t i = 0; i < darray_size(starts); i++) {
    _emit(g, ranges[i].target);
    _emit(g, MIR_new_insn(g->ctx, MIR_MOV, g->empty, _int(g, starts[i].accept_id)));
    _emit(g, MIR_new_insn(g->ctx, MIR_MOV, g->accepted, g->empty));
    _emit(g, MIR_new_insn(g->ctx, MIR_JMP, _label(g, g->states[starts[i].state].label)));
  }
  darray_del(ranges);
}

// The actions of an accept: the first one whose lookahead holds, then the unconditional one.
static void _choose(Gen* g, int32_t accept_id, MIR_label_t rejected) {
  Sets* accepts = &g->merged.accepts;
  int32_t last = accepts->starts[accept_id + 1] - 1;
  for (int32_t i = accepts->starts[accept_id]; i < last; i++) {
    MIR_op_t action_id = _int(g, accepts->numbers[i]);
    MIR_label_t next = MIR_new_label(g->ctx);
    _emit(g, MIR_new_call_insn(g->ctx, 5, _ref(g, g->holds_proto), _ref(g, g->holds), g->is_held, g->lexer, action_id));
    _emit(g, MIR_new_insn(g->ctx, MIR_BF, _label(g, next), g->is_held));
    _emit(g, MIR_new_ret_insn(g->ctx, 1, action_id));
    _emit(g, next);
  }
  if (accepts->numbers[last]) {
    _emit(g, MIR_new_ret_insn(g->ctx, 1, _int(g, accepts->numbers[last])));
  } else {
    _emit(g, MIR_new_insn(g->ctx, MIR_JMP, _label(g, rejected)));
  }
}

static void _done(Gen* g) {
  _emit(g, g->done);
  CodegenRanges ranges = darray_new(sizeof(CodegenRange), 0);
  int32_t accept_size = (int32_t)darray_size(g->merged.accepts.starts) - 1;
  for (int32_t i = 0; i < accept_size; i++) {
    darray_push(ranges, ((CodegenRange){i, MIR_new_label(g->ctx)}));
  }
  codegen_branch(g->ctx, g->func, g->accepted, ranges);
  MIR_label_t rejected = MIR_new_label(g->ctx);
  for (int32_t i = 0; i < accept_size; i++) {
    _emit(g, ranges[i].target);
    _choose(g, i, rejected);
  }
  darray_del(ranges);

  MIR_label_t nothing = MIR_new_label(g->ctx);
  _emit(g, rejected);
  _emit(g, MIR_new_insn(g->ctx, MIR_BF, _label(g, nothing), g->empty));
  _emit(g, MIR_new_call_insn(g->ctx, 4, _ref(g, g->next_proto), _ref(g, g->retreat), g->is_held, g->lexer));
  _emit(g, MIR_new_insn(g->ctx, MIR_BF, _label(g, nothing), g->is_held));
  _emit(g, MIR_new_insn(g->ctx, MIR_MOV, g->accepted, g->empty));
  _emit(g, MIR_new_insn(g->ctx, MIR_JMP, _label(g, g->done)));
  _emit(g, nothing);
  _emit(g, MIR_new_ret_insn(g->ctx, 1, _int(g, 0)));
}

MIR_item_t aut_gen(MIR_context_t ctx, const AutInput* inputs, size_t input_size, const char* name) {
  Gen g = {
      .ctx = ctx,
      .merged = aut_merge(inputs, input_size),
      .next_proto = _proto(ctx, name, "next", 1, 1),
      .next = MIR_new_import(ctx, "lex_next"),
      .accept_proto = _proto(ctx, name, "accept", 0, 1),
      .accept = MIR_new_import(ctx, "lex_accept"),
      .holds_proto = _proto(ctx, name, "holds", 1, 2),
      .holds = MIR_new_import(ctx, "lex_holds"),
      .retreat = MIR_new_import(ctx, "lex_retreat"),
      .edges = darray_new(sizeof(Edge), 0),
      .done = MIR_new_label(ctx),
  };
  g.states = darray_new(sizeof(State), (size_t)aut_dfa_state_size(g.merged.aut));
  MIR_type_t ret = MIR_T_I64;
  MIR_var_t args[] = {{MIR_T_I64, "lexer", 0}, {MIR_T_I64, "input", 0}};
  g.func = MIR_new_func_arr(ctx, name, 1, &ret, 2, args);
  g.lexer = MIR_new_reg_op(ctx, MIR_reg(ctx, "lexer", g.func->u.func));
  g.cp = _reg(&g, "cp");
  g.accepted = _reg(&g, "accepted");
  g.empty = _reg(&g, "empty");
  g.is_held = _reg(&g, "is_held");

  _add_states(&g);
  _starts(&g, MIR_new_reg_op(ctx, MIR_reg(ctx, "input", g.func->u.func)));
  for (size_t i = 0; i < darray_size(g.states); i++) {
    _state(&g, &g.states[i]);
  }
  _edges(&g);
  _done(&g);

  for (size_t i = 0; i < darray_size(g.states); i++) {
    darray_del(g.states[i].ranges);
  }
  darray_del(g.states);
  darray_del(g.edges);
  aut_merged_free(&g.merged);
  MIR_finish_func(ctx);
  return g.func;
}
