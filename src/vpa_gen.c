#include "vpa_gen.h"
#include "aut_gen.h"
#include "codegen.h"
#include "darray.h"
#include "re.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
  VpaActionUnits action_units; // not owned
  VpaLookahead lookahead;      // not owned
  int32_t begin_scope_id;      // target of .begin, -1 if none
} Action;
typedef Action* Actions;

typedef AutInput* AutInputs;
typedef int32_t* ActionIds;
typedef MIR_label_t* Labels;

typedef struct {
  MIR_context_t ctx;
  VpaGenInput* input;
  Actions actions;       // by action id, entry 0 is not used
  ActionIds eof_actions; // by scope, 0 = none
  AutInputs inputs;      // of scopes, then of lookaheads
  MIR_item_t dfa_proto;
  MIR_item_t dfa;

  // Of the function being written
  MIR_item_t func;
  MIR_op_t lexer;
  MIR_op_t id;
  MIR_op_t value;
  MIR_op_t bit;
} Gen;

static void _emit(Gen* g, MIR_insn_t insn) { MIR_append_insn(g->ctx, g->func, insn); }

static MIR_op_t _int(Gen* g, int64_t value) { return MIR_new_int_op(g->ctx, value); }

static MIR_op_t _label(Gen* g, MIR_label_t label) { return MIR_new_label_op(g->ctx, label); }

static MIR_op_t _ref(Gen* g, MIR_item_t item) { return MIR_new_ref_op(g->ctx, item); }

static MIR_item_t _proto(MIR_context_t ctx, const char* name, size_t ret_size, size_t arg_size) {
  MIR_type_t ret = MIR_T_I64;
  MIR_var_t args[] = {{MIR_T_I64, "lexer", 0}, {MIR_T_I64, "a", 0}, {MIR_T_I64, "b", 0}};
  return MIR_new_proto_arr(ctx, name, ret_size, &ret, arg_size, args);
}

// --- Scanners ---

static VpaScope* _scope(Gen* g, int32_t scope_id) {
  VpaScope* scope = g->input->scopes;
  while (scope->scope_id != scope_id) {
    scope++;
  }
  return scope;
}

static bool _same_re(ReIr a, ReIr b) {
  bool same = darray_size(a) == darray_size(b);
  for (size_t i = 0; same && i < darray_size(a); i++) {
    same = a[i].kind == b[i].kind && a[i].start == b[i].start && a[i].end == b[i].end;
  }
  return same;
}

static bool _same_units(VpaActionUnits a, VpaActionUnits b) {
  bool same = darray_size(a) == darray_size(b);
  for (size_t i = 0; same && i < darray_size(a); i++) {
    same = a[i] == b[i];
  }
  return same;
}

// Equal actions have the same id, so that scopes with the same lines can share states.
static int32_t _add_action(Gen* g, VpaUnit* unit, int32_t begin_scope_id) {
  Action action = {unit->action_units, unit->lookahead, begin_scope_id};
  for (size_t i = 1; i < darray_size(g->actions); i++) {
    Action* other = &g->actions[i];
    if (other->begin_scope_id == begin_scope_id && other->lookahead.kind == action.lookahead.kind &&
        other->lookahead.hook_id == action.lookahead.hook_id &&
        other->lookahead.scope_id == action.lookahead.scope_id && _same_re(other->lookahead.re, action.lookahead.re) &&
        _same_units(other->action_units, action.action_units)) {
      return (int32_t)i;
    }
  }
  darray_push(g->actions, action);
  return (int32_t)darray_size(g->actions) - 1;
}

static void _add_input(Gen* g, Aut* aut, Re* re, ActionIds action_ids) {
  re_del(re);
  aut_optimize(aut);
  AutInput input = {aut, action_ids};
  darray_push(g->inputs, input);
}

// The union of the lines. A scope call is the leader of the callee, with its actions.
static void _add_scope(Gen* g, size_t scope_at) {
  VpaScope* scope = &g->input->scopes[scope_at];
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  ActionIds action_ids = darray_new(sizeof(int32_t), 1); // by line, the first match wins
  action_ids[0] = 0;
  re_lparen(re);
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    VpaUnit* unit = &scope->children[i];
    if (unit->kind == VPA_EOF) {
      g->eof_actions[scope_at] = _add_action(g, unit, -1);
      continue;
    }
    int32_t begin_scope_id = -1;
    if (unit->kind == VPA_CALL) {
      begin_scope_id = unit->call_scope_id;
      unit = &_scope(g, begin_scope_id)->leader;
    }
    int32_t line = (int32_t)darray_size(action_ids);
    darray_push(action_ids, _add_action(g, unit, begin_scope_id));
    re_fork(re);
    re_ir_exec(re, unit->re, g->input->re_frags);
    re_action(re, line);
    if (unit->lookahead.kind != VPA_LOOKAHEAD_NONE) {
      aut_conditional(aut, line);
    }
  }
  re_rparen(re);
  _add_input(g, aut, re, action_ids);
}

