#include "darray.h"
#include "ll_intern.h"
#include "xmalloc.h"

#include <string.h>

#define MAX_CHOICE_BITSIZE 32
#define END_OF_SCOPE 0 // as a term in FIRST / FOLLOW sets

static LlRow* _row(LlTable* t, LlSymbol symbol) { return &t->rows[-symbol - 1]; }

// The row a symbol stands for, looking through scopes. NULL for a token.
static LlRow* _definition(LlTable* t, LlSymbol symbol) {
  if (symbol > 0) {
    symbol = (size_t)symbol < darray_size(t->scope_rows) ? t->scope_rows[symbol] : 0;
  }
  return symbol ? _row(t, symbol) : NULL;
}

// --- Lower rules to rows ---

static LlSymbol _add_row(LlTable* t, int32_t rule_id, int32_t source_line, int32_t source_col) {
  LlRow row = {
      .rule_id = rule_id,
      .source_line = source_line,
      .source_col = source_col,
      .first = bitset_new(),
      .follow = bitset_new(),
      .left = bitset_new(),
      .productions = darray_new(sizeof(LlProduction), 0),
  };
  darray_push(t->rows, row);
  return -(LlSymbol)darray_size(t->rows);
}

static LlProduction* _add_production(LlTable* t, LlSymbol row_symbol, LlSymbols symbols) {
  LlRow* row = _row(t, row_symbol);
  LlProduction production = {.symbols = symbols, .predict = bitset_new(), .lhs_at = -1};
  darray_push(row->productions, production);
  return &row->productions[darray_size(row->productions) - 1];
}

static LlSymbols _new_symbols(void) { return darray_new(sizeof(LlSymbol), 0); }

static LlSymbols _lower_units(LlTable* t, int32_t rule_id, LlUnits units);

static LlSymbol _lower_group(LlTable* t, int32_t rule_id, LlUnit* unit) {
  LlSymbol group = _add_row(t, rule_id, unit->source_line, unit->source_col);
  LlRow* rule = _row(t, -rule_id);
  _row(t, group)->choice_offset = rule->choice_bitsize;
  rule->choice_bitsize += ll_group_bitsize(unit);
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    LlSymbols symbols = _lower_units(t, rule_id, unit->branches[i].units);
    _add_production(t, group, symbols)->choice = (int32_t)i;
  }
  return group;
}

// lhs?       => maybe = lhs | <empty>
// lhs+<sep>  => plus = lhs more             more = sep lhs more | <empty>
// lhs*<sep>  => star = lhs more | <empty>
static LlSymbol _lower_unit(LlTable* t, int32_t rule_id, LlUnit* unit) {
  LlSymbol lhs = unit->symbol ? unit->symbol : _lower_group(t, rule_id, unit);
  if (unit->multiplier == LL_ONCE) {
    return lhs;
  }
  bool is_repetition = unit->multiplier != LL_MAYBE;
  LlSymbols symbols = _new_symbols();
  darray_push(symbols, lhs);
  if (is_repetition) {
    LlSymbol more = _add_row(t, rule_id, unit->source_line, unit->source_col);
    darray_push(symbols, more);
    LlSymbols round = _new_symbols();
    if (unit->separator) {
      darray_push(round, unit->separator);
    }
    darray_push(round, lhs);
    darray_push(round, more);
    _add_production(t, more, round)->lhs_at = unit->separator ? 1 : 0;
    _add_production(t, more, _new_symbols());
  }

  LlSymbol row = _add_row(t, rule_id, unit->source_line, unit->source_col);
  LlProduction* production = _add_production(t, row, symbols);
  production->is_node = is_repetition;
  production->lhs_at = is_repetition ? 0 : -1;
  if (unit->multiplier != LL_PLUS) {
    production->choice = 1;
    _row(t, row)->choice_offset = _row(t, -rule_id)->choice_bitsize++;
    _add_production(t, row, _new_symbols());
  }
  return row;
}

static LlSymbols _lower_units(LlTable* t, int32_t rule_id, LlUnits units) {
  LlSymbols symbols = _new_symbols();
  for (size_t i = 0; i < darray_size(units); i++) {
    darray_push(symbols, _lower_unit(t, rule_id, &units[i]));
  }
  return symbols;
}

