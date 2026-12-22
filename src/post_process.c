// specs/post_process.md
#include "post_process.h"
#include "aut.h"
#include "c_keyword.h"
#include "darray.h"
#include "re_ir.h"
#include "xmalloc.h"

#include <stdio.h>
#include <string.h>

bool post_process(ParseState* ps) {
  return pp_inline_macros(ps) && pp_auto_tag_branches(ps) && pp_validate_ll_rules(ps) && pp_check_ll1_conflicts(ps) &&
         pp_validate_vpa_scopes(ps) && pp_match_scopes(ps);
}

// --- Macros ---

static VpaActionUnits _clone_actions(VpaActionUnits units) {
  if (!units) {
    return NULL;
  }
  VpaActionUnits clone = darray_new(sizeof(int32_t), 0);
  return darray_concat(clone, units);
}

static VpaUnit _clone_unit(VpaUnit unit) {
  unit.re = re_ir_clone(unit.re);
  unit.lookahead.re = re_ir_clone(unit.lookahead.re);
  unit.action_units = _clone_actions(unit.action_units);
  return unit;
}

static VpaScope* _find_macro(ParseState* ps, const char* name) {
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    if (ps->vpa.scopes[i].is_macro && strcmp(ps->vpa.scopes[i].name, name) == 0) {
      return &ps->vpa.scopes[i];
    }
  }
  return NULL;
}

// Depth first, so macros are expanded before they are copied. `is_open`: the scopes on the way here.
static bool _expand(ParseState* ps, VpaScope* scope, bool* is_open) {
  size_t scope_id = (size_t)(scope - ps->vpa.scopes);
  is_open[scope_id] = true;
  VpaUnits units = darray_new(sizeof(VpaUnit), 0);
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    VpaUnit unit = scope->children[i];
    if (unit.kind != VPA_MACRO_REF) {
      darray_push(units, unit);
      continue;
    }
    VpaScope* macro = _find_macro(ps, unit.macro_name);
    if (!macro) {
      parse_error(ps, unit.source_line, unit.source_col, "undefined macro %s", unit.macro_name);
    } else if (is_open[macro - ps->vpa.scopes]) {
      parse_error(ps, unit.source_line, unit.source_col, "macro %s contains itself", unit.macro_name);
    } else if (_expand(ps, macro, is_open)) {
      for (size_t j = 0; j < darray_size(macro->children); j++) {
        darray_push(units, _clone_unit(macro->children[j]));
      }
    }
    XFREE(unit.macro_name);
  }
  darray_del(scope->children);
  scope->children = units;
  is_open[scope_id] = false;
  return !ps->error[0];
}

bool pp_inline_macros(ParseState* ps) {
  VpaScope* scopes = ps->vpa.scopes;
  bool* is_open = darray_new(sizeof(bool), darray_size(scopes));
  for (size_t i = 0; i < darray_size(scopes) && _expand(ps, &scopes[i], is_open); i++) {
  }
  darray_del(is_open);
  size_t size = 0;
  for (size_t i = 0; i < darray_size(scopes); i++) {
    if (scopes[i].is_macro) {
      parse_scope_free(&scopes[i]);
    } else {
      scopes[size++] = scopes[i];
    }
  }
  ps->vpa.scopes = darray_grow(scopes, size);
  return !ps->error[0];
}

// --- Names ---

typedef struct {
  char text[64];
} Name;

static VpaScope* _scope(ParseState* ps, int32_t scope_id) {
  return &ps->vpa.scopes[(size_t)scope_id - symtab_count(&ps->vpa.tokens) - 1];
}

// As written in the grammar
static Name _term_name(ParseState* ps, int32_t term_id) {
  Name name;
  if (term_id > (int32_t)symtab_count(&ps->vpa.tokens)) {
    snprintf(name.text, sizeof(name.text), "%s", _scope(ps, term_id)->name);
  } else if (bitset_contains(ps->literals, (uint32_t)term_id)) {
    snprintf(name.text, sizeof(name.text), "\"%s\"", symtab_get(&ps->vpa.tokens, term_id) + strlen("lit."));
  } else {
    snprintf(name.text, sizeof(name.text), "@%s", symtab_get(&ps->vpa.tokens, term_id));
  }
  return name;
}

// --- Tags ---

