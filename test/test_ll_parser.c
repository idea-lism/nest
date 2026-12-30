#include "../src/codegen.h"
#include "../src/ll_parser.c" // checks the stack size
#include "cc.h"
#include "ll_decode.h"

// --- Tests ---

static void _check_text(const char* src, Derivation* d, Decoder* decoder) {
  if (strcmp(decoder->text.text, d->text.text) != 0) {
    printf("%s\nexpected %s\nactual   %s\n", src, d->text.text, decoder->text.text);
    assert(false);
  }
}

static void _check_derivation(Compiled* c, Derivation* d, const char* src) {
  static Decoder decoder;
  Run r = _start(&c->code);
  for (int32_t i = 0; i < d->event_size; i++) {
    _send(r.parser, d->events[i], d->spans[i]);
  }
  _finish(&r);
  assert(darray_size(r.errors) == (size_t)d->failed_size);
  for (int32_t i = 0; i < d->failed_size; i++) {
    assert(r.errors[i].term_id == WRONG_TERM);
  }
  assert(r.parser->symbol_size == 0 && darray_size(r.tree->open_nodes) == 0 && r.tree->open.size == 0);
  _decode_version(&decoder, c->rules, r.tree, r.tree->root);
  _check_text(src, d, &decoder);
  assert(d->has_lost_scope || decoder.decoded == r.tree->bytes.size);
  _stop(&r);
}

static void test_trees(void) {
  static Derivation d;
  uint32_t seed = 1;
  int32_t accepted = 0;
  int32_t tree_size = 0;
  int32_t event_size = 0;
  int32_t failed_size = 0;
  const char* fixed[] = {
      "M!=aS?b;S!=~",                                   // sorry
      "M!=S*;S!=[aT|bM|c];T!=~",                        // sorry inside other scopes
      "M!=d+<b>e*c",                                    // repeated literals are stored
      "M!=A+<S>;A=a?b?c?f?g?h*n?[i?j|e|l|k*<d>]m;S!=~", // the branch number crosses a byte
  };
  for (int32_t round = 0; round < 5000; round++) {
    char src[512];
    _random_grammar(&seed, src);
    Compiled c;
    const char* grammar = round < 4 ? fixed[round] : src;
    if (!_compile(grammar, &c)) {
      assert(round >= 4);
      continue;
    }
    accepted++;
    for (int32_t i = 0; i < 20; i++) {
      d.with_errors = i % 2;
      if (_derive_main(&d, c.rules, &seed)) {
        _check_derivation(&c, &d, grammar);
        tree_size++;
        event_size += d.event_size;
        failed_size += d.failed_size;
      }
    }
    _del_compiled(&c);
  }
  printf("(%d grammars, %d trees, %d terms, %d failed scopes) ", accepted, tree_size, event_size, failed_size);
  assert(accepted > 700 && tree_size > 14000 && failed_size > 3000);
}

// Feeds "aB..b": lower case = token, upper case = begin a scope, '.' = end one. Main is opened and closed around it.
static Run _run(Compiled* c, const char* input) {
  Run r = _start(&c->code);
  ll_begin(r.parser, c->rules[0].scope_id, (Span){0, 0});
  int32_t at = 0;
  for (; input[at]; at++) {
    Span span = {at, at + 1};
    if (input[at] == '.') {
      ll_end(r.parser, span);
    } else if (input[at] < 'a') {
      ll_begin(r.parser, input[at] - 'A' + 27, span);
    } else {
      ll_feed(r.parser, input[at] - 'a' + 1, span);
    }
  }
  ll_end(r.parser, (Span){at, at});
  _finish(&r);
  return r;
}

// `expected`: "<scope><rejected term or . for the end>@<start>" per error.
static void _expect_errors(const char* src, const char* input, const char* expected) {
  Compiled c;
  assert(_compile(src, &c));
  Run r = _run(&c, input);
  char actual[256] = "";
  for (size_t i = 0; i < darray_size(r.errors); i++) {
    TreeError e = r.errors[i];
    char term = e.term_id == 0 ? '.' : (char)(e.term_id > 26 ? 'A' + e.term_id - 27 : 'a' + e.term_id - 1);
    sprintf(actual + strlen(actual), "%c%c@%d ", 'A' + e.scope_id - 27, term, e.span.start);
  }
  if (strcmp(actual, expected) != 0) {
    printf("%s on %s: expected %s, actual %s\n", src, input, expected, actual);
    assert(false);
  }
  assert(r.parser->symbol_size == 0);
  _stop(&r);
  _del_compiled(&c);
}