static LlTable* _lower(LlRules rules) {
  LlTable* t = XCALLOC(1, sizeof(LlTable));
  t->rows = darray_new(sizeof(LlRow), 0);
  t->scope_rows = _new_symbols();
  for (size_t i = 0; i < darray_size(rules); i++) {
    LlRule* rule = &rules[i];
    LlRow* row = _row(t, _add_row(t, (int32_t)i + 1, rule->source_line, rule->source_col));
    row->reachable = strcmp(rule->name, "main") == 0;
    row->can_finish = rule->is_sorry;
    if (rule->scope_id) {
      bitset_add_bit(row->follow, END_OF_SCOPE);
      if ((size_t)rule->scope_id >= darray_size(t->scope_rows)) {
        t->scope_rows = darray_grow(t->scope_rows, (size_t)rule->scope_id + 1);
      }
      t->scope_rows[rule->scope_id] = -row->rule_id;
    }
  }
  for (size_t i = 0; i < darray_size(rules); i++) {
    if (!rules[i].is_sorry) {
      int32_t rule_id = (int32_t)i + 1;
      LlSymbols symbols = _lower_units(t, rule_id, rules[i].units);
      _add_production(t, -rule_id, symbols)->is_node = true;
    }
  }
  return t;
}

bool ll_is_optional(const LlUnit* unit) { return unit->multiplier == LL_MAYBE || unit->multiplier == LL_STAR; }

bool ll_is_repetition(const LlUnit* unit) { return unit->multiplier == LL_PLUS || unit->multiplier == LL_STAR; }

int32_t ll_choice_bitsize(LlUnits units) {
  int32_t bitsize = 0;
  for (size_t i = 0; i < darray_size(units); i++) {
    bitsize += units[i].branches ? ll_group_bitsize(&units[i]) : ll_is_optional(&units[i]);
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      bitsize += ll_choice_bitsize(units[i].branches[j].units);
    }
  }
  return bitsize;
}

LlRule* ll_definition(LlRules rules, LlSymbol symbol) {
  if (symbol < 0) {
    return &rules[-symbol - 1];
  }
  for (size_t i = 0; i < darray_size(rules); i++) {
    if (rules[i].scope_id == symbol) {
      return &rules[i];
    }
  }
  return NULL;
}

// --- Analyze ---

// Left to right: what the production adds to its row.
static void _derive(LlTable* t, LlRow* row, LlProduction* production) {
  bool nullable = true;
  bool can_finish = true;
  for (size_t i = 0; i < darray_size(production->symbols); i++) {
    LlSymbol symbol = production->symbols[i];
    LlRow* definition = _definition(t, symbol);
    can_finish &= !definition || definition->can_finish;
    if (nullable && symbol > 0) {
      bitset_add_bit(row->first, (uint32_t)symbol);
    } else if (nullable) {
      bitset_or_into(row->first, definition->first);
      bitset_or_into(row->left, definition->left);
      bitset_add_bit(row->left, (uint32_t)-symbol);
    }
    nullable &= symbol < 0 && definition->nullable;
  }
  row->nullable |= nullable;
  row->can_finish |= can_finish;
}

// Right to left: what each symbol gets from its caller, ending up with the terms that choose the production.
static void _predict(LlTable* t, LlRow* row, LlProduction* production) {
  Bitset* next = bitset_new();
  bitset_or_into(next, row->follow);
  for (size_t i = darray_size(production->symbols); i-- > 0;) {
    LlSymbol symbol = production->symbols[i];
    LlRow* definition = _definition(t, symbol);
    if (definition) {
      definition->reachable |= row->reachable;
    }
    if (symbol < 0) {
      bitset_or_into(definition->follow, next);
    }
    if (symbol > 0 || !definition->nullable) {
      bitset_del(next);
      next = bitset_new();
    }
    if (symbol > 0) {
      bitset_add_bit(next, (uint32_t)symbol);
    } else {
      bitset_or_into(next, definition->first);
    }
  }
  bitset_del(production->predict);
  production->predict = next;
}

// Facts only get added, so the analysis is done when a sweep leaves the count unchanged.
// FIRST flows from callee to caller, FOLLOW and reachability back. Callees mostly come later, hence the two directions.
static size_t _sweep(LlTable* t) {
  size_t fact_size = 0;
  for (size_t i = darray_size(t->rows); i-- > 0;) {
    LlRow* row = &t->rows[i];
    for (size_t j = 0; j < darray_size(row->productions); j++) {
      _derive(t, row, &row->productions[j]);
    }
  }
  for (size_t i = 0; i < darray_size(t->rows); i++) {
    LlRow* row = &t->rows[i];
    for (size_t j = 0; j < darray_size(row->productions); j++) {
      _predict(t, row, &row->productions[j]);
    }
  }
  for (size_t i = 0; i < darray_size(t->rows); i++) {
    LlRow* row = &t->rows[i];
    fact_size += (size_t)row->reachable + row->nullable + row->can_finish;
    fact_size += bitset_size(row->first) + bitset_size(row->follow) + bitset_size(row->left);
  }
  return fact_size;
}

static void _analyze(LlTable* t) {
  size_t fact_size = 0;
  for (size_t new_size; (new_size = _sweep(t)) != fact_size;) {
    fact_size = new_size;
  }
}