// The tag of a branch without one: its first token or rule, 0 = none.
static int32_t _auto_tag(ParseState* ps, LlSymbol symbol) {
  if (symbol < 0) {
    return symtab_intern(&ps->tags, ps->ll_rules[-symbol - 1].name);
  }
  if (symbol > (int32_t)symtab_count(&ps->vpa.tokens)) {
    return symtab_intern(&ps->tags, _scope(ps, symbol)->name);
  }
  return bitset_contains(ps->literals, (uint32_t)symbol)
             ? 0
             : symtab_intern(&ps->tags, symtab_get(&ps->vpa.tokens, symbol));
}

static void _tag_branch(ParseState* ps, LlRule* rule, LlBranch* branch, Bitset* used) {
  int32_t line = branch->source_line;
  int32_t col = branch->source_col;
  if (!branch->tag_id) { // so it is not empty
    branch->tag_id = _auto_tag(ps, branch->units[0].symbol);
  }
  const char* tag = branch->tag_id ? symtab_get(&ps->tags, branch->tag_id) : "";
  if (!branch->tag_id) {
    parse_error(ps, line, col, "a branch that starts with a string needs a tag");
  } else if (is_c_keyword(tag)) {
    parse_error(ps, line, col, "tag %s is a C keyword, add another tag", tag);
  } else if (bitset_contains(used, (uint32_t)branch->tag_id)) {
    parse_error(ps, line, col, "tag %s is already used in rule %s, add another tag", tag, rule->name);
  }
  bitset_add_bit(used, (uint32_t)branch->tag_id);
}

bool pp_auto_tag_branches(ParseState* ps) {
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    LlRule* rule = &ps->ll_rules[i];
    Bitset* used = bitset_new();
    for (size_t j = 0; j < darray_size(rule->units); j++) {
      for (size_t k = 0; k < darray_size(rule->units[j].branches); k++) {
        _tag_branch(ps, rule, &rule->units[j].branches[k], used);
      }
    }
    bitset_del(used);
  }
  return !ps->error[0];
}

// --- [[ll]] ---

// Tokens become field names.
static void _check_token_names(ParseState* ps, LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlSymbol symbols[] = {units[i].symbol, units[i].separator};
    for (size_t j = 0; j < 2; j++) {
      bool is_token = symbols[j] > 0 && symbols[j] <= (int32_t)symtab_count(&ps->vpa.tokens);
      if (is_token && is_c_keyword(symtab_get(&ps->vpa.tokens, symbols[j]))) {
        parse_error(ps, units[i].source_line, units[i].source_col, "token %s is a C keyword, rename it",
                    _term_name(ps, symbols[j]).text);
      }
    }
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      _check_token_names(ps, units[i].branches[j].units);
    }
  }
}

bool pp_validate_ll_rules(ParseState* ps) {
  Symtab names;
  symtab_init(&names, 0);
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    LlRule* rule = &ps->ll_rules[i];
    int32_t line = rule->source_line;
    int32_t col = rule->source_col;
    if (symtab_find(&names, rule->name) >= 0) {
      parse_error(ps, line, col, "rule %s is already defined", rule->name);
    }
    symtab_intern(&names, rule->name);
    if (is_c_keyword(rule->name)) {
      parse_error(ps, line, col, "rule %s is a C keyword, rename it", rule->name);
    }
    if (rule->is_sorry && !rule->scope_id) {
      parse_error(ps, line, col, "rule %s is `sorry`, but there is no scope with this name", rule->name);
    }
    _check_token_names(ps, rule->units);
  }
  if (symtab_find(&names, "main") < 0) {
    LlRule* first = &ps->ll_rules[0];
    parse_error(ps, first->source_line, first->source_col, "there is no rule main");
  }
  symtab_free(&names);
  return !ps->error[0];
}