static void test_errors(void) {
  _expect_errors("M!=ab", "ab", "");
  _expect_errors("M!=ab", "aab", "Ma@1 "); // one error per scope
  _expect_errors("M!=ab", "a", "M.@1 ");
  _expect_errors("M!=ab", "abb", "Mb@2 ");
  _expect_errors("M!=aS*b;S!=cS?", "aSc.Sa.b", "Sa@5 ");        // the child's error only, the parent goes on
  _expect_errors("M!=aS*b;S!=cS?", "bScSa..Sc.", "Mb@0 Sa@4 "); // children are parsed after the parent's error
  _expect_errors("M!=aS*b;S!=cS?", "aScS..b", "S.@4 ");
  _expect_errors("M!=aSb;S!=~", "aSxyz.b", "");
}

// One tree, parsed into again and again: every older version stays as it was.
static void test_versions(void) {
  enum { VERSION_SIZE = 200 };
  static Derivation derivations[VERSION_SIZE];
  static Decoder decoder;
  uint32_t versions[VERSION_SIZE];
  const char* src = "M!=A+<b>;A=a?c*[S|f+<e>|g?h];S!=[aS|M|d?]i";
  Compiled c;
  assert(_compile(src, &c));
  Run r = _start(&c.code);
  uint32_t seed = 21;
  for (int32_t i = 0; i < VERSION_SIZE; i++) {
    Derivation* d = &derivations[i];
    d->with_errors = i % 2;
    while (!_derive_main(d, c.rules, &seed)) {
    }
    LlParser* p = ll_new(&c.code, r.tree);
    for (int32_t j = 0; j < d->event_size; j++) {
      _send(p, d->events[j], d->spans[j]);
    }
    ll_del(p);
    versions[i] = r.tree->root;
  }
  for (int32_t i = 0; i < VERSION_SIZE; i++) {
    _decode_version(&decoder, c.rules, r.tree, versions[i]);
    _check_text(src, &derivations[i], &decoder);
    TreeErrors errors = tree_errors(r.tree, versions[i]);
    assert(darray_size(errors) == (size_t)derivations[i].failed_size);
    darray_del(errors);
  }
  _stop(&r);
  _del_compiled(&c);
}

// What a failed scope had so far is not kept: just its length, and the root.
static void test_failed_piece_size(void) {
  Compiled c;
  assert(_compile("M!=ab", &c));
  Run r = _run(&c, "aab");
  uint32_t piece_at = tree_main(r.tree, r.tree->root).piece_at;
  assert(r.tree->root == piece_at + 1 && r.tree->bytes.data[piece_at] == (3 << 1 | 1));
  _stop(&r);
  _del_compiled(&c);
}

static void test_stack_size(void) {
  Compiled c;
  assert(_compile("M!=A+<b>;A=aS*;S!=c", &c));
  Run r = _start(&c.code);
  ll_begin(r.parser, 27 + 'M' - 'A', (Span){0, 0});
  size_t symbol_size = 0;
  for (int32_t i = 0; i < 100000; i++) {
    ll_feed(r.parser, 1, (Span){i, i + 1});
    for (int32_t j = 0; j < 2; j++) {
      ll_begin(r.parser, 27 + 'S' - 'A', (Span){i, i + 1});
      ll_feed(r.parser, 3, (Span){i, i + 1});
      ll_end(r.parser, (Span){i, i + 1});
    }
    ll_feed(r.parser, 2, (Span){i, i + 1});
    assert(i == 0 || r.parser->symbol_size == symbol_size);
    symbol_size = r.parser->symbol_size;
  }
  ll_feed(r.parser, 1, (Span){100000, 100001});
  ll_end(r.parser, (Span){100001, 100001});
  _finish(&r);
  assert(darray_size(r.errors) == 0);
  _stop(&r);
  _del_compiled(&c);
}

// --- What was expected, and in which rule: a recursive descent parser straight from the rules ---

typedef struct {
  LlRules rules;
  const int32_t* input; // ends with 0
  int32_t at;
  int32_t rule_id;  // of the error, 0 = the one of the scope
  int32_t expected; // LlSymbol, 0 = none
} Reference;

