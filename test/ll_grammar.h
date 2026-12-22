// Grammars for tests: read from strings, random ones, and a PEG matcher.
#pragma once

#include "../src/darray.h"
#include "../src/ll.h"
#include <stdio.h>
#include <string.h>

// --- Grammars as strings ---
//
// "M!=aB?; B=[a|b]+<c>; S!=~": rules are A-Z and the first one is main, `!` marks a scope, `~` is sorry.
// Tokens are a-z. Term ids: a = 1 .. z = 26, scope A = 27 .. scope Z = 52. source_col is the offset in the string.

typedef struct {
  const char* src;
  const char* p;
  int32_t symbols[128]; // by rule letter
} Reader;

static LlUnits _read_units(Reader* r);

static LlSymbol _read_symbol(Reader* r) {
  char c = *r->p++;
  return c >= 'a' ? c - 'a' + 1 : r->symbols[(int32_t)c];
}

static LlUnit _read_unit(Reader* r) {
  LlUnit unit = {.source_line = 1, .source_col = (int32_t)(r->p - r->src)};
  if (*r->p == '[') {
    unit.branches = darray_new(sizeof(LlBranch), 0);
    do {
      r->p++;
      LlBranch branch = {.units = _read_units(r)};
      darray_push(unit.branches, branch);
    } while (*r->p == '|');
    r->p++;
  } else {
    unit.symbol = _read_symbol(r);
  }
  const char* multiplier = *r->p ? strchr("?*+", *r->p) : NULL;
  if (multiplier) {
    unit.multiplier = (LlMultiplier[]){LL_MAYBE, LL_STAR, LL_PLUS}[multiplier - "?*+"];
    r->p++;
  }
  if (*r->p == '<') {
    r->p++;
    unit.separator = _read_symbol(r);
    r->p++;
  }
  return unit;
}

static LlUnits _read_units(Reader* r) {
  LlUnits units = darray_new(sizeof(LlUnit), 0);
  while (*r->p && !strchr(";|]", *r->p)) {
    LlUnit unit = _read_unit(r);
    darray_push(units, unit);
  }
  return units;
}

static LlRules _read(const char* src) {
  static char names[128][2];
  Reader r = {.src = src};
  LlRules rules = darray_new(sizeof(LlRule), 0);
  for (const char* p = src; p; p = strchr(p, ';') ? strchr(p, ';') + 1 : NULL) {
    int32_t letter = *p;
    names[letter][0] = *p;
    LlRule rule = {
        .name = darray_size(rules) ? names[letter] : "main",
        .scope_id = p[1] == '!' ? 27 + letter - 'A' : 0,
        .is_sorry = strncmp(p + 1, "!=~", 3) == 0,
        .source_line = 1,
        .source_col = (int32_t)(p - src),
    };
    darray_push(rules, rule);
    r.symbols[letter] = rule.scope_id ? rule.scope_id : -(int32_t)darray_size(rules);
  }
  for (size_t i = 0; i < darray_size(rules); i++) {
    r.p = strchr(src + rules[i].source_col, '=') + 1 + rules[i].is_sorry;
    rules[i].units = _read_units(&r);
  }
  return rules;
}

static void _del_units(LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      _del_units(units[i].branches[j].units);
    }
    darray_del(units[i].branches);
  }
  darray_del(units);
}

static void _del_rules(LlRules rules) {
  for (size_t i = 0; i < darray_size(rules); i++) {
    _del_units(rules[i].units);
  }
  darray_del(rules);
}

// --- Random grammars ---

static uint32_t _rand(uint32_t* seed, uint32_t n) {
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed % n;
}

static char* _random_symbol(uint32_t* seed, char* p) {
  *p++ = "aabbccddeeABS"[_rand(seed, 13)];
  return p;
}

static char* _random_units(uint32_t* seed, char* p, bool allow_group) {
  for (uint32_t size = _rand(seed, 5) / 2; size; size--) {
    if (allow_group && _rand(seed, 3) == 0) {
      *p++ = '[';
      for (uint32_t branch = 1 + _rand(seed, 3); branch; branch--) {
        p = _random_units(seed, p, false);
        *p++ = branch > 1 ? '|' : ']';
      }
      continue;
    }
    p = _random_symbol(seed, p);
    char multiplier = "    ?*+"[_rand(seed, 7)];
    if (multiplier != ' ') {
      *p++ = multiplier;
    }
    if ((multiplier == '*' || multiplier == '+') && _rand(seed, 2)) {
      *p++ = '<';
      p = _random_symbol(seed, p);
      *p++ = '>';
    }
  }
  return p;
}

// Each rule mostly calls the next one, so that few are unreachable. S is a scope: a single term to the others.
[[maybe_unused]] static void _random_grammar(uint32_t* seed, char* p) {
  const char* heads[] = {"M!=", "A=", "B=", "S!="};
  for (int32_t i = 0; i < 4; i++) {
    p += sprintf(p, "%s", heads[i]);
    p = _random_units(seed, p, true);
    if (i < 3 && _rand(seed, 20)) {
      *p++ = heads[i + 1][0];
      p = _random_units(seed, p, true);
    }
    *p++ = ';';
  }
  p[-1] = 0;
}

// PEG semantics straight from the rules: greedy, first matching branch, returns the end or -1.
static int32_t _peg_units(LlRules rules, LlUnits units, const int32_t* input, int32_t at);

static int32_t _peg_symbol(LlRules rules, LlSymbol symbol, const int32_t* input, int32_t at) {
  if (symbol < 0) {
    return _peg_units(rules, rules[-symbol - 1].units, input, at);
  }
  return input[at] == symbol ? at + 1 : -1;
}

static int32_t _peg_once(LlRules rules, LlUnit* unit, const int32_t* input, int32_t at) {
  if (unit->symbol) {
    return _peg_symbol(rules, unit->symbol, input, at);
  }
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    int32_t end = _peg_units(rules, unit->branches[i].units, input, at);
    if (end >= 0) {
      return end;
    }
  }
  return -1;
}

static int32_t _peg_unit(LlRules rules, LlUnit* unit, const int32_t* input, int32_t at) {
  int32_t end = _peg_once(rules, unit, input, at);
  if (end < 0) {
    return unit->multiplier == LL_MAYBE || unit->multiplier == LL_STAR ? at : -1;
  }
  while (unit->multiplier == LL_STAR || unit->multiplier == LL_PLUS) {
    int32_t next = unit->separator ? _peg_symbol(rules, unit->separator, input, end) : end;
    next = next < 0 ? -1 : _peg_once(rules, unit, input, next);
    if (next < 0) {
      break;
    }
    end = next;
  }
  return end;
}

static int32_t _peg_units(LlRules rules, LlUnits units, const int32_t* input, int32_t at) {
  for (size_t i = 0; i < darray_size(units) && at >= 0; i++) {
    at = _peg_unit(rules, &units[i], input, at);
  }
  return at;
}
