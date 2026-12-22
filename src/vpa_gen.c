#include "vpa_gen.h"
#include "aut_gen.h"
#include "codegen.h"
#include "darray.h"
#include "re.h"

#include <stdio.h>
#include <stdlib.h>

typedef Action* Actions;

typedef struct {
  MIR_context_t ctx;
  VpaGenInput* input;
  Actions actions;
  MIR_item_t scan_proto; // of scanners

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

static int32_t _add_action(Gen* g, VpaUnit* unit, int32_t begin_scope_id) {
  Action action = {unit->action_units, unit->lookahead, begin_scope_id};
  darray_push(g->actions, action);
  return (int32_t)darray_size(g->actions) - 1;
}

static MIR_item_t _scanner(Gen* g, Aut* aut, Re* re, const char* kind, int32_t id) {
  char name[32];
  snprintf(name, sizeof(name), "lex_%s_%d", kind, id);
  aut_optimize(aut);
  MIR_item_t scanner = aut_gen(g->ctx, aut, name);
  re_del(re);
  aut_del(aut);
  return scanner;
}

// The union of the lines. A scope call is the leader of the callee, with its actions.
static MIR_item_t _scope_scanner(Gen* g, VpaScope* scope) {
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_lparen(re);
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    VpaUnit* unit = &scope->children[i];
    if (unit->kind == VPA_EOF) {
      scope->eof_action = _add_action(g, unit, -1);
      continue;
    }
    int32_t begin_scope_id = -1;
    if (unit->kind == VPA_CALL) {
      begin_scope_id = unit->call_scope_id;
      unit = &_scope(g, begin_scope_id)->leader;
    }
    int32_t action_id = _add_action(g, unit, begin_scope_id);
    re_fork(re);
    re_ir_exec(re, unit->re, g->input->re_frags);
    re_action(re, action_id);
    if (unit->lookahead.kind != VPA_LOOKAHEAD_NONE) {
      aut_conditional(aut, action_id);
    }
  }
  re_rparen(re);
  return _scanner(g, aut, re, "scan", scope->scope_id);
}

static MIR_item_t _lookahead_scanner(Gen* g, int32_t action_id) {
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_ir_exec(re, g->actions[action_id].lookahead.re, g->input->re_frags);
  re_action(re, 1);
  return _scanner(g, aut, re, "look", action_id);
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
static MIR_label_t* _branch_by_scope(Gen* g) {
  size_t scope_size = darray_size(g->input->scopes);
  MIR_label_t* labels = darray_new(sizeof(MIR_label_t), scope_size);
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

static MIR_item_t _scan(Gen* g, MIR_item_t* scanners) {
  _open_func(g, "lex_scan", 1);
  MIR_label_t* labels = _branch_by_scope(g);
  for (size_t i = 0; i < darray_size(labels); i++) {
    _emit(g, labels[i]);
    _emit(g, MIR_new_call_insn(g->ctx, 4, _ref(g, g->scan_proto), _ref(g, scanners[i]), g->value, g->lexer));
    _emit(g, MIR_new_ret_insn(g->ctx, 1, g->value));
  }
  darray_del(labels);
  return _close_func(g);
}

static MIR_item_t _eof(Gen* g) {
  _open_func(g, "lex_eof", 1);
  MIR_label_t* labels = _branch_by_scope(g);
  for (size_t i = 0; i < darray_size(labels); i++) {
    _emit(g, labels[i]);
    _emit(g, MIR_new_ret_insn(g->ctx, 1, _int(g, g->input->scopes[i].eof_action)));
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

static MIR_item_t _look(Gen* g, MIR_item_t* scanners, MIR_item_t hook_proto, MIR_item_t hook) {
  _open_func(g, "lex_look", 1);
  CodegenRanges ranges = _branch_by_action(g);
  for (size_t i = 0; i < darray_size(ranges); i++) {
    VpaLookahead* lookahead = &g->actions[i].lookahead;
    _emit(g, ranges[i].target);
    if (lookahead->kind == VPA_LOOKAHEAD_NONE) {
      _emit(g, MIR_new_ret_insn(g->ctx, 1, _int(g, 1)));
      continue;
    }
    if (lookahead->hook_id) {
      _emit(g, MIR_new_call_insn(g->ctx, 5, _ref(g, hook_proto), _ref(g, hook), g->value, g->lexer,
                                 _int(g, lookahead->hook_id)));
    } else {
      _emit(g, MIR_new_call_insn(g->ctx, 4, _ref(g, g->scan_proto), _ref(g, scanners[i]), g->value, g->lexer));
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
  MIR_item_t hook_proto;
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
        MIR_new_call_insn(g->ctx, 5, _ref(g, c->hook_proto), _ref(g, c->hook), g->value, g->lexer, _int(g, hook_id)));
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
    _call(g, c->proto_2, c->end, is_last);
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
  Gen g = {.ctx = ctx, .input = input, .actions = darray_new(sizeof(Action), 1)};
  g.actions[0] = (Action){.begin_scope_id = -1};
  g.scan_proto = _proto(ctx, "p_lex_scanner", 1, 1);
  Callees c = {
      .proto_1 = _proto(ctx, "p_lex_1", 0, 1),
      .proto_2 = _proto(ctx, "p_lex_2", 0, 2),
      .begin_proto = _proto(ctx, "p_lex_begin", 1, 3),
      .hook_proto = _proto(ctx, "p_lex_hook", 1, 2),
      .feed = MIR_new_import(ctx, "lex_feed"),
      .begin = MIR_new_import(ctx, "lex_begin"),
      .end = MIR_new_import(ctx, "lex_end"),
      .fail = MIR_new_import(ctx, "lex_fail"),
      .hook = MIR_new_import(ctx, "lex_hook"),
      .undeclared = MIR_new_import(ctx, "lex_undeclared"),
  };

  MIR_item_t* scanners = darray_new(sizeof(MIR_item_t), darray_size(input->scopes));
  for (size_t i = 0; i < darray_size(input->scopes); i++) {
    scanners[i] = _scope_scanner(&g, &input->scopes[i]);
  }
  MIR_item_t* lookahead_scanners = darray_new(sizeof(MIR_item_t), darray_size(g.actions));
  for (size_t i = 0; i < darray_size(g.actions); i++) {
    bool has_regexp = g.actions[i].lookahead.kind != VPA_LOOKAHEAD_NONE && !g.actions[i].lookahead.hook_id;
    lookahead_scanners[i] = has_regexp ? _lookahead_scanner(&g, (int32_t)i) : NULL;
  }
  VpaFuncs funcs = {
      .scan = _scan(&g, scanners),
      .look = _look(&g, lookahead_scanners, c.hook_proto, c.hook),
      .act = _act(&g, &c),
      .eof = _eof(&g),
  };
  darray_del(scanners);
  darray_del(lookahead_scanners);
  darray_del(g.actions);
  return funcs;
}
