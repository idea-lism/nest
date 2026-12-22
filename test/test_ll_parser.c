#include "../build/subprocess.h"
#include "../src/codegen.h"
#include "../src/ll_gen.h"
#include "../src/ll_parser.c" // checks the stack size
#include "ll_grammar.h"

#include <assert.h>
#include <mir-gen.h>
#include <stdarg.h>
#include <stdlib.h>

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

#define TERM_SIZE 53
#define IS_LITERAL(symbol) ((symbol) == 4 || (symbol) == 5) // d and e

// --- Compile a grammar with the JIT ---

typedef struct {
  LlRules rules;
  MIR_context_t ctx;
  LlCode code;
} Compiled;

static MIR_module_t _gen_module(MIR_context_t ctx, LlTable* table, MIR_item_t* expand) {
  Bitset* literals = bitset_new();
  bitset_add_bit(literals, 4);
  bitset_add_bit(literals, 5);
  MIR_module_t module = MIR_new_module(ctx, "m");
  *expand = ll_gen(ctx, table, literals);
  MIR_new_export(ctx, "ll_expand");
  MIR_finish_module(ctx);
  bitset_del(literals);
  return module;
}

static bool _compile(const char* src, Compiled* c) {
  LlError error;
  c->rules = _read(src);
  LlTable* table = ll_compile(c->rules, &error);
  if (!table) {
    _del_rules(c->rules);
    return false;
  }
  c->ctx = MIR_init();
  MIR_gen_init(c->ctx);
  MIR_item_t expand;
  MIR_load_module(c->ctx, _gen_module(c->ctx, table, &expand));
  MIR_load_external(c->ctx, "ll_push", (void*)ll_push);
  MIR_load_external(c->ctx, "ll_enter", (void*)ll_enter);
  MIR_load_external(c->ctx, "ll_choose", (void*)ll_choose);
  MIR_load_external(c->ctx, "ll_drop", (void*)ll_drop);
  MIR_link(c->ctx, MIR_set_gen_interface, NULL);
  c->code = (LlCode){.expand = (void (*)(int64_t, int64_t, int64_t))expand->addr, .term_size = TERM_SIZE};
  ll_table_del(table);
  return true;
}

static void _del_compiled(Compiled* c) {
  MIR_gen_finish(c->ctx);
  MIR_finish(c->ctx);
  _del_rules(c->rules);
}

// --- Expected trees: derive a random sentence, and write down its tree on the way ---
//
// `A[1,5](a[1,2] 'd ?0 #1 {3,5:b[3,4] })`: rule nodes, tokens, literals that are not stored, `?` / `*`, branch
// numbers, repetitions.

typedef enum { FEED, BEGIN, END } EventKind;

typedef struct {
  EventKind kind;
  int32_t term_id;
} Event;

#define MAX_EVENT_SIZE 200
#define MAX_TEXT_SIZE 65536

typedef struct {
  char text[MAX_TEXT_SIZE];
  size_t size;
} Text;

static void _print(Text* t, const char* format, ...) {
  va_list args;
  va_start(args, format);
  t->size += (size_t)vsnprintf(t->text + t->size, MAX_TEXT_SIZE - t->size, format, args);
  va_end(args);
  assert(t->size < MAX_TEXT_SIZE);
}

typedef struct {
  LlRules rules;
  uint32_t* seed;
  Span spans[MAX_EVENT_SIZE + 1]; // by event
  Event events[MAX_EVENT_SIZE + 1];
  int32_t event_size;
  int32_t depth;
  bool too_big;
  Text text;
} Derivation;

static void _random_spans(Derivation* d) {
  Span span = {0, 0};
  for (int32_t i = 0; i <= MAX_EVENT_SIZE; i++) {
    if (_rand(d->seed, 6)) { // or share the match of the previous one
      span.start = span.end + (int32_t)_rand(d->seed, _rand(d->seed, 10) ? 4 : 40000);
      span.end = span.start + 1 + (int32_t)_rand(d->seed, _rand(d->seed, 10) ? 9 : 40000);
    }
    d->spans[i] = span;
  }
}

static void _event(Derivation* d, EventKind kind, int32_t term_id) {
  d->too_big |= d->event_size == MAX_EVENT_SIZE || d->depth > 40;
  if (!d->too_big) {
    d->events[d->event_size++] = (Event){kind, term_id};
  }
}

static LlRule* _scope_rule(LlRules rules, int32_t scope_id) {
  for (size_t i = 0; i < darray_size(rules); i++) {
    if (rules[i].scope_id == scope_id) {
      return &rules[i];
    }
  }
  return NULL;
}

static void _derive_units(Derivation* d, LlUnits units);

// Children are printed before the node's end is known, so they are moved behind it.
static size_t _open(Derivation* d) { return d->text.size; }