static bool _is_nullable(LlRules rules, LlUnits units);

static bool _is_nullable_symbol(LlRules rules, LlSymbol symbol) {
  return symbol < 0 && _is_nullable(rules, rules[-symbol - 1].units);
}

static bool _is_nullable_unit(LlRules rules, LlUnit* unit) {
  bool found = unit->multiplier == LL_MAYBE || unit->multiplier == LL_STAR ||
               (unit->symbol && _is_nullable_symbol(rules, unit->symbol));
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    found |= _is_nullable(rules, unit->branches[i].units);
  }
  return found;
}

static bool _is_nullable(LlRules rules, LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    if (!_is_nullable_unit(rules, &units[i])) {
      return false;
    }
  }
  return true;
}

// Can the term come first? There is no left recursion, so this ends.
static bool _can_begin(LlRules rules, LlUnits units, int32_t term_id);

static bool _can_begin_symbol(LlRules rules, LlSymbol symbol, int32_t term_id) {
  return symbol < 0 ? _can_begin(rules, rules[-symbol - 1].units, term_id) : symbol == term_id;
}

static bool _can_begin_round(LlRules rules, LlUnit* unit, int32_t term_id) {
  if (!unit->separator) {
    return _can_begin_symbol(rules, unit->symbol, term_id);
  }
  return _can_begin_symbol(rules, unit->separator, term_id) ||
         (_is_nullable_symbol(rules, unit->separator) && _can_begin_symbol(rules, unit->symbol, term_id));
}

static bool _can_begin_unit(LlRules rules, LlUnit* unit, int32_t term_id) {
  bool found = unit->symbol && _can_begin_symbol(rules, unit->symbol, term_id);
  if (unit->separator && _is_nullable_symbol(rules, unit->symbol)) {
    found |= _can_begin_round(rules, unit, term_id);
  }
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    found |= _can_begin(rules, unit->branches[i].units, term_id);
  }
  return found;
}

static bool _can_begin(LlRules rules, LlUnits units, int32_t term_id) {
  for (size_t i = 0; i < darray_size(units); i++) {
    if (_can_begin_unit(rules, &units[i], term_id)) {
      return true;
    }
    if (!_is_nullable_unit(rules, &units[i])) {
      return false;
    }
  }
  return false;
}

static bool _refer_units(Reference* r, LlUnits units, int32_t rule_id);

static bool _refer_symbol(Reference* r, LlSymbol symbol, int32_t rule_id) {
  int32_t term_id = r->input[r->at];
  if (_can_begin_symbol(r->rules, symbol, term_id)) {
    r->at += symbol > 0;
    return symbol > 0 || _refer_units(r, r->rules[-symbol - 1].units, -symbol);
  }
  if (_is_nullable_symbol(r->rules, symbol)) {
    return true;
  }
  r->rule_id = rule_id;
  r->expected = symbol;
  return false;
}

// False on an error
static bool _refer_units(Reference* r, LlUnits units, int32_t rule_id) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (unit->multiplier == LL_ONCE && unit->symbol) {
      if (!_refer_symbol(r, unit->symbol, rule_id)) {
        return false;
      }
      continue;
    }
    if (!_can_begin_unit(r->rules, unit, r->input[r->at])) {
      if (_is_nullable_unit(r->rules, unit)) {
        continue;
      }
      r->rule_id = rule_id; // a group or a repetition: nothing with a name
      return false;
    }
    for (size_t j = 0; j < darray_size(unit->branches); j++) {
      if (_can_begin(r->rules, unit->branches[j].units, r->input[r->at])) {
        if (!_refer_units(r, unit->branches[j].units, rule_id)) {
          return false;
        }
        break;
      }
    }
    if (unit->symbol && !_refer_symbol(r, unit->symbol, rule_id)) {
      return false;
    }
    bool is_repetition = unit->multiplier == LL_STAR || unit->multiplier == LL_PLUS;
    while (is_repetition && _can_begin_round(r->rules, unit, r->input[r->at])) {
      if ((unit->separator && !_refer_symbol(r, unit->separator, rule_id)) ||
          !_refer_symbol(r, unit->symbol, rule_id)) {
        return false;
      }
    }
  }
  return true;
}

