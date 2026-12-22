#include "../src/codegen.h"
#include "../src/ll_parser.c" // checks the stack size
#include "ll_sentence.h"

// --- Actual trees: decode the bytes with the rules ---

typedef struct {
  LlRules rules;
  const uint8_t* bytes;
  uint32_t at;
  uint32_t decoded; // bytes in all pieces
  int32_t end;      // of the previous sibling, or the parent's start
  Text text;
} Decoder;

static uint32_t _decode_varint(Decoder* d) {
  uint32_t value = 0;
  for (int32_t shift = 0;; shift += 7) {
    uint8_t byte = d->bytes[d->at++];
    value |= (uint32_t)(byte & 127) << shift;
    if (byte < 128) {
      return value;
    }
  }
}

static void _decode_units(Decoder* d, LlUnits units, const uint8_t* choices, uint32_t* bit);

static uint32_t _decode_choice(const uint8_t* choices, uint32_t* bit, uint32_t bitsize) {
  uint32_t value = 0;
  for (uint32_t i = 0; i < bitsize; i++, ++*bit) {
    value |= (uint32_t)(choices[*bit / 8] >> *bit % 8 & 1) << i;
  }
  return value;
}

static uint32_t _choice_bitsize(size_t branch_size) {
  return branch_size == 1 ? 0 : branch_size == 2 ? 1 : 2; // at most 4 branches in this test
}

static uint32_t _rule_choice_bitsize(LlUnits units) {
  uint32_t bitsize = 0;
  for (size_t i = 0; i < darray_size(units); i++) {
    bitsize += units[i].multiplier == LL_MAYBE || units[i].multiplier == LL_STAR;
    if (units[i].branches) {
      bitsize += _choice_bitsize(darray_size(units[i].branches));
      for (size_t j = 0; j < darray_size(units[i].branches); j++) {
        bitsize += _rule_choice_bitsize(units[i].branches[j].units);
      }
    }
  }
  return bitsize;
}

typedef struct {
  uint32_t limit; // where the children end
  uint32_t next;  // where the next sibling starts
  int32_t end;
} NodeEnd;

static NodeEnd _decode_node(Decoder* d, const char* name) {
  int32_t start = (int32_t)((uint32_t)d->end + _decode_varint(d));
  uint32_t size;
  memcpy(&size, d->bytes + d->at, 4);
  d->at += 4;
  NodeEnd node = {.next = d->at + size, .limit = d->at + size};
  uint32_t length = 0;
  for (int32_t shift = 0;; shift += 7) {
    uint8_t byte = d->bytes[--node.limit];
    length |= (uint32_t)(byte & 127) << shift;
    if (byte < 128) {
      break;
    }
  }
  node.end = start + (int32_t)length;
  d->end = start;
  _print(&d->text, "%s[%d,%d]", name, start, node.end);
  return node;
}

static void _leave_node(Decoder* d, NodeEnd node) {
  assert(d->at == node.limit);
  d->at = node.next;
  d->end = node.end;
}

static void _decode_content(Decoder* d, LlRule* rule) {
  const uint8_t* choices = d->bytes + d->at;
  uint32_t bit = 0;
  d->at += (_rule_choice_bitsize(rule->units) + 7) / 8;
  _decode_units(d, rule->units, choices, &bit);
}

static void _decode_rule(Decoder* d, LlRule* rule) {
  NodeEnd node = _decode_node(d, rule->name);
  _print(&d->text, "(");
  _decode_content(d, rule);
  _print(&d->text, ") ");
  _leave_node(d, node);
}

static void _decode_scope(Decoder* d, LlRule* rule) {
  int32_t start = (int32_t)((uint32_t)d->end + _decode_varint(d));
  uint32_t piece_at;
  memcpy(&piece_at, d->bytes + d->at, 4);
  uint32_t next = d->at + 4;
  d->at = piece_at;
  uint32_t header = _decode_varint(d);
  int32_t end = start + (int32_t)(header / 2);
  d->end = start;
  _print(&d->text, "%s[%d,%d](", rule->name, start, end);
  if (header % 2 == 0) {
    _decode_content(d, rule);
  }
  d->decoded += d->at - piece_at;
  _print(&d->text, header % 2 ? ") ! " : ") ");
  d->at = next;
  d->end = end;
}

static void _decode_symbol(Decoder* d, LlSymbol symbol, bool is_repeated) {
  LlRule* scope = symbol > 0 ? _scope_rule(d->rules, symbol) : NULL;
  if (symbol < 0) {
    _decode_rule(d, &d->rules[-symbol - 1]);
  } else if (scope) {
    _decode_scope(d, scope);
  } else if (IS_LITERAL(symbol) && !is_repeated) {
    _print(&d->text, "'%c ", 'a' + symbol - 1);
  } else {
    int32_t start = (int32_t)((uint32_t)d->end + _decode_varint(d));
    d->end = start + (int32_t)_decode_varint(d);
    _print(&d->text, "%c[%d,%d] ", 'a' + symbol - 1, start, d->end);
  }
}

