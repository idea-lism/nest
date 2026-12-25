// specs/post_process.md
#include "post_process.h"
#include "aut.h"
#include "c_keyword.h"
#include "darray.h"
#include "re_ir.h"
#include "xmalloc.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

bool post_process(ParseState* ps) {
  if (!pp_inline_macros(ps) || !pp_auto_tag_branches(ps)) {
    return false;
  }
  pp_extract_prefixes(ps);
  return pp_validate_ll_rules(ps) && pp_check_ll1_conflicts(ps) && pp_validate_vpa_scopes(ps) && pp_match_scopes(ps) &&
         pp_check_examples(ps);
}

// --- Macros ---

static VpaUnit _clone_unit(VpaUnit unit) {
  unit.re = re_ir_clone(unit.re);
  unit.lookahead.re = re_ir_clone(unit.lookahead.re);
  unit.action_units = darray_concat(darray_new(sizeof(int32_t), 0), unit.action_units);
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
static bool _expand_macros(ParseState* ps, VpaScope* scope, bool* is_open) {
  size_t scope_at = (size_t)(scope - ps->vpa.scopes);
  is_open[scope_at] = true;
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
    } else if (_expand_macros(ps, macro, is_open)) {
      for (size_t j = 0; j < darray_size(macro->children); j++) {
        darray_push(units, _clone_unit(macro->children[j]));
      }
    }
    XFREE(unit.macro_name);
  }
  darray_del(scope->children);
  scope->children = units;
  is_open[scope_at] = false;
  return !ps->error[0];
}