bool pp_check_ll1_conflicts(ParseState* ps) {
  LlError error;
  LlTable* table = ll_compile(ps->ll_rules, &error);
  if (table) {
    ll_table_del(table);
    return true;
  }
  int32_t line = error.source_line;
  int32_t col = error.source_col;
  const char* rule = ps->ll_rules[error.rule_id - 1].name;
  switch (error.kind) {
  case LL_UNREACHABLE:
    parse_error(ps, line, col, "rule %s is not reachable from main", rule);
    break;
  case LL_TOO_MANY_CHOICES:
    parse_error(ps, line, col, "the choices of rule %s take %d bits, at most 32 are allowed", rule,
                error.choice_bitsize);
    break;
  case LL_NULLABLE_INTERLACE:
    parse_error(ps, line, col, "rule %s: both sides of the interlace can be empty", rule);
    break;
  case LL_LEFT_RECURSION:
    parse_error(ps, line, col, "rule %s: left recursion, it can get back here without a token", rule);
    break;
  case LL_NEVER_FINISHES:
    parse_error(ps, line, col, "rule %s can never finish", rule);
    break;
  case LL_EMPTY_NOT_LAST:
    parse_error(ps, line, col, "rule %s: a branch that can be empty must be the last one", rule);
    break;
  case LL_CONFLICT:
    parse_error(ps, line, col, "rule %s: %s can go two ways here", rule, _term_name(ps, error.term_id).text);
    break;
  }
  return false;
}

// --- [[vpa]] ---

typedef struct {
  bool earlier; // one of the branches before can be empty
  bool current;
} EmptyGroup;

static bool _can_be_empty(ReIr re, ReFrags frags) {
  EmptyGroup* groups = darray_new(sizeof(EmptyGroup), 0);
  EmptyGroup outermost = {.current = true};
  darray_push(groups, outermost);
  for (size_t i = 0; i < darray_size(re); i++) {
    size_t depth = darray_size(groups);
    EmptyGroup* top = &groups[depth - 1];
    switch (re[i].kind) {
    case RE_IR_LPAREN:
      darray_push(groups, outermost);
      break;
    case RE_IR_FORK:
      *top = (EmptyGroup){top->earlier || top->current, true};
      break;
    case RE_IR_RPAREN:
      groups[depth - 2].current &= top->earlier || top->current;
      groups = darray_grow(groups, depth - 1);
      break;
    case RE_IR_FRAG_REF:
      top->current &= _can_be_empty(frags[re[i].start], frags);
      break;
    case RE_IR_LOOP_BACK:
      break;
    default: // a character or range
      top->current = false;
    }
  }
  bool can_be_empty = groups[0].current;
  darray_del(groups);
  return can_be_empty;
}

static VpaActionUnits _effects(ParseState* ps, int32_t hook_id) {
  EffectDecls decls = ps->vpa.effect_decls;
  for (size_t i = 0; i < darray_size(decls); i++) {
    if (decls[i].hook_id == hook_id) {
      return decls[i].effects;
    }
  }
  return NULL;
}

static bool _has_builtin(VpaActionUnits units, int32_t hook_id) {
  for (size_t i = 0; i < darray_size(units); i++) {
    if (units[i] == -hook_id) {
      return true;
    }
  }
  return false;
}

// Directly, or as an effect of a user hook
static bool _has_hook(ParseState* ps, VpaActionUnits units, int32_t hook_id) {
  for (size_t i = 0; i < darray_size(units); i++) {
    if (units[i] == -hook_id || (units[i] < 0 && _has_hook(ps, _effects(ps, -units[i]), hook_id))) {
      return true;
    }
  }
  return false;
}

static bool _is_main(VpaScope* scope) { return strcmp(scope->name, "main") == 0; }

static void _check_leader(ParseState* ps, VpaScope* scope) {
  VpaUnit* leader = &scope->leader;
  int32_t line = scope->source_line;
  int32_t col = scope->source_col;
  if (_is_main(scope)) {
    if (leader->action_units) {
      parse_error(ps, line, col, "scope main begins with the input, nothing can stand in front of its {");
    }
    return;
  }
  if (!_has_hook(ps, leader->action_units, HOOK_ID_BEGIN)) {
    parse_error(ps, line, col, "scope %s has no .begin", scope->name);
  }
  if (_can_be_empty(leader->re, ps->vpa.re_frags)) { // no regexp for EOF
    parse_error(ps, line, col, "scope %s must begin with at least one character", scope->name);
  }
}

static void _check_line(ParseState* ps, VpaUnit* unit) {
  int32_t line = unit->source_line;
  int32_t col = unit->source_col;
  if (unit->kind == VPA_CALL) {
    if (darray_size(unit->action_units)) {
      parse_error(ps, line, col, "a scope call can't have actions, they belong to the scope");
    }
    if (_is_main(_scope(ps, unit->call_scope_id))) {
      parse_error(ps, line, col, "scope main can't be called");
    }
  } else if (_has_hook(ps, unit->action_units, HOOK_ID_BEGIN)) {
    parse_error(ps, line, col, ".begin is only for the start of a scope");
  }
}

