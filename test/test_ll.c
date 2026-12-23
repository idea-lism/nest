#include "../src/ll.c" // walks the table internals
#include "ll_grammar.h"
#include <assert.h>
#include <stdio.h>

#define TEST(name) static void name(void)
#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

static bool _compiles(const char* src, LlError* error) {
  LlRules rules = _read(src);
  LlTable* t = ll_compile(rules, error);
  bool ok = t != NULL;
  ll_table_del(t);
  _del_rules(rules);
  return ok;
}

static void _accept(const char* src) {
  LlError error = {0};
  if (!_compiles(src, &error)) {
    printf("%s: error kind %d, rule %d, term %d\n", src, error.kind, error.rule_id, error.term_id);
    assert(false);
  }
}

static LlError _reject(const char* src, LlErrorKind kind, int32_t rule_id, int32_t source_col) {
  LlError error = {0};
  bool ok = _compiles(src, &error);
  if (ok || error.kind != kind || error.rule_id != rule_id || error.source_col != source_col) {
    printf("%s: ok %d, kind %d, rule %d, col %d\n", src, ok, error.kind, error.rule_id, error.source_col);
    assert(false);
  }
  assert(error.source_line == 1);
  return error;
}

static void _reject_conflict(const char* src, int32_t rule_id, int32_t source_col, char term) {
  assert(_reject(src, LL_CONFLICT, rule_id, source_col).term_id == term - 'a' + 1);
}

// --- Each check ---

TEST(test_accepts) {
  _accept("M!=");
  _accept("M!=[a|b|]c");
  _accept("M!=a+<b>c*<d>");
  _accept("M!=aM?");       // right recursion
  _accept("M!=A?;A!=aA?"); // a scope in itself
  _accept("M!=A;A!=~");
}

TEST(test_unreachable) {
  _reject("M!=a;A=b", LL_UNREACHABLE, 2, 5);
  _reject("M!=a;A=bB;B=cA", LL_UNREACHABLE, 2, 5);
  _accept("M!=A;A!=B;B=b"); // through a scope
}

static void _expect_choice_bitsize(const char* src, int32_t choice_bitsize) {
  LlRules rules = _read(src);
  LlTable* t = _lower(rules);
  assert(t->rows[0].choice_bitsize == choice_bitsize);
  ll_table_del(t);
  _del_rules(rules);
}

TEST(test_choices) {
  _expect_choice_bitsize("M!=ab+", 0);
  _expect_choice_bitsize("M!=a?b*", 2);
  _expect_choice_bitsize("M!=[a]", 0);
  _expect_choice_bitsize("M!=[a|b]", 1);
  _expect_choice_bitsize("M!=[a|b|c]", 2);
  _expect_choice_bitsize("M!=[a|b|c|d]", 2);
  _expect_choice_bitsize("M!=[a|b?|c|d|e]", 4);
  // 29 optional units, and 5 branches need 3 bits
  _accept("M!=a?b?c?d?e?f?g?h?i?j?k?l?m?n?o?p?q?r?s?t?u?v?w?x?A*B*C*D*E*[y|z|F|G|H];"
          "A!=~;B!=~;C!=~;D!=~;E!=~;F!=~;G!=~;H!=~");
  LlError error = _reject("M!=a?b?c?d?e?f?g?h?i?j?k?l?m?n?o?p?q?r?s?t?u?v?w?x?A*B*C*D*E*I?[y|z|F|G|H];"
                          "A!=~;B!=~;C!=~;D!=~;E!=~;F!=~;G!=~;H!=~;I!=~",
                          LL_TOO_MANY_CHOICES, 1, 0);
  assert(error.choice_bitsize == 33);
}

TEST(test_nullable_interlace) {
  _reject("M!=A+<B>c;A=a?;B=b?", LL_NULLABLE_INTERLACE, 1, 3);
  _reject("M!=cA*<B>;A=a?;B=b?", LL_NULLABLE_INTERLACE, 1, 4);
  _accept("M!=A+<b>c;A=a?");
  _accept("M!=a+<B>c;B=b?");
}