static void _add_lookahead(Gen* g, ReIr lookahead) {
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_ir_exec(re, lookahead, g->input->re_frags);
  re_action(re, 1);
  _add_input(g, aut, re, NULL);
}

// --- Functions that branch by scope or action id ---

static MIR_op_t _reg(Gen* g, const char* name) {
  return MIR_new_reg_op(g->ctx, MIR_new_func_reg(g->ctx, g->func->u.func, MIR_T_I64, name));
}

static void _open_func(Gen* g, const char* name, size_t ret_size) {
  MIR_type_t ret = MIR_T_I64;
  MIR_var_t args[] = {{MIR_T_I64, "lexer", 0}, {MIR_T_I64, "id", 0}};
  g->func = MIR_new_func_arr(g->ctx, name, ret_size, &ret, 2, args);
  g->lexer = MIR_new_reg_op(g->ctx, MIR_reg(g->ctx, "lexer", g->func->u.func));
  g->id = MIR_new_reg_op(g->ctx, MIR_reg(g->ctx, "id", g->func->u.func));
  g->value = _reg(g, "value");
  g->bit = _reg(g, "bit");
}

static MIR_item_t _close_func(Gen* g) {
  MIR_finish_func(g->ctx);
  return g->func;
}

static int _compare_ranges(const void* a, const void* b) {
  return ((const CodegenRange*)a)->last - ((const CodegenRange*)b)->last;
}

// One label per scope, in the order of the scopes.
static Labels _branch_by_scope(Gen* g) {
  size_t scope_size = darray_size(g->input->scopes);
  Labels labels = darray_new(sizeof(MIR_label_t), scope_size);
  CodegenRanges ranges = darray_new(sizeof(CodegenRange), scope_size);
  for (size_t i = 0; i < scope_size; i++) {
    labels[i] = MIR_new_label(g->ctx);
    ranges[i] = (CodegenRange){g->input->scopes[i].scope_id, labels[i]};
  }
  qsort(ranges, scope_size, sizeof(CodegenRange), _compare_ranges);
  codegen_branch(g->ctx, g->func, g->id, ranges);
  darray_del(ranges);
  return labels;
}

static void _call_dfa(Gen* g, size_t input) {
  _emit(g, MIR_new_call_insn(g->ctx, 5, _ref(g, g->dfa_proto), _ref(g, g->dfa), g->value, g->lexer,
                             _int(g, (int64_t)input)));
}

static MIR_item_t _scan(Gen* g) {
  _open_func(g, "lex_scan", 1);
  Labels labels = _branch_by_scope(g);
  for (size_t i = 0; i < darray_size(labels); i++) {
    _emit(g, labels[i]);
    _call_dfa(g, i);
    _emit(g, MIR_new_ret_insn(g->ctx, 1, g->value));
  }
  darray_del(labels);
  return _close_func(g);
}

static MIR_item_t _eof(Gen* g) {
  _open_func(g, "lex_eof", 1);
  Labels labels = _branch_by_scope(g);
  for (size_t i = 0; i < darray_size(labels); i++) {
    _emit(g, labels[i]);
    _emit(g, MIR_new_ret_insn(g->ctx, 1, _int(g, g->eof_actions[i])));
  }
  darray_del(labels);
  return _close_func(g);
}

// One label per action id, entry 0 included.
static CodegenRanges _branch_by_action(Gen* g) {
  CodegenRanges ranges = darray_new(sizeof(CodegenRange), darray_size(g->actions));
  for (size_t i = 0; i < darray_size(ranges); i++) {
    ranges[i] = (CodegenRange){(int32_t)i, MIR_new_label(g->ctx)};
  }
  codegen_branch(g->ctx, g->func, g->id, ranges);
  return ranges;
}