// All short inputs of main: accepted when PEG matches them, else rejected at the term where the reference fails.
static void test_all_short_inputs(void) {
  const int32_t scope_id = 27 + 'S' - 'A';
  const int32_t main_scope_id = 27 + 'M' - 'A';
  const int32_t terms[] = {0, 1, 2, 3, 4, 5, scope_id};
  uint32_t seed = 7;
  int32_t accepted = 0;
  int32_t matched = 0;
  int32_t in_rule = 0;
  int32_t expected_rule = 0;
  for (int32_t round = 0; round < 1500; round++) {
    char src[512];
    _random_grammar(&seed, src);
    Compiled c;
    if (!_compile(src, &c)) {
      continue;
    }
    accepted++;
    for (int32_t code = 0; code < 7 * 7 * 7; code++) {
      int32_t input[] = {terms[code % 7], terms[code / 7 % 7], terms[code / 49], 0};
      if ((!input[0] && input[1]) || (!input[1] && input[2])) {
        continue; // something after the end
      }
      Run r = _start(&c.code);
      ll_begin(r.parser, main_scope_id, (Span){10, 11});
      int32_t input_size = 0;
      for (; input[input_size]; input_size++) {
        Span span = {20 + input_size, 20 + input_size};
        if (input[input_size] == scope_id) {
          ll_begin(r.parser, scope_id, span);
          ll_end(r.parser, span);
        } else {
          ll_feed(r.parser, input[input_size], span);
        }
      }
      ll_end(r.parser, (Span){20 + input_size, 20 + input_size});
      _finish(&r);
      TreeError* error = NULL; // of main
      for (size_t i = 0; i < darray_size(r.errors); i++) {
        error = r.errors[i].scope_id == main_scope_id ? &r.errors[i] : error;
      }

      assert(!error == (_peg_units(c.rules, c.rules[0].units, input, 0) == input_size));
      Reference ref = {.rules = c.rules, .input = input};
      bool ok = _refer_units(&ref, c.rules[0].units, 0) && !input[ref.at];
      assert(ok == !error);
      if (error && (error->term_id != input[ref.at] || error->span.start != 20 + ref.at || error->scope_start != 10 ||
                    error->rule_id != ref.rule_id || error->expected != ref.expected)) {
        printf("\n%s on %d %d %d: at %d in %d expected %d, actual: at %d in %d expected %d\n", src, input[0], input[1],
               input[2], ref.at, ref.rule_id, ref.expected, error->span.start - 20, error->rule_id, error->expected);
        exit(1);
      }
      matched += ok;
      in_rule += ref.rule_id > 0;
      expected_rule += ref.expected < 0;
      _stop(&r);
    }
    _del_compiled(&c);
  }
  printf("(%d grammars, %d matches, %d errors in rules, %d rules expected) ", accepted, matched, in_rule,
         expected_rule);
  assert(accepted > 200 && matched > 150 && in_rule > 1000 && expected_rule > 1000);
}

// `expected`: "<rule or - for the one of the scope><token, scope or rule, - for none>"
static void _expect_expected(const char* src, const char* input, const char* expected) {
  Compiled c;
  assert(_compile(src, &c));
  Run r = _run(&c, input);
  assert(darray_size(r.errors) == 1);
  TreeError e = r.errors[0];
  char rule = e.rule_id ? *c.rules[e.rule_id - 1].name : '-';
  char symbol = e.expected < 0    ? *c.rules[-e.expected - 1].name
                : e.expected > 26 ? (char)('A' + e.expected - 27)
                : e.expected      ? (char)('a' + e.expected - 1)
                                  : '-';
  if (rule != expected[0] || symbol != expected[1]) {
    printf("\n%s on %s: expected %s, actual %c%c\n", src, input, expected, rule, symbol);
    exit(1);
  }
  _stop(&r);
  _del_compiled(&c);
}