TEST(test_left_recursion) {
  _reject("M!=A;A=[A|]", LL_LEFT_RECURSION, 2, 5);
  _reject("M!=A;A=[Aa|b]", LL_LEFT_RECURSION, 2, 5);
  _reject("M!=A;A=[B|a];B=[A|b]", LL_LEFT_RECURSION, 2, 5);
  _reject("M!=A;A=a?[Ab|c]", LL_LEFT_RECURSION, 2, 5);
  _reject("M!=bA*;A=a?", LL_LEFT_RECURSION, 1, 4); // repeats something empty
  _reject("M!=bA+;A=a?", LL_LEFT_RECURSION, 1, 4);
}

TEST(test_never_finishes) {
  _reject("M!=bA;A=aA", LL_NEVER_FINISHES, 2, 6);
  _reject("M!=bA;A=aB;B=[bA|cA]", LL_NEVER_FINISHES, 2, 6);
  _reject("M!=A;A!=aA", LL_NEVER_FINISHES, 2, 5); // through a scope
}

TEST(test_empty_not_last) {
  _reject("M!=a[|b]", LL_EMPTY_NOT_LAST, 1, 4);
  _reject("M!=[A|b];A=a?", LL_EMPTY_NOT_LAST, 1, 3);
  _reject("M!=A?;A=a?", LL_EMPTY_NOT_LAST, 1, 3);
  _accept("M!=[b|A];A=a?");
}

TEST(test_conflicts) {
  _reject_conflict("M!=[ba|bc]", 1, 3, 'b');
  _reject_conflict("M!=[A|bc];A=[a|b]", 1, 3, 'b');
  _reject_conflict("M!=c?A;A=[b|c]", 1, 3, 'c');
  _reject_conflict("M!=a+<b>b*", 1, 3, 'b');
  _reject_conflict("M!=a*a", 1, 3, 'a');
  _reject_conflict("M!=A;A=[aA[bA|]|c]", 2, 10, 'b'); // dangling else
  _accept("M!=A;A!=[aA[bA|]|c]");                     // scopes solve it: FOLLOW stops at a scope
}

// --- Random grammars ---

// Predictive parsing with the table. `input` ends with END_OF_SCOPE.
static bool _ll_match(LlTable* t, const int32_t* input) {
  LlSymbol stack[1024] = {-1};
  int32_t stack_size = 1;
  int32_t at = 0;
  for (int32_t step = 0; stack_size; step++) {
    assert(step < 1000 && stack_size < 1000); // terminates
    LlSymbol symbol = stack[--stack_size];
    if (symbol > 0) {
      if (input[at++] != symbol) {
        return false;
      }
      continue;
    }
    LlProductions productions = _row(t, symbol)->productions;
    size_t i = 0;
    while (i < darray_size(productions) && !bitset_contains(productions[i].predict, (uint32_t)input[at])) {
      i++;
    }
    if (i == darray_size(productions)) {
      return false;
    }
    for (size_t j = darray_size(productions[i].symbols); j-- > 0;) {
      stack[stack_size++] = productions[i].symbols[j];
    }
  }
  return input[at] == END_OF_SCOPE;
}

// FIRST / FOLLOW by plain graph search instead of a fixpoint.
static bool _ref_nullable(LlTable* t, LlSymbol symbol, size_t depth) {
  if (symbol > 0 || depth == 0) {
    return false;
  }
  LlProductions productions = _row(t, symbol)->productions;
  for (size_t i = 0; i < darray_size(productions); i++) {
    size_t j = 0;
    while (j < darray_size(productions[i].symbols) && _ref_nullable(t, productions[i].symbols[j], depth - 1)) {
      j++;
    }
    if (j == darray_size(productions[i].symbols)) {
      return true;
    }
  }
  return false;
}

typedef struct {
  LlTable* t;
  bool nullable[64];
  bool first_seen[64];
  bool follow_seen[64];
  Bitset* terms;
} Search;

// Adds what can start symbols[from..], returns whether all of it can be empty.
static bool _ref_first(Search* s, LlSymbols symbols, size_t from) {
  for (size_t i = from; i < darray_size(symbols); i++) {
    if (symbols[i] > 0) {
      bitset_add_bit(s->terms, (uint32_t)symbols[i]);
      return false;
    }
    int32_t row = -symbols[i] - 1;
    if (!s->first_seen[row]) {
      s->first_seen[row] = true;
      for (size_t j = 0; j < darray_size(s->t->rows[row].productions); j++) {
        _ref_first(s, s->t->rows[row].productions[j].symbols, 0);
      }
    }
    if (!s->nullable[row]) {
      return false;
    }
  }
  return true;
}