static void _close(Derivation* d, size_t from, const char* name, int32_t first, char open, char close) {
  static char children[MAX_TEXT_SIZE];
  size_t size = d->text.size - from;
  memcpy(children, d->text.text + from, size);
  children[size] = 0;
  d->text.size = from;
  int32_t start = d->spans[first].start;
  int32_t end = d->event_size ? d->spans[d->event_size - 1].end : 0;
  _print(&d->text, "%s[%d,%d]%c%s%c ", name, start, end > start ? end : start, open, children, close);
}

static void _derive_rule(Derivation* d, LlRule* rule) {
  int32_t first = d->event_size;
  size_t from = _open(d);
  _derive_units(d, rule->units);
  _close(d, from, rule->name, first, '(', ')');
}

static void _derive_scope(Derivation* d, LlRule* rule) {
  int32_t first = d->event_size;
  size_t from = _open(d);
  _event(d, BEGIN, rule->scope_id);
  if (rule->is_sorry) {
    size_t text_size = d->text.size;
    for (uint32_t size = _rand(d->seed, 4); size; size--) {
      _event(d, FEED, 1 + (int32_t)_rand(d->seed, 5));
      if (_rand(d->seed, 4) == 0 && !d->too_big) {
        d->depth++;
        _derive_scope(d, &d->rules[0]); // parsed, but not in the tree
        d->depth--;
      }
    }
    d->text.size = text_size;
  } else {
    _derive_units(d, rule->units);
  }
  _event(d, END, 0);
  _close(d, from, rule->name, first, '(', ')');
}

static void _derive_symbol(Derivation* d, LlSymbol symbol, bool is_repeated) {
  if (d->too_big) {
    return;
  }
  d->depth++;
  LlRule* scope = symbol > 0 ? _scope_rule(d->rules, symbol) : NULL;
  if (symbol < 0) {
    _derive_rule(d, &d->rules[-symbol - 1]);
  } else if (scope) {
    _derive_scope(d, scope);
  } else {
    Span span = d->spans[d->event_size];
    _event(d, FEED, symbol);
    if (IS_LITERAL(symbol) && !is_repeated) {
      _print(&d->text, "'%c ", 'a' + symbol - 1);
    } else {
      _print(&d->text, "%c[%d,%d] ", 'a' + symbol - 1, span.start, span.end);
    }
  }
  d->depth--;
}

static void _derive_units(Derivation* d, LlUnits units) {
  for (size_t i = 0; i < darray_size(units) && !d->too_big; i++) {
    LlUnit* unit = &units[i];
    if (unit->branches) {
      uint32_t branch = _rand(d->seed, (uint32_t)darray_size(unit->branches));
      _print(&d->text, "#%d ", branch);
      _derive_units(d, unit->branches[branch].units);
      continue;
    }
    if (unit->multiplier == LL_ONCE) {
      _derive_symbol(d, unit->symbol, false);
      continue;
    }
    if (unit->multiplier != LL_PLUS) {
      uint32_t present = _rand(d->seed, 2);
      _print(&d->text, "?%d ", present);
      if (!present) {
        continue;
      }
    }
    if (unit->multiplier == LL_MAYBE) {
      _derive_symbol(d, unit->symbol, false);
      continue;
    }
    int32_t first = d->event_size;
    size_t from = _open(d);
    _derive_symbol(d, unit->symbol, true);
    while (_rand(d->seed, 3) && !d->too_big) {
      if (unit->separator) {
        _derive_symbol(d, unit->separator, false);
      }
      _derive_symbol(d, unit->symbol, true);
    }
    _close(d, from, "", first, '{', '}');
  }
}

// --- Actual trees: decode the bytes with the rules ---