bool pp_inline_macros(ParseState* ps) {
  VpaScopes scopes = ps->vpa.scopes;
  for (size_t i = 0; i < darray_size(scopes); i++) {
    if (scopes[i].is_macro && _find_macro(ps, scopes[i].name) != &scopes[i]) {
      parse_error(ps, scopes[i].source_line, scopes[i].source_col, "macro %s is already defined", scopes[i].name);
    }
  }
  bool* is_open = darray_new(sizeof(bool), darray_size(scopes));
  for (size_t i = 0; i < darray_size(scopes) && _expand_macros(ps, &scopes[i], is_open); i++) {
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

static bool _is_literal(ParseState* ps, LlSymbol symbol) {
  return symbol > 0 && bitset_contains(ps->literals, (uint32_t)symbol);
}

// Of a rule, scope or token
static const char* _symbol_name(ParseState* ps, LlSymbol symbol) {
  if (symbol < 0) {
    return ps->ll_rules[-symbol - 1].name;
  }
  return symbol <= (int32_t)symtab_count(&ps->vpa.tokens) ? symtab_get(&ps->vpa.tokens, symbol)
                                                          : _scope(ps, symbol)->name;
}

// As written in the grammar
static Name _term_name(ParseState* ps, int32_t term_id) {
  const char* text = _symbol_name(ps, term_id);
  Name name;
  if (_is_literal(ps, term_id)) {
    snprintf(name.text, sizeof(name.text), "\"%s\"", text + strlen("lit."));
  } else {
    bool is_token = term_id <= (int32_t)symtab_count(&ps->vpa.tokens);
    snprintf(name.text, sizeof(name.text), "%s%s", is_token ? "@" : "", text);
  }
  return name;
}

// --- Tags ---

static void _tag_branch(ParseState* ps, LlRule* rule, LlBranch* branch, Bitset* used) {
  int32_t line = branch->source_line;
  int32_t col = branch->source_col;
  if (!branch->tag_id) { // so it is not empty
    LlSymbol first = branch->units[0].symbol;
    if (_is_literal(ps, first)) {
      parse_error(ps, line, col, "a branch that starts with a string needs a tag");
      return;
    }
    branch->tag_id = symtab_intern(&ps->tags, _symbol_name(ps, first));
  }
  const char* tag = symtab_get(&ps->tags, branch->tag_id);
  if (is_c_keyword(tag)) {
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

// --- Common prefixes ---

// How many units both begin with.
static size_t _shared_size(LlUnits a, LlUnits b) {
  size_t size = 0;
  while (size < darray_size(a) && size < darray_size(b) && a[size].symbol == b[size].symbol &&
         a[size].multiplier == b[size].multiplier && a[size].separator == b[size].separator) {
    size++;
  }
  return size;
}

static LlUnits _slice(LlUnits units, size_t start, size_t end) {
  LlUnits slice = darray_new(sizeof(LlUnit), 0);
  for (size_t i = start; i < end; i++) {
    darray_push(slice, units[i]);
  }
  return slice;
}

// `x b | x c | y` => `x [ b | c ] | y`, for neighbours only: a branch between them comes first if it matches too.
// Branches keep their tags, the new one has none.
static LlBranches _extract_prefixes(LlBranches branches) {
  LlBranches extracted = darray_new(sizeof(LlBranch), 0);
  for (size_t i = 0, next; i < darray_size(branches); i = next) {
    LlBranch branch = branches[i];
    size_t shared_size = darray_size(branch.units);
    for (next = i + 1; next < darray_size(branches); next++) {
      size_t size = _shared_size(branch.units, branches[next].units);
      if (!size) {
        break;
      }
      shared_size = size < shared_size ? size : shared_size;
    }
    if (next > i + 1) {
      LlUnit rest = {.branches = darray_new(sizeof(LlBranch), 0),
                     .source_line = branch.source_line,
                     .source_col = branch.source_col};
      branch.tag_id = 0;
      branch.units = _slice(branch.units, 0, shared_size);
      for (size_t j = i; j < next; j++) {
        LlUnits units = branches[j].units;
        branches[j].units = _slice(units, shared_size, darray_size(units));
        darray_del(units);
        darray_push(rest.branches, branches[j]);
      }
      rest.branches = _extract_prefixes(rest.branches);
      darray_push(branch.units, rest);
    }
    darray_push(extracted, branch);
  }
  darray_del(branches);
  return extracted;
}

void pp_extract_prefixes(ParseState* ps) {
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    LlUnits units = ps->ll_rules[i].units;
    for (size_t j = 0; j < darray_size(units); j++) {
      if (units[j].branches) {
        units[j].branches = _extract_prefixes(units[j].branches);
      }
    }
  }
}

// --- [[ll]] ---

// The next letter of the name in camel case, 0 at the end. Moves `at` behind it.
static int _next_camel(const char* name, size_t* at) {
  bool is_start = !*at;
  for (; name[*at] == '_'; ++*at) {
    is_start = true;
  }
  int letter = (uint8_t)name[*at];
  *at += letter != 0;
  return is_start ? toupper(letter) : letter;
}

static bool _same_camel(const char* a, const char* b) {
  size_t at_a = 0;
  size_t at_b = 0;
  int letter;
  do {
    letter = _next_camel(a, &at_a);
    if (letter != _next_camel(b, &at_b)) {
      return false;
    }
  } while (letter);
  return true;
}

// Rules are types in C: the prefix and the name in camel case.
static void _check_type_name(ParseState* ps, size_t rule_at) {
  LlRule* rule = &ps->ll_rules[rule_at];
  // in the header already, see header_gen.c and tree_gen.c
  static const char* taken[] = {"Tree", "Span",  "Version",   "Ref",      "Slice",   "User",
                                "Edit", "Error", "ErrorKind", "Rejected", "Skipped", "Unclosed"};
  for (size_t i = 0; i < sizeof(taken) / sizeof(taken[0]); i++) {
    if (_same_camel(rule->name, taken[i])) {
      parse_error(ps, rule->source_line, rule->source_col, "rule %s has the name of a type in the header, rename it",
                  rule->name);
    }
  }
  for (size_t i = 0; i < rule_at; i++) {
    if (_same_camel(rule->name, ps->ll_rules[i].name)) {
      parse_error(ps, rule->source_line, rule->source_col, "rules %s and %s have the same name in C, rename one",
                  rule->name, ps->ll_rules[i].name);
    }
  }
}

// All tokens and rules used become field names.
static void _check_names(ParseState* ps, LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlSymbol symbols[] = {units[i].symbol, units[i].separator};
    for (size_t j = 0; j < 2; j++) {
      const char* name = symbols[j] ? _symbol_name(ps, symbols[j]) : "";
      if (is_c_keyword(name)) {
        parse_error(ps, units[i].source_line, units[i].source_col, "%s is a C keyword, rename it", name);
      } else if (strcmp(name, "is") == 0) {
        parse_error(ps, units[i].source_line, units[i].source_col, "is holds the tags in C, rename it");
      }
    }
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      _check_names(ps, units[i].branches[j].units);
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
    _check_type_name(ps, i);
    if (rule->is_sorry && !rule->scope_id) {
      parse_error(ps, line, col, "rule %s is `sorry`, but there is no scope with this name", rule->name);
    }
    _check_names(ps, rule->units);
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

// Also as effects of user hooks. `has_ended`: an .end may have run before the units.
static bool _can_fail_behind_end(ParseState* ps, VpaActionUnits units, bool* has_ended) {
  for (size_t i = 0; i < darray_size(units); i++) {
    if (units[i] == -HOOK_ID_END) {
      *has_ended = true;
    } else if (units[i] == -HOOK_ID_FAIL) {
      if (*has_ended) {
        return true;
      }
    } else if (units[i] < 0 && _can_fail_behind_end(ps, _effects(ps, -units[i]), has_ended)) {
      return true;
    }
  }
  return false;
}

static bool _is_main(VpaScope* scope) { return strcmp(scope->name, "main") == 0; }

static bool _has_leader(VpaScope* scope) { return scope->leader.action_units; }

static void _check_lookahead(ParseState* ps, VpaUnit* unit) {
  int32_t scope_id = unit->lookahead.scope_id;
  if (scope_id && (_is_main(_scope(ps, scope_id)) || _has_leader(_scope(ps, scope_id)))) {
    parse_error(ps, unit->source_line, unit->source_col, "a lookahead can't try scope %s, only one without a leader",
                _scope(ps, scope_id)->name);
  }
}

static void _check_leader(ParseState* ps, VpaScope* scope) {
  VpaUnit* leader = &scope->leader;
  int32_t line = scope->source_line;
  int32_t col = scope->source_col;
  if (!_has_leader(scope)) {
    return;
  }
  if (_is_main(scope)) {
    parse_error(ps, line, col, "scope main begins with the input, nothing can stand in front of its {");
  }
  if (!_has_hook(ps, leader->action_units, HOOK_ID_BEGIN)) {
    parse_error(ps, line, col, "scope %s has no .begin", scope->name);
  }
  if (_can_be_empty(leader->re, ps->vpa.re_frags)) { // no regexp for EOF
    parse_error(ps, line, col, "scope %s must begin with at least one character", scope->name);
  }
  _check_lookahead(ps, leader);
}

static void _check_line(ParseState* ps, VpaUnit* unit) {
  int32_t line = unit->source_line;
  int32_t col = unit->source_col;
  _check_lookahead(ps, unit);
  if (unit->kind == VPA_CALL) {
    VpaScope* callee = _scope(ps, unit->call_scope_id);
    if (darray_size(unit->action_units)) {
      parse_error(ps, line, col, "a scope call can't have actions, they belong to the scope");
    }
    if (!_has_leader(callee)) {
      parse_error(ps, line, col, "scope %s can't be called, it has no leader", callee->name);
    }
  } else if (_has_hook(ps, unit->action_units, HOOK_ID_BEGIN)) {
    parse_error(ps, line, col, ".begin is only for the start of a scope");
  }
}

// A scope call matches the leader of the callee, so it has its lookahead.
static VpaLookahead* _lookahead(ParseState* ps, VpaUnit* unit) {
  return unit->kind == VPA_CALL ? &_scope(ps, unit->call_scope_id)->leader.lookahead : &unit->lookahead;
}

// The lexer stays where it is after such a line.
static bool _consumes_nothing(ParseState* ps, VpaUnit* unit) {
  return unit->kind == VPA_EOF || (unit->kind == VPA_RE && _can_be_empty(unit->re, ps->vpa.re_frags));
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
    if (_consumes_nothing(ps, unit)) {
      bool* has_one = unit->kind == VPA_EOF ? &has_eof : &has_empty;
      if (*has_one) {
        parse_error(ps, line, col, "scope %s has more than one %s", scope->name,
                    unit->kind == VPA_EOF ? "EOF line" : "line that can match nothing");
      }
      *has_one = true;
      // not as an effect: the hook may choose another one, and the lexer would stay here forever
      if (!_has_builtin(unit->action_units, HOOK_ID_END) && !_has_builtin(unit->action_units, HOOK_ID_FAIL)) {
        parse_error(ps, line, col, "this line can match nothing, so it needs .end or .fail");
      }
      // at the end of input, .fail would close the scope around the one it reports
      if (_can_fail_behind_end(ps, unit->action_units, &(bool){false})) {
        parse_error(ps, line, col, "this line can match nothing, so .fail can't stand behind .end");
      }
    }
    lookahead_size += _lookahead(ps, unit)->kind != VPA_LOOKAHEAD_NONE;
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

static void _reach(ParseState* ps, VpaScope* scope, Bitset* reached);

static void _reach_id(ParseState* ps, int32_t scope_id, Bitset* reached) {
  if (scope_id && !bitset_contains(reached, (uint32_t)scope_id)) {
    bitset_add_bit(reached, (uint32_t)scope_id);
    _reach(ps, _scope(ps, scope_id), reached);
  }
}

// What it calls and tries, directly or not
static void _reach(ParseState* ps, VpaScope* scope, Bitset* reached) {
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    _reach_id(ps, scope->children[i].call_scope_id, reached);
    _reach_id(ps, _lookahead(ps, &scope->children[i])->scope_id, reached);
  }
}

bool pp_is_recursive_trial(ParseState* ps, VpaScope* scope) {
  Bitset* reached = bitset_new();
  _reach(ps, scope, reached);
  bool is_recursive = !_has_leader(scope) && bitset_contains(reached, (uint32_t)scope->scope_id);
  bitset_del(reached);
  return is_recursive;
}

// The trial that begins where the scope does, NULL = none. Only a line that can match nothing starts one there.
static VpaScope* _first_trial(ParseState* ps, VpaScope* scope) {
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    VpaUnit* unit = &scope->children[i];
    if (unit->lookahead.scope_id && _consumes_nothing(ps, unit)) {
      return _scope(ps, unit->lookahead.scope_id);
    }
  }
  return NULL;
}

static void _check_first_trials(ParseState* ps, VpaScope* scope) {
  VpaScope* trial = _first_trial(ps, scope);
  for (size_t i = 0; trial && i < darray_size(ps->vpa.scopes); i++) {
    if (trial == scope) {
      parse_error(ps, scope->source_line, scope->source_col,
                  "the trial of scope %s starts itself again before it reads anything", scope->name);
    }
    trial = _first_trial(ps, trial);
  }
}

bool pp_validate_vpa_scopes(ParseState* ps) {
  Symtab names;
  symtab_init(&names, 0);
  Bitset* reached = bitset_new();
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaScope* scope = &ps->vpa.scopes[i];
    if (symtab_find(&names, scope->name) >= 0) {
      parse_error(ps, scope->source_line, scope->source_col, "scope %s is already defined", scope->name);
    }
    symtab_intern(&names, scope->name);
    for (size_t j = 0; j < i; j++) { // enum constants in upper case
      if (strcasecmp(ps->vpa.scopes[j].name, scope->name) == 0) {
        parse_error(ps, scope->source_line, scope->source_col, "scopes %s and %s have the same name in C, rename one",
                    scope->name, ps->vpa.scopes[j].name);
      }
    }
    _check_leader(ps, scope);
    _check_lines(ps, scope);
    _check_first_trials(ps, scope);
    if (_is_main(scope)) {
      _reach(ps, scope, reached);
    }
  }
  if (symtab_find(&names, "main") < 0) {
    parse_error(ps, 1, 1, "there is no scope main");
  }
  symtab_free(&names);
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaScope* scope = &ps->vpa.scopes[i];
    if (!_is_main(scope) && !bitset_contains(reached, (uint32_t)scope->scope_id)) {
      parse_error(ps, scope->source_line, scope->source_col, "scope %s is not reachable from main", scope->name);
    }
  }
  bitset_del(reached);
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

// Returns the places after this unit, 0 = it never gets there.
static int32_t _emit_unit(ParseState* ps, int32_t unit, int32_t places, Emitted e) {
  if (!places) {
    return 0;
  }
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
    LlRule* rule = &ps->ll_rules[i];
    if (!rule->scope_id) {
      continue;
    }
    VpaScope* scope = _scope(ps, rule->scope_id);
    scope->has_parser = true;
    if (!_is_main(scope) && !_has_leader(scope)) {
      parse_error(ps, rule->source_line, rule->source_col, "scope %s is only tried, so it has no tokens for a rule",
                  rule->name);
    }
  }
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    if (ps->ll_rules[i].scope_id && !ps->ll_rules[i].is_sorry) {
      _match_scope(ps, &ps->ll_rules[i]);
    }
  }
  return !ps->error[0];
}