// --- Check ---

static bool _production_nullable(LlTable* t, LlProduction* production) {
  for (size_t i = 0; i < darray_size(production->symbols); i++) {
    LlSymbol symbol = production->symbols[i];
    if (symbol > 0 || !_row(t, symbol)->nullable) {
      return false;
    }
  }
  return true;
}

static bool _has_empty_not_last(LlTable* t, LlRow* row) {
  for (size_t i = 0; i + 1 < darray_size(row->productions); i++) {
    if (_production_nullable(t, &row->productions[i])) {
      return true;
    }
  }
  return false;
}

static bool _is_nullable_interlace(LlTable* t, LlRow* row) {
  if (!darray_size(row->productions) || row->productions[0].lhs_at != 1) {
    return false;
  }
  LlSymbols symbols = row->productions[0].symbols; // separator, lhs, row
  return symbols[0] < 0 && symbols[1] < 0 && _row(t, symbols[0])->nullable && _row(t, symbols[1])->nullable;
}

// The first term that chooses two productions, 0 = none: with empty branches last, END_OF_SCOPE chooses at most one.
static int32_t _conflict_term(LlRow* row) {
  Bitset* seen = bitset_new();
  uint32_t term_id = 0;
  for (size_t i = 0; i < darray_size(row->productions) && !term_id; i++) {
    Bitset* both = bitset_and(seen, row->productions[i].predict);
    if (bitset_size(both)) {
      while (!bitset_contains(both, term_id)) {
        term_id++;
      }
    }
    bitset_del(both);
    bitset_or_into(seen, row->productions[i].predict);
  }
  bitset_del(seen);
  return (int32_t)term_id;
}

// `main = a`, `a = @x a`: neither finishes, but `a` is to blame. Following unfinished symbols ends up in such a loop.
static LlRow* _unfinished_loop(LlTable* t, LlRow* row) {
  for (size_t step = 0; step < darray_size(t->rows); step++) {
    LlSymbols symbols = row->productions[0].symbols;
    size_t i = 0;
    while (!_definition(t, symbols[i]) || _definition(t, symbols[i])->can_finish) {
      i++;
    }
    row = _definition(t, symbols[i]);
  }
  return _row(t, -row->rule_id);
}

static bool _violates(LlTable* t, LlRow* row, LlErrorKind kind) {
  switch (kind) {
  case LL_UNREACHABLE:
    return !row->reachable;
  case LL_TOO_MANY_CHOICES:
    return row->choice_bitsize > MAX_CHOICE_BITSIZE;
  case LL_NULLABLE_INTERLACE:
    return _is_nullable_interlace(t, row);
  case LL_LEFT_RECURSION:
    return bitset_contains(row->left, (uint32_t)(row - t->rows) + 1);
  case LL_NEVER_FINISHES:
    return !row->can_finish;
  case LL_EMPTY_NOT_LAST:
    return _has_empty_not_last(t, row);
  case LL_CONFLICT:
    break;
  }
  return _conflict_term(row) != 0;
}

static bool _check(LlTable* t, LlError* error) {
  for (LlErrorKind kind = LL_UNREACHABLE; kind <= LL_CONFLICT; kind++) {
    for (size_t i = 0; i < darray_size(t->rows); i++) {
      LlRow* row = &t->rows[i];
      if (!_violates(t, row, kind)) {
        continue;
      }
      if (kind == LL_NEVER_FINISHES) {
        row = _unfinished_loop(t, row);
      }
      *error = (LlError){
          .kind = kind,
          .rule_id = row->rule_id,
          .term_id = kind == LL_CONFLICT ? _conflict_term(row) : 0,
          .choice_bitsize = kind == LL_TOO_MANY_CHOICES ? row->choice_bitsize : 0,
          .source_line = row->source_line,
          .source_col = row->source_col,
      };
      return false;
    }
  }
  return true;
}

LlTable* ll_compile(LlRules rules, LlError* error) {
  LlTable* t = _lower(rules);
  _analyze(t);
  if (_check(t, error)) {
    return t;
  }
  ll_table_del(t);
  return NULL;
}

void ll_table_del(LlTable* t) {
  if (!t) {
    return;
  }
  for (size_t i = 0; i < darray_size(t->rows); i++) {
    LlRow* row = &t->rows[i];
    for (size_t j = 0; j < darray_size(row->productions); j++) {
      darray_del(row->productions[j].symbols);
      bitset_del(row->productions[j].predict);
    }
    darray_del(row->productions);
    bitset_del(row->first);
    bitset_del(row->follow);
    bitset_del(row->left);
  }
  darray_del(t->rows);
  darray_del(t->scope_rows);
  XFREE(t);
}