typedef struct {
  LlRules rules;
  const uint8_t* bytes;
  uint32_t at;
  int32_t end; // of the previous sibling, or the parent's start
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

static void _decode_rule(Decoder* d, LlRule* rule) {
  NodeEnd node = _decode_node(d, rule->name);
  const uint8_t* choices = d->bytes + d->at;
  uint32_t bit = 0;
  d->at += (_rule_choice_bitsize(rule->units) + 7) / 8;
  _print(&d->text, "(");
  _decode_units(d, rule->units, choices, &bit);
  _print(&d->text, ") ");
  _leave_node(d, node);
}

static void _decode_symbol(Decoder* d, LlSymbol symbol, bool is_repeated) {
  LlRule* rule = symbol < 0 ? &d->rules[-symbol - 1] : _scope_rule(d->rules, symbol);
  if (rule) {
    _decode_rule(d, rule);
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

static void _send(LlParser* p, Event event, Span span) {
  if (event.kind == BEGIN) {
    ll_begin(p, event.term_id, span);
  } else if (event.kind == FEED) {
    ll_feed(p, event.term_id, span);
  } else {
    ll_end(p, span);
  }
}

typedef struct {
  Tree* tree;
  LlParseErrors errors;
  LlParser* parser;
} Run;

static Run _start(void) { return (Run){.tree = tree_new(), .errors = darray_new(sizeof(LlParseError), 0)}; }

static void _stop(Run* r) {
  ll_del(r->parser);
  tree_del(r->tree);
  darray_del(r->errors);
}

static void _check_derivation(Compiled* c, Derivation* d, const char* src) {
  static Decoder decoder;
  Run r = _start();
  r.parser = ll_new(&c->code, r.tree, &r.errors);
  for (int32_t i = 0; i < d->event_size; i++) {
    _send(r.parser, d->events[i], d->spans[i]);
  }
  assert(darray_size(r.errors) == 0);
  assert(r.parser->symbol_size == 0 && darray_size(r.tree->open_nodes) == 0);
  decoder.rules = c->rules;
  decoder.bytes = r.tree->bytes;
  decoder.at = 0;
  decoder.end = 0;
  decoder.text.size = 0;
  _decode_rule(&decoder, &c->rules[0]);
  if (decoder.at != r.tree->size || strcmp(decoder.text.text, d->text.text) != 0) {
    printf("%s\nexpected %s\nactual   %s\n", src, d->text.text, decoder.text.text);
    assert(false);
  }
  _stop(&r);
}

static bool _derive_main(Derivation* d, LlRules rules, uint32_t* seed) {
  d->rules = rules;
  d->seed = seed;
  d->event_size = 0;
  d->depth = 0;
  d->too_big = false;
  d->text.size = 0;
  _random_spans(d);
  _derive_scope(d, &rules[0]);
  return !d->too_big;
}

static void test_trees(void) {
  static Derivation d;
  uint32_t seed = 1;
  int32_t accepted = 0;
  int32_t tree_size = 0;
  int32_t event_size = 0;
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
      if (_derive_main(&d, c.rules, &seed)) {
        _check_derivation(&c, &d, grammar);
        tree_size++;
        event_size += d.event_size;
      }
    }
    _del_compiled(&c);
  }
  printf("(%d grammars, %d trees, %d terms) ", accepted, tree_size, event_size);
  assert(accepted > 700 && tree_size > 14000);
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
  assert((r.tree->bytes == NULL) == (expected[0] != 0));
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

static void test_tree_fail(void) {
  Compiled c;
  assert(_compile("M!=A+;A=aS;S!=b", &c));
  Run r = _start();
  r.parser = ll_new(&c.code, r.tree, &r.errors);
  ll_begin(r.parser, 27 + 'M' - 'A', (Span){0, 0});
  ll_feed(r.parser, 1, (Span){0, 1});
  tree_fail(r.tree); // a lexer error in the middle of open nodes
  ll_begin(r.parser, 27 + 'S' - 'A', (Span){1, 2});
  ll_feed(r.parser, 1, (Span){2, 3});
  ll_end(r.parser, (Span){3, 4});
  ll_end(r.parser, (Span){4, 4});
  assert(darray_size(r.errors) == 1 && r.tree->bytes == NULL); // parse errors are still found
  _stop(&r);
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

static void _read_all(FILE* f, char* buf, size_t cap) { buf[fread(buf, 1, cap - 1, f)] = 0; }

static int _run_process(const char* const argv[], char* output, size_t cap) {
  struct subprocess_s proc;
  int exit_code;
  assert(subprocess_create(argv, subprocess_option_combined_stdout_stderr | subprocess_option_search_user_path,
                           &proc) == 0);
  _read_all(subprocess_stdout(&proc), output, cap);
  assert(subprocess_join(&proc, &exit_code) == 0);
  subprocess_destroy(&proc);
  if (exit_code) {
    fprintf(stderr, "%s", output);
  }
  return exit_code;
}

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
    "  for (uint32_t i = 0; i < tree->size; i++) printf(\"%02x\", tree->bytes[i]);\n"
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
  assert(r.tree->size > 100 && strlen(output) == 2 * r.tree->size);
  for (uint32_t i = 0; i < r.tree->size; i++) {
    char hex[3];
    sprintf(hex, "%02x", r.tree->bytes[i]);
    assert(memcmp(output + 2 * i, hex, 2) == 0);
  }
  _stop(&r);
  _del_compiled(&c);
}

int main(void) {
  printf("test_ll_parser:\n");
  RUN(test_trees);
  RUN(test_errors);
  RUN(test_tree_fail);
  RUN(test_stack_size);
  RUN(test_accepts_and_expected);
  RUN(test_expected);
  RUN(test_write_c);
  printf("all ok\n");
  return 0;
}