static void test_expected(void) {
#define ASSIGN "M!=A+;A=aeEd;E=T+<b>;T=F+<c>;F=[a|hEi]" // `=` is e, `;` is d, `+` is b, `*` is c, `(` `)` are h i
  _expect_expected(ASSIGN, "aeaa", "Ad");               // an operator would fit too, but the assignment waits for `;`
  _expect_expected(ASSIGN, "aea", "Ad");                // the same at the end
  _expect_expected(ASSIGN, "aed", "AE");                // a rule, not the terms it can begin with
  _expect_expected(ASSIGN, "aeabd", "ET");              // behind an operator
  _expect_expected(ASSIGN, "aehad", "Fi");
  _expect_expected(ASSIGN, "", "--"); // a repetition has no name
  _expect_expected(ASSIGN, "b", "--");
  _expect_expected("M!=a", "aa", "--"); // nothing more
  _expect_expected("M!=a?B*;B=bc", "abb", "Bc");
  _expect_expected("M!=a+b", "ac", "-b");    // in a repetition of the scope's own rule
  _expect_expected("M!=a[b|c]", "aa", "--"); // a group has no name either
  _expect_expected("M!=aS;S!=b?", "aa", "-S");
  _expect_expected("M!=aS;S!=A;A=d", "aSa.", "-A"); // of the scope S. d is a literal
  _expect_expected("M!=aS;S!=A;A=ad", "aSaa.", "Ad");
}

// --- The same module as C ---

static const char* GENERATED_MAIN = //
    "int main(void) {\n"
    "  LlCode code = {ll_expand, 3};\n"
    "  Tree* tree = tree_new();\n"
    "  LlParser* p = ll_new(&code, tree);\n"
    "  for (int i = 0; i < (int)(sizeof(events) / sizeof(events[0])); i++) {\n"
    "    Span span = {events[i][2], events[i][3]};\n"
    "    if (events[i][0] == 0) ll_feed(p, events[i][1], span);\n"
    "    if (events[i][0] == 1) ll_begin(p, events[i][1], span);\n"
    "    if (events[i][0] == 2) ll_end(p, span);\n"
    "  }\n"
    "  for (uint32_t i = 0; i < tree->bytes.size; i++) printf(\"%02x\", tree->bytes.data[i]);\n"
    "}\n";

static void test_write_c(void) {
  const char* src = "M!=A+<b>;A=a?c*[S|f+<e>|g?h];S!=[aS|M|d?]i";
  static Derivation d;
  Compiled c;
  assert(_compile(src, &c));
  uint32_t seed = 3;
  while (!_derive_main(&d, c.rules, &seed) || d.event_size < 100) {
  }
  Run r = _start(&c.code);

  FILE* out = fopen(BUILD_DIR "/generated_ll.c", "w");
  assert(out);
  LlError error;
  LlTable* table = ll_compile(c.rules, &error);
  MIR_context_t ctx = MIR_init();
  MIR_item_t expand;
  fputs("#include \"src/darray.h\"\n#include \"src/ll_parser.h\"\n#include <stdio.h>\n", out);
  codegen_write_c(ctx, _gen_module(ctx, table, &expand), out);
  MIR_finish(ctx);
  ll_table_del(table);
  fputs("static int events[][4] = {\n", out);
  for (int32_t i = 0; i < d.event_size; i++) {
    _send(r.parser, d.events[i], d.spans[i]);
    fprintf(out, "{%d, %d, %d, %d},\n", d.events[i].kind, d.events[i].term_id, d.spans[i].start, d.spans[i].end);
  }
  fprintf(out, "};\n%s", GENERATED_MAIN);
  fclose(out);

  static char output[MAX_TEXT_SIZE];
  const char* bin = BUILD_DIR "/generated_ll";
  const char* cc[] = {_cc(),
                      "-std=c23",
                      "-I.",
                      BUILD_DIR "/generated_ll.c",
                      "src/ll_parser.c",
                      "src/tree.c",
                      "src/darray.c",
                      "src/xmalloc.c",
                      "-o",
                      bin,
                      NULL};
  assert(_run_process(cc, output, sizeof(output)) == 0);
  assert(_run_process((const char*[]){bin, NULL}, output, sizeof(output)) == 0);
  assert(r.tree->bytes.size > 100 && strlen(output) == 2 * r.tree->bytes.size);
  for (uint32_t i = 0; i < r.tree->bytes.size; i++) {
    char hex[3];
    sprintf(hex, "%02x", r.tree->bytes.data[i]);
    assert(memcmp(output + 2 * i, hex, 2) == 0);
  }
  _stop(&r);
  _del_compiled(&c);
}

int main(void) {
  printf("test_ll_parser:\n");
  RUN(test_trees);
  RUN(test_errors);
  RUN(test_versions);
  RUN(test_failed_piece_size);
  RUN(test_stack_size);
  RUN(test_all_short_inputs);
  RUN(test_expected);
  RUN(test_write_c);
  printf("all ok\n");
  return 0;
}