static void _decode_units(Decoder* d, LlUnits units, const uint8_t* choices, uint32_t* bit) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (unit->branches) {
      size_t branch_size = darray_size(unit->branches);
      uint32_t branch = _decode_choice(choices, bit, _choice_bitsize(branch_size));
      _print(&d->text, "#%d ", branch);
      for (size_t j = 0; j < branch_size; j++) {
        if (j == branch) {
          _decode_units(d, unit->branches[j].units, choices, bit);
        } else {
          *bit += _rule_choice_bitsize(unit->branches[j].units);
        }
      }
      continue;
    }
    if (unit->multiplier == LL_MAYBE || unit->multiplier == LL_STAR) {
      uint32_t present = _decode_choice(choices, bit, 1);
      _print(&d->text, "?%d ", present);
      if (!present) {
        continue;
      }
    }
    if (unit->multiplier == LL_ONCE || unit->multiplier == LL_MAYBE) {
      _decode_symbol(d, unit->symbol, false);
      continue;
    }
    NodeEnd node = _decode_node(d, "");
    _print(&d->text, "{");
    for (bool is_first = true; d->at < node.limit; is_first = false) {
      if (!is_first && unit->separator) {
        _decode_symbol(d, unit->separator, false);
      }
      _decode_symbol(d, unit->symbol, true);
    }
    _print(&d->text, "} ");
    _leave_node(d, node);
  }
}

// --- Tests ---

static void _decode_version(Decoder* d, LlRules rules, Tree* tree, uint32_t version) {
  *d = (Decoder){.rules = rules, .bytes = tree->bytes.data, .at = version};
  _decode_scope(d, &rules[0]);
  d->decoded += d->at - version;
}

static void _check_text(const char* src, Derivation* d, Decoder* decoder) {
  if (strcmp(decoder->text.text, d->text.text) != 0) {
    printf("%s\nexpected %s\nactual   %s\n", src, d->text.text, decoder->text.text);
    assert(false);
  }
}

static void _check_derivation(Compiled* c, Derivation* d, const char* src) {
  static Decoder decoder;
  Run r = _start();
  r.parser = ll_new(&c->code, r.tree, &r.errors);
  for (int32_t i = 0; i < d->event_size; i++) {
    _send(r.parser, d->events[i], d->spans[i]);
  }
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
  Run r = _start();
  r.parser = ll_new(&c->code, r.tree, &r.errors);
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
  return r;
}

