#include "aut_gen.h"
#include "aut_intern.h"
#include "codegen.h"
#include "darray.h"

#include <stdio.h>

typedef Accept* Accepts;

// Where a transition goes. The action is on the way, since states with different actions may have been merged.
typedef struct {
  int32_t state;
  int32_t accept_at; // in Gen.accepts, -1 = none
  MIR_label_t label;
} Edge;
typedef Edge* Edges;

typedef struct {
  MIR_context_t ctx;
  Aut* aut;
  MIR_item_t func;
  MIR_item_t next_proto;
  MIR_item_t next;
  MIR_item_t accept_proto;
  MIR_item_t accept;
  MIR_item_t holds_proto;
  MIR_item_t holds;
  MIR_op_t lexer;
  MIR_op_t cp;
  MIR_op_t accepted; // the last accept: 1 + its place in accepts, 0 = none
  MIR_op_t is_held;
  Accepts accepts;
  Edges edges;
  MIR_label_t* states; // darray, by state id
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

static int32_t _accept_at(Gen* g, Accept accept) {
  if (!accept.conditionals && !accept.action_id) {
    return -1;
  }
  int32_t size = (int32_t)darray_size(g->accepts);
  for (int32_t i = 0; i < size; i++) {
    if (g->accepts[i].conditionals == accept.conditionals && g->accepts[i].action_id == accept.action_id) {
      return i;
    }
  }
  darray_push(g->accepts, accept);
  return size;
}

static MIR_label_t _edge(Gen* g, DfaTrans* trans) {
  int32_t accept_at = _accept_at(g, trans->accept);
  for (size_t i = 0; i < darray_size(g->edges); i++) {
    if (g->edges[i].state == trans->to && g->edges[i].accept_at == accept_at) {
      return g->edges[i].label;
    }
  }
  Edge edge = {trans->to, accept_at, MIR_new_label(g->ctx)};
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

// `trans` is the first transition of the state, returns the one after its last.
static size_t _state(Gen* g, int32_t state, size_t trans) {
  DfaTrans* transitions = g->aut->dfa_trans;
  size_t trans_size = darray_size(transitions);
  _emit(g, g->states[state]);
  if (trans == trans_size || transitions[trans].from != state) {
    _emit(g, MIR_new_insn(g->ctx, MIR_JMP, _label(g, g->done))); // can't move, so don't read
    return trans;
  }
  _emit(g, MIR_new_call_insn(g->ctx, 4, _ref(g, g->next_proto), _ref(g, g->next), g->cp, g->lexer));
  CodegenRanges ranges = darray_new(sizeof(CodegenRange), 0);
  int32_t last = INT32_MIN;
  for (; trans < trans_size && transitions[trans].from == state; trans++) {
    DfaTrans* t = &transitions[trans];
    if (t->cp_start > last + 1) {
      _add_range(&ranges, t->cp_start - 1, g->done);
    }
    _add_range(&ranges, t->cp_end, _edge(g, t));
    last = t->cp_end;
  }
  _add_range(&ranges, INT32_MAX, g->done);
  codegen_branch(g->ctx, g->func, g->cp, ranges);
  darray_del(ranges);
  return trans;
}

static void _edges(Gen* g) {
  for (size_t i = 0; i < darray_size(g->edges); i++) {
    Edge* edge = &g->edges[i];
    _emit(g, edge->label);
    if (edge->accept_at >= 0) {
      _emit(g, MIR_new_insn(g->ctx, MIR_MOV, g->accepted, _int(g, edge->accept_at + 1)));
      _emit(g, MIR_new_call_insn(g->ctx, 3, _ref(g, g->accept_proto), _ref(g, g->accept), g->lexer));
    }
    _emit(g, MIR_new_insn(g->ctx, MIR_JMP, _label(g, g->states[edge->state])));
  }
}

// Conditional actions from the smallest one up, then the unconditional one.
static void _choose(Gen* g, Accept accept) {
  for (size_t bit = 0; bit < darray_size(g->aut->conditional_actions); bit++) {
    if (!(accept.conditionals >> bit & 1)) {
      continue;
    }
    MIR_op_t action_id = _int(g, g->aut->conditional_actions[bit]);
    MIR_label_t rejected = MIR_new_label(g->ctx);
    _emit(g, MIR_new_call_insn(g->ctx, 5, _ref(g, g->holds_proto), _ref(g, g->holds), g->is_held, g->lexer, action_id));
    _emit(g, MIR_new_insn(g->ctx, MIR_BF, _label(g, rejected), g->is_held));
    _emit(g, MIR_new_ret_insn(g->ctx, 1, action_id));
    _emit(g, rejected);
  }
  _emit(g, MIR_new_ret_insn(g->ctx, 1, _int(g, accept.action_id)));
}

static void _done(Gen* g) {
  _emit(g, g->done);
  CodegenRanges ranges = darray_new(sizeof(CodegenRange), 0);
  for (size_t i = 0; i <= darray_size(g->accepts); i++) {
    darray_push(ranges, ((CodegenRange){(int32_t)i, MIR_new_label(g->ctx)}));
  }
  codegen_branch(g->ctx, g->func, g->accepted, ranges);
  for (size_t i = 0; i < darray_size(ranges); i++) {
    _emit(g, ranges[i].target);
    _choose(g, i ? g->accepts[i - 1] : (Accept){0});
  }
  darray_del(ranges);
}

MIR_item_t aut_gen(MIR_context_t ctx, Aut* a, const char* name) {
  Gen g = {
      .ctx = ctx,
      .aut = a,
      .next_proto = _proto(ctx, name, "next", 1, 1),
      .next = MIR_new_import(ctx, "lex_next"),
      .accept_proto = _proto(ctx, name, "accept", 0, 1),
      .accept = MIR_new_import(ctx, "lex_accept"),
      .holds_proto = _proto(ctx, name, "holds", 1, 2),
      .holds = MIR_new_import(ctx, "lex_holds"),
      .accepts = darray_new(sizeof(Accept), 0),
      .edges = darray_new(sizeof(Edge), 0),
      .states = darray_new(sizeof(MIR_label_t), (size_t)aut_dfa_nstates(a)),
      .done = MIR_new_label(ctx),
  };
  MIR_type_t ret = MIR_T_I64;
  MIR_var_t args[] = {{MIR_T_I64, "lexer", 0}};
  g.func = MIR_new_func_arr(ctx, name, 1, &ret, 1, args);
  g.lexer = MIR_new_reg_op(ctx, MIR_reg(ctx, "lexer", g.func->u.func));
  g.cp = _reg(&g, "cp");
  g.accepted = _reg(&g, "accepted");
  g.is_held = _reg(&g, "is_held");
  for (size_t i = 0; i < darray_size(g.states); i++) {
    g.states[i] = MIR_new_label(ctx);
  }

  _emit(&g, MIR_new_insn(ctx, MIR_MOV, g.accepted, _int(&g, _accept_at(&g, a->initial_accept) + 1)));
  size_t trans = 0;
  for (int32_t state = 0; state < (int32_t)darray_size(g.states); state++) {
    trans = _state(&g, state, trans);
  }
  _edges(&g);
  _done(&g);

  darray_del(g.accepts);
  darray_del(g.edges);
  darray_del(g.states);
  MIR_finish_func(ctx);
  return g.func;
}