static MIR_item_t _look(Gen* g, MIR_item_t value_proto, MIR_item_t hook, MIR_item_t trial) {
  _open_func(g, "lex_look", 1);
  size_t input = darray_size(g->input->scopes);
  CodegenRanges ranges = _branch_by_action(g);
  for (size_t i = 0; i < darray_size(ranges); i++) {
    VpaLookahead* lookahead = &g->actions[i].lookahead;
    _emit(g, ranges[i].target);
    if (lookahead->kind == VPA_LOOKAHEAD_NONE) {
      _emit(g, MIR_new_ret_insn(g->ctx, 1, _int(g, 1)));
      continue;
    }
    if (lookahead->re) {
      _call_dfa(g, input++);
    } else {
      _emit(g, MIR_new_call_insn(g->ctx, 5, _ref(g, value_proto), _ref(g, lookahead->hook_id ? hook : trial), g->value,
                                 g->lexer, _int(g, lookahead->hook_id ? lookahead->hook_id : lookahead->scope_id)));
    }
    MIR_insn_code_t compare = lookahead->kind == VPA_LOOKAHEAD_POSITIVE ? MIR_NE : MIR_EQ;
    _emit(g, MIR_new_insn(g->ctx, compare, g->value, g->value, _int(g, 0)));
    _emit(g, MIR_new_ret_insn(g->ctx, 1, g->value));
  }
  darray_del(ranges);
  return _close_func(g);
}

// --- Actions ---

typedef struct {
  MIR_item_t proto_1;
  MIR_item_t proto_2;
  MIR_item_t begin_proto;
  MIR_item_t value_proto;
  MIR_item_t feed;
  MIR_item_t begin;
  MIR_item_t end;
  MIR_item_t fail;
  MIR_item_t hook;
  MIR_item_t undeclared;
} Callees;

static bool _is_ignored(Gen* g, int32_t token_id) {
  return symtab_find(&g->input->ignore_names, symtab_get(&g->input->tokens, token_id)) >= 0;
}

static void _call(Gen* g, MIR_item_t proto, MIR_item_t callee, int64_t arg) {
  _emit(g, MIR_new_call_insn(g->ctx, 4, _ref(g, proto), _ref(g, callee), g->lexer, _int(g, arg)));
}

static VpaActionUnits _effects(Gen* g, int32_t hook_id) {
  EffectDecls decls = g->input->effect_decls;
  for (size_t i = 0; i < darray_size(decls); i++) {
    if (decls[i].hook_id == hook_id) {
      return decls[i].effects;
    }
  }
  return NULL;
}

static void _unit(Gen* g, Callees* c, int32_t unit, int32_t begin_scope_id, bool is_last);

static void _user_hook(Gen* g, Callees* c, int32_t hook_id, int32_t begin_scope_id, bool is_last) {
  _emit(g,
        MIR_new_call_insn(g->ctx, 5, _ref(g, c->value_proto), _ref(g, c->hook), g->value, g->lexer, _int(g, hook_id)));
  VpaActionUnits effects = _effects(g, hook_id);
  if (!effects) {
    return;
  }
  size_t effect_size = darray_size(effects);
  MIR_label_t is_declared = MIR_new_label(g->ctx);
  _emit(g, MIR_new_insn(g->ctx, MIR_AND, g->bit, g->value, _int(g, ~((INT64_C(1) << effect_size) - 1))));
  _emit(g, MIR_new_insn(g->ctx, MIR_BF, _label(g, is_declared), g->bit));
  _call(g, c->proto_2, c->undeclared, hook_id);
  _emit(g, is_declared);
  for (size_t i = 0; i < effect_size; i++) {
    MIR_label_t next = MIR_new_label(g->ctx);
    _emit(g, MIR_new_insn(g->ctx, MIR_AND, g->bit, g->value, _int(g, INT64_C(1) << i)));
    _emit(g, MIR_new_insn(g->ctx, MIR_BF, _label(g, next), g->bit));
    _unit(g, c, effects[i], begin_scope_id, is_last && i + 1 == effect_size);
    _emit(g, next);
  }
}