// `expected`: "<scope><rejected term or . for the end>@<start>" per error.
static void _expect_errors(const char* src, const char* input, const char* expected) {
  Compiled c;
  assert(_compile(src, &c));
  Run r = _run(&c, input);
  char actual[256] = "";
  for (size_t i = 0; i < darray_size(r.errors); i++) {
    LlParseError e = r.errors[i];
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
  Run r = _start();
  uint32_t seed = 21;
  for (int32_t i = 0; i < VERSION_SIZE; i++) {
    Derivation* d = &derivations[i];
    d->with_errors = i % 2;
    while (!_derive_main(d, c.rules, &seed)) {
    }
    LlParser* p = ll_new(&c.code, r.tree, &r.errors);
    for (int32_t j = 0; j < d->event_size; j++) {
      _send(p, d->events[j], d->spans[j]);
    }
    ll_del(p);
    versions[i] = r.tree->root;
  }
  for (int32_t i = 0; i < VERSION_SIZE; i++) {
    _decode_version(&decoder, c.rules, r.tree, versions[i]);
    _check_text(src, &derivations[i], &decoder);
  }
  _stop(&r);
  _del_compiled(&c);
}

// What a failed scope had so far is not kept: just its length, and the root.
static void test_failed_piece_size(void) {
  Compiled c;
  assert(_compile("M!=ab", &c));
  Run r = _run(&c, "aab");
  assert(r.tree->bytes.size == 6 && r.tree->bytes.data[0] == (3 << 1 | 1));
  _stop(&r);
  _del_compiled(&c);
}

// Only the errors are wanted.
static void test_no_tree(void) {
  Compiled c;
  assert(_compile("M!=A+;A=aS?;S!=b*", &c));
  LlParseErrors errors = darray_new(sizeof(LlParseError), 0);
  LlParser* p = ll_new(&c.code, NULL, &errors);
  ll_begin(p, 27 + 'M' - 'A', (Span){0, 0});
  ll_feed(p, 1, (Span){0, 1});
  ll_begin(p, 27 + 'S' - 'A', (Span){1, 2});
  ll_feed(p, 1, (Span){2, 3});
  ll_end(p, (Span){3, 4});
  ll_feed(p, 1, (Span){4, 5});
  ll_end(p, (Span){5, 5});
  assert(darray_size(errors) == 1 && errors[0].span.start == 2);
  ll_del(p);
  darray_del(errors);
  _del_compiled(&c);
}

static void test_stack_size(void) {
  Compiled c;
  assert(_compile("M!=A+<b>;A=aS*;S!=c", &c));
  Run r = _start();
  r.parser = ll_new(&c.code, r.tree, &r.errors);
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
  assert(darray_size(r.errors) == 0);
  _stop(&r);
  _del_compiled(&c);
}

static bool _is_expected(LlParser* p, int32_t term_id) {
  int32_t* expected = ll_expected(p);
  bool found = false;
  for (size_t i = 0; i < darray_size(expected); i++) {
    found |= expected[i] == term_id;
  }
  darray_del(expected);
  return found;
}

static bool _main_failed(LlParseErrors errors, int32_t main_scope_id) {
  for (size_t i = 0; i < darray_size(errors); i++) {
    if (errors[i].scope_id == main_scope_id) {
      return true;
    }
  }
  return false;
}

// All short inputs of main: accepted when PEG matches them, and ll_expected knows which terms get rejected.
static void test_accepts_and_expected(void) {
  const int32_t scope_id = 27 + 'S' - 'A';
  const int32_t main_scope_id = 27 + 'M' - 'A';
  const int32_t terms[] = {0, 1, 2, 3, 4, 5, scope_id};
  uint32_t seed = 7;
  int32_t accepted = 0;
  int32_t matched = 0;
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
      Run r = _start();
      r.parser = ll_new(&c.code, r.tree, &r.errors);
      ll_begin(r.parser, main_scope_id, (Span){0, 0});
      bool failed = false;
      int32_t input_size = 0;
      for (; input[input_size] && !failed; input_size++) {
        int32_t term_id = input[input_size];
        bool is_expected = _is_expected(r.parser, term_id);
        if (term_id == scope_id) {
          ll_begin(r.parser, term_id, (Span){0, 0});
          ll_end(r.parser, (Span){0, 0});
        } else {
          ll_feed(r.parser, term_id, (Span){0, 0});
        }
        failed = _main_failed(r.errors, main_scope_id);
        assert(failed != is_expected);
        assert(!failed || !_is_expected(r.parser, term_id)); // same answer after the error
      }
      if (!failed) {
        bool can_end = _is_expected(r.parser, 0);
        assert(can_end == (_peg_units(c.rules, c.rules[0].units, input, 0) == input_size));
        ll_end(r.parser, (Span){0, 0});
        assert(can_end != _main_failed(r.errors, main_scope_id));
        matched += can_end;
      }
      _stop(&r);
    }
    _del_compiled(&c);
  }
  printf("(%d grammars, %d matches) ", accepted, matched);
  assert(accepted > 200 && matched > 150);
}

static void _expect_expected(const char* src, const char* input, const char* expected) {
  Compiled c;
  assert(_compile(src, &c));
  Run r = _start();
  r.parser = ll_new(&c.code, r.tree, &r.errors);
  ll_begin(r.parser, 27 + 'M' - 'A', (Span){0, 0});
  for (const char* p = input; *p; p++) {
    ll_feed(r.parser, *p - 'a' + 1, (Span){0, 0});
  }
  int32_t* terms = ll_expected(r.parser);
  assert(darray_size(terms) == strlen(expected));
  for (size_t i = 0; expected[i]; i++) {
    assert(terms[i] == (expected[i] == '.' ? 0 : expected[i] - 'a' + 1));
  }
  darray_del(terms);
  _stop(&r);
  _del_compiled(&c);
}

static void test_expected(void) {
  _expect_expected("M!=[a|b]?c", "", "abc");
  _expect_expected("M!=a+<b>", "a", ".b");
  _expect_expected("M!=A?c;A=ab?d*", "a", "bcd");
  _expect_expected("M!=A?c;A=ab?d*", "ax", "bcd"); // what could have come instead of the rejected term
}

// --- The same module as C ---

static const char* GENERATED_MAIN = //
    "int main(void) {\n"
    "  LlCode code = {ll_expand, 53};\n"
    "  Tree* tree = tree_new();\n"
    "  LlParseErrors errors = darray_new(sizeof(LlParseError), 0);\n"
    "  LlParser* p = ll_new(&code, tree, &errors);\n"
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
  Run r = _start();
  r.parser = ll_new(&c.code, r.tree, &r.errors);

  FILE* out = fopen(BUILD_DIR "/generated_ll.c", "w");
  assert(out);
  LlError error;
  LlTable* table = ll_compile(c.rules, &error);
  MIR_context_t ctx = MIR_init();
  MIR_item_t expand;
  codegen_write_c(ctx, _gen_module(ctx, table, &expand),
                  "#include \"src/darray.h\"\n#include \"src/ll_parser.h\"\n#include <stdio.h>\n", out);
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
  const char* cc[] = {"cc",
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
  RUN(test_no_tree);
  RUN(test_stack_size);
  RUN(test_accepts_and_expected);
  RUN(test_expected);
  RUN(test_write_c);
  printf("all ok\n");
  return 0;
}