static void _ref_follow(Search* s, LlRules rules, int32_t row) {
  if (s->follow_seen[row]) {
    return;
  }
  s->follow_seen[row] = true;
  if ((size_t)row < darray_size(rules) && rules[row].scope_id) {
    bitset_add_bit(s->terms, END_OF_SCOPE);
  }
  for (size_t i = 0; i < darray_size(s->t->rows); i++) {
    LlProductions productions = s->t->rows[i].productions;
    for (size_t j = 0; j < darray_size(productions); j++) {
      for (size_t k = 0; k < darray_size(productions[j].symbols); k++) {
        if (productions[j].symbols[k] == -row - 1 && _ref_first(s, productions[j].symbols, k + 1)) {
          _ref_follow(s, rules, (int32_t)i);
        }
      }
    }
  }
}

// Checks every predict set. Returns whether some term chooses two productions of a row.
static bool _check_predict(LlTable* t, LlRules rules) {
  bool conflict = false;
  size_t row_size = darray_size(t->rows);
  Search base = {.t = t};
  assert(row_size <= 64);
  for (size_t i = 0; i < row_size; i++) {
    base.nullable[i] = _ref_nullable(t, -(LlSymbol)i - 1, 8);
  }
  for (size_t i = 0; i < row_size; i++) {
    LlProductions productions = t->rows[i].productions;
    uint32_t term_size = 0;
    Bitset* all = bitset_new();
    for (size_t j = 0; j < darray_size(productions); j++) {
      Search s = base;
      s.terms = bitset_new();
      if (_ref_first(&s, productions[j].symbols, 0)) {
        _ref_follow(&s, rules, (int32_t)i);
      }
      for (uint32_t term_id = 0; term_id < 64; term_id++) {
        assert(bitset_contains(s.terms, term_id) == bitset_contains(productions[j].predict, term_id));
      }
      term_size += bitset_size(s.terms);
      bitset_or_into(all, s.terms);
      bitset_del(s.terms);
    }
    conflict |= term_size != bitset_size(all);
    bitset_del(all);
  }
  return conflict;
}

TEST(test_random_grammars) {
  const int32_t terms[] = {1, 2, 3, 4, 5, 27 + 'S' - 'A'};
  uint32_t seed = 1;
  int32_t kinds[LL_CONFLICT + 1] = {0};
  int32_t accepted = 0;
  int32_t matched = 0;
  for (int32_t round = 0; round < 20000; round++) {
    char src[512];
    _random_grammar(&seed, src);
    LlRules rules = _read(src);
    LlTable* t = _lower(rules);
    _analyze(t);
    bool conflict = _check_predict(t, rules);
    LlError error = {0};
    bool ok = _check(t, &error);
    if (ok) {
      assert(!conflict);
      accepted++;
    } else {
      assert(error.kind != LL_CONFLICT || conflict);
      kinds[error.kind]++;
    }
    for (int32_t code = 0; ok && code < 7 * 7 * 7 * 7; code++) { // each digit: 0 = end, or a term
      int32_t input[5] = {0};
      int32_t input_size = 0;
      int32_t rest = code;
      for (; rest % 7; rest /= 7) {
        input[input_size++] = terms[rest % 7 - 1];
      }
      if (rest) {
        continue; // something after the end: not an input
      }
      bool match = _peg_symbol(rules, -1, input, 0) == input_size;
      assert(_ll_match(t, input) == match);
      matched += match;
    }
    ll_table_del(t);
    _del_rules(rules);
  }
  printf("(%d accepted, %d matches) ", accepted, matched);
  assert(accepted > 2000 && matched > 4000);
  for (LlErrorKind kind = LL_UNREACHABLE; kind <= LL_CONFLICT; kind++) {
    assert(kinds[kind] > 0 || kind == LL_TOO_MANY_CHOICES);
  }
}

int main(void) {
  printf("test_ll:\n");
  RUN(test_accepts);
  RUN(test_unreachable);
  RUN(test_choices);
  RUN(test_nullable_interlace);
  RUN(test_left_recursion);
  RUN(test_never_finishes);
  RUN(test_empty_not_last);
  RUN(test_conflicts);
  RUN(test_random_grammars);
  printf("all ok\n");
  return 0;
}