// `is_last`: nothing of the action runs after it.
static void _unit(Gen* g, Callees* c, int32_t unit, int32_t begin_scope_id, bool is_last) {
  MIR_context_t ctx = g->ctx;
  if (unit > 0) {
    if (!_is_ignored(g, unit)) {
      _call(g, c->proto_2, c->feed, unit);
    }
  } else if (unit == -HOOK_ID_BEGIN) {
    MIR_label_t is_new = MIR_new_label(ctx);
    _emit(g, MIR_new_call_insn(ctx, 6, _ref(g, c->begin_proto), _ref(g, c->begin), g->bit, g->lexer,
                               _int(g, begin_scope_id), _int(g, _scope(g, begin_scope_id)->has_parser)));
    _emit(g, MIR_new_insn(ctx, MIR_BF, _label(g, is_new), g->bit));
    _emit(g, MIR_new_ret_insn(ctx, 0)); // the rest of the action is in the old piece
    _emit(g, is_new);
  } else if (unit == -HOOK_ID_END) {
    _emit(g, MIR_new_call_insn(ctx, 5, _ref(g, c->value_proto), _ref(g, c->end), g->bit, g->lexer, _int(g, is_last)));
    if (!is_last) {
      MIR_label_t goes_on = MIR_new_label(ctx);
      _emit(g, MIR_new_insn(ctx, MIR_BF, _label(g, goes_on), g->bit));
      _emit(g, MIR_new_ret_insn(ctx, 0));
      _emit(g, goes_on);
    }
  } else if (unit == -HOOK_ID_FAIL) {
    _emit(g, MIR_new_call_insn(ctx, 3, _ref(g, c->proto_1), _ref(g, c->fail), g->lexer));
    _emit(g, MIR_new_ret_insn(ctx, 0));
  } else {
    _user_hook(g, c, -unit, begin_scope_id, is_last);
  }
}

static MIR_item_t _act(Gen* g, Callees* c) {
  _open_func(g, "lex_act", 0);
  CodegenRanges ranges = _branch_by_action(g);
  for (size_t i = 0; i < darray_size(ranges); i++) {
    Action* action = &g->actions[i];
    _emit(g, ranges[i].target);
    for (size_t j = 0; j < darray_size(action->action_units); j++) {
      _unit(g, c, action->action_units[j], action->begin_scope_id, j + 1 == darray_size(action->action_units));
    }
    _emit(g, MIR_new_ret_insn(g->ctx, 0));
  }
  darray_del(ranges);
  return _close_func(g);
}

VpaFuncs vpa_gen(MIR_context_t ctx, VpaGenInput* input) {
  Gen g = {.ctx = ctx,
           .input = input,
           .actions = darray_new(sizeof(Action), 1),
           .eof_actions = darray_new(sizeof(int32_t), darray_size(input->scopes)),
           .inputs = darray_new(sizeof(AutInput), 0)};
  g.actions[0] = (Action){.begin_scope_id = -1};
  g.dfa_proto = _proto(ctx, "p_lex_dfa", 1, 2);
  Callees c = {
      .proto_1 = _proto(ctx, "p_lex_1", 0, 1),
      .proto_2 = _proto(ctx, "p_lex_2", 0, 2),
      .begin_proto = _proto(ctx, "p_lex_begin", 1, 3),
      .value_proto = _proto(ctx, "p_lex_value", 1, 2),
      .feed = MIR_new_import(ctx, "lex_feed"),
      .begin = MIR_new_import(ctx, "lex_begin"),
      .end = MIR_new_import(ctx, "lex_end"),
      .fail = MIR_new_import(ctx, "lex_fail"),
      .hook = MIR_new_import(ctx, "lex_hook"),
      .undeclared = MIR_new_import(ctx, "lex_undeclared"),
  };

  for (size_t i = 0; i < darray_size(input->scopes); i++) {
    _add_scope(&g, i);
  }
  for (size_t i = 0; i < darray_size(g.actions); i++) {
    if (g.actions[i].lookahead.re) {
      _add_lookahead(&g, g.actions[i].lookahead.re);
    }
  }
  g.dfa = aut_gen(ctx, g.inputs, darray_size(g.inputs), "lex_dfa");
  VpaFuncs funcs = {
      .scan = _scan(&g),
      .look = _look(&g, c.value_proto, c.hook, MIR_new_import(ctx, "lex_try")),
      .act = _act(&g, &c),
      .eof = _eof(&g),
  };
  for (size_t i = 0; i < darray_size(g.inputs); i++) {
    aut_del(g.inputs[i].aut);
    darray_del((ActionIds)g.inputs[i].action_ids);
  }
  darray_del(g.inputs);
  darray_del(g.actions);
  darray_del(g.eof_actions);
  return funcs;
}

int32_t vpa_main_scope_id(VpaGenInput* input) {
  VpaScope* scope = input->scopes;
  while (strcmp(scope->name, "main") != 0) {
    scope++;
  }
  return scope->scope_id;
}