// --- %example ---

static bool _is_predicate(ParseState* ps, int32_t hook_id) {
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaUnits units = ps->vpa.scopes[i].children;
    for (size_t j = 0; j < darray_size(units); j++) {
      if (_lookahead(ps, &units[j])->hook_id == hook_id) {
        return true;
      }
    }
  }
  return false;
}

// What the hook returns to get these effects
static uint32_t _effect_bits(ParseState* ps, HookExample* example, VpaActionUnits declared) {
  uint32_t bits = 0;
  for (size_t i = 0; i < darray_size(example->effects); i++) {
    size_t bit = 0;
    while (bit < darray_size(declared) && declared[bit] != example->effects[i]) {
      bit++;
    }
    if (bit == darray_size(declared)) {
      parse_error(ps, example->source_line, example->source_col, "the %%effect of .%s doesn't have all of these",
                  symtab_get(&ps->vpa.hooks, example->hook_id));
      return 0;
    }
    bits |= UINT32_C(1) << bit;
  }
  return bits;
}

static bool _is_same_example(const HookExample* a, const HookExample* b) {
  size_t size = darray_size(a->text);
  return a->hook_id == b->hook_id && size == darray_size(b->text) && memcmp(a->text, b->text, size) == 0;
}

bool pp_check_examples(ParseState* ps) {
  for (size_t i = 0; i < darray_size(ps->examples); i++) {
    HookExample* example = &ps->examples[i];
    const char* hook = symtab_get(&ps->vpa.hooks, example->hook_id);
    int32_t line = example->source_line;
    int32_t col = example->source_col;
    VpaActionUnits declared = _effects(ps, example->hook_id);
    if (example->effects) {
      example->result = _effect_bits(ps, example, declared);
    } else if (declared) {
      parse_error(ps, line, col, "hook .%s has an %%effect, so name its effects instead of true", hook);
    } else if (!_is_predicate(ps, example->hook_id)) {
      parse_error(ps, line, col, "true is for a hook behind & or !, .%s is none", hook);
    } else {
      example->result = 1;
    }
    for (size_t j = 0; j < i; j++) {
      if (_is_same_example(&ps->examples[j], example)) {
        parse_error(ps, line, col, "hook .%s already has an example for this text", hook);
      }
    }
  }
  return !ps->error[0];
}

bool pp_does_result_matter(ParseState* ps, int32_t hook_id) {
  return _effects(ps, hook_id) || _is_predicate(ps, hook_id);
}

bool pp_lacks_example(ParseState* ps, int32_t hook_id) {
  for (size_t i = 0; i < darray_size(ps->examples); i++) {
    if (ps->examples[i].hook_id == hook_id) {
      return false;
    }
  }
  return pp_does_result_matter(ps, hook_id);
}

int32_t pp_hook_without_example(ParseState* ps) {
  for (int32_t hook_id = HOOK_ID_FIRST_USER; hook_id <= (int32_t)symtab_count(&ps->vpa.hooks); hook_id++) {
    if (pp_lacks_example(ps, hook_id)) {
      return hook_id;
    }
  }
  return 0;
}