static bool _is_empty_match(ParseState* ps, VpaUnit* unit) {
  return unit->kind == VPA_RE && _can_be_empty(unit->re, ps->vpa.re_frags);
}

static void _check_lines(ParseState* ps, VpaScope* scope) {
  bool has_end = false;
  bool has_eof = false;
  bool has_empty = false;
  int32_t lookahead_size = 0;
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    VpaUnit* unit = &scope->children[i];
    int32_t line = unit->source_line;
    int32_t col = unit->source_col;
    _check_line(ps, unit);
    has_end |= _has_hook(ps, unit->action_units, HOOK_ID_END);
    if (unit->kind == VPA_EOF && has_eof) {
      parse_error(ps, line, col, "scope %s has more than one EOF line", scope->name);
    }
    has_eof |= unit->kind == VPA_EOF;
    if (_is_empty_match(ps, unit)) {
      if (has_empty) {
        parse_error(ps, line, col, "scope %s has more than one line that can match nothing", scope->name);
      }
      has_empty = true;
      // not as an effect: the hook may choose another one, and the lexer would stay here forever
      if (!_has_builtin(unit->action_units, HOOK_ID_END) && !_has_builtin(unit->action_units, HOOK_ID_FAIL)) {
        parse_error(ps, line, col, "a line that can match nothing needs .end or .fail");
      }
    }
    lookahead_size += unit->lookahead.kind != VPA_LOOKAHEAD_NONE;
    if (lookahead_size > AUT_MAX_CONDITIONALS) {
      parse_error(ps, line, col, "scope %s has more than %d lines with a lookahead", scope->name, AUT_MAX_CONDITIONALS);
    }
  }
  if (!has_end) {
    parse_error(ps, scope->source_line, scope->source_col, "scope %s has no .end", scope->name);
  }
  if (_is_main(scope) && !has_eof) {
    parse_error(ps, scope->source_line, scope->source_col, "scope main has no EOF line");
  }
}

static void _visit(ParseState* ps, VpaScope* scope) {
  if (scope->visited) {
    return;
  }
  scope->visited = true;
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    if (scope->children[i].kind == VPA_CALL) {
      _visit(ps, _scope(ps, scope->children[i].call_scope_id));
    }
  }
}

bool pp_validate_vpa_scopes(ParseState* ps) {
  Symtab names;
  symtab_init(&names, 0);
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaScope* scope = &ps->vpa.scopes[i];
    if (symtab_find(&names, scope->name) >= 0) {
      parse_error(ps, scope->source_line, scope->source_col, "scope %s is already defined", scope->name);
    }
    symtab_intern(&names, scope->name);
    _check_leader(ps, scope);
    _check_lines(ps, scope);
    if (_is_main(scope)) {
      _visit(ps, scope);
    }
  }
  if (symtab_find(&names, "main") < 0) {
    parse_error(ps, 1, 1, "there is no scope main");
  }
  symtab_free(&names);
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaScope* scope = &ps->vpa.scopes[i];
    if (!scope->visited) {
      parse_error(ps, scope->source_line, scope->source_col, "scope %s is not reachable from main", scope->name);
    }
  }
  return !ps->error[0];
}

// --- Scopes and rules of the same name ---

// Where the lexer can be while it runs the actions of a scope
enum { OUTSIDE = 1, INSIDE = 2 };

// Terms the actions emit, by place. NULL = not wanted.
typedef struct {
  Bitset* outside;
  Bitset* inside;
} Emitted;

static bool _is_ignored(ParseState* ps, int32_t token_id) {
  return symtab_find(&ps->vpa.ignore_names, symtab_get(&ps->vpa.tokens, token_id)) >= 0;
}

static void _add(Bitset* set, int32_t term_id) {
  if (set) {
    bitset_add_bit(set, (uint32_t)term_id);
  }
}

// Returns the places after this unit.
static int32_t _emit_unit(ParseState* ps, int32_t unit, int32_t places, Emitted e) {
  if (unit > 0) {
    if (!_is_ignored(ps, unit)) {
      _add(places & OUTSIDE ? e.outside : NULL, unit);
      _add(places & INSIDE ? e.inside : NULL, unit);
    }
    return places;
  }
  switch (-unit) {
  case HOOK_ID_BEGIN:
    return INSIDE;
  case HOOK_ID_END:
    return OUTSIDE;
  case HOOK_ID_FAIL:
    return 0; // the rest is skipped
  }
  VpaActionUnits effects = _effects(ps, -unit);
  for (size_t i = 0; i < darray_size(effects); i++) {
    places |= _emit_unit(ps, effects[i], places, e); // it may not be selected
  }
  return places;
}

static void _emit_units(ParseState* ps, VpaActionUnits units, int32_t places, Emitted e) {
  for (size_t i = 0; i < darray_size(units); i++) {
    places = _emit_unit(ps, units[i], places, e);
  }
}

// What the parser of `scope` gets. Scopes without a parser are part of it.
static void _emit_scope(ParseState* ps, VpaScope* scope, Bitset* set, Bitset* visited) {
  bitset_add_bit(visited, (uint32_t)scope->scope_id);
  _emit_units(ps, scope->leader.action_units, OUTSIDE, (Emitted){.inside = set});
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    VpaUnit* unit = &scope->children[i];
    if (unit->kind != VPA_CALL) {
      _emit_units(ps, unit->action_units, INSIDE, (Emitted){.inside = set});
      continue;
    }
    VpaScope* callee = _scope(ps, unit->call_scope_id);
    _emit_units(ps, callee->leader.action_units, OUTSIDE, (Emitted){.outside = set});
    for (size_t j = 0; j < darray_size(callee->children); j++) {
      _emit_units(ps, callee->children[j].action_units, INSIDE, (Emitted){.outside = set}); // after its .end
    }
    if (callee->has_parser) {
      bitset_add_bit(set, (uint32_t)callee->scope_id);
    } else if (!bitset_contains(visited, (uint32_t)callee->scope_id)) {
      _emit_scope(ps, callee, set, visited);
    }
  }
}

static void _use_units(ParseState* ps, LlUnits units, Bitset* set, Bitset* visited);

static void _use_symbol(ParseState* ps, LlSymbol symbol, Bitset* set, Bitset* visited) {
  if (symbol > 0) {
    bitset_add_bit(set, (uint32_t)symbol);
  } else if (symbol < 0 && !bitset_contains(visited, (uint32_t)-symbol)) {
    bitset_add_bit(visited, (uint32_t)-symbol);
    _use_units(ps, ps->ll_rules[-symbol - 1].units, set, visited);
  }
}

static void _use_units(ParseState* ps, LlUnits units, Bitset* set, Bitset* visited) {
  for (size_t i = 0; i < darray_size(units); i++) {
    _use_symbol(ps, units[i].symbol, set, visited);
    _use_symbol(ps, units[i].separator, set, visited);
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      _use_units(ps, units[i].branches[j].units, set, visited);
    }
  }
}

static void _match_scope(ParseState* ps, LlRule* rule) {
  Bitset* emit_set = bitset_new();
  Bitset* used_set = bitset_new();
  Bitset* visited_scopes = bitset_new();
  Bitset* visited_rules = bitset_new();
  _emit_scope(ps, _scope(ps, rule->scope_id), emit_set, visited_scopes);
  _use_units(ps, rule->units, used_set, visited_rules);
  int32_t term_size = (int32_t)(symtab_count(&ps->vpa.tokens) + darray_size(ps->vpa.scopes));
  for (int32_t term_id = 1; term_id <= term_size; term_id++) {
    bool is_emitted = bitset_contains(emit_set, (uint32_t)term_id);
    if (is_emitted != bitset_contains(used_set, (uint32_t)term_id)) {
      parse_error(ps, rule->source_line, rule->source_col,
                  is_emitted ? "scope %s emits %s, but its rule doesn't use it"
                             : "rule %s uses %s, but its scope never emits it",
                  rule->name, _term_name(ps, term_id).text);
    }
  }
  bitset_del(emit_set);
  bitset_del(used_set);
  bitset_del(visited_scopes);
  bitset_del(visited_rules);
}

bool pp_match_scopes(ParseState* ps) {
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    if (ps->ll_rules[i].scope_id) {
      _scope(ps, ps->ll_rules[i].scope_id)->has_parser = true;
    }
  }
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    if (ps->ll_rules[i].scope_id && !ps->ll_rules[i].is_sorry) {
      _match_scope(ps, &ps->ll_rules[i]);
    }
  }
  return !ps->error[0];
}
