// Compile a grammar with the JIT, and derive random sentences to feed it.
#pragma once

#include "../src/ll_gen.h"
#include "../src/ll_parser.h"
#include "../vendor/subprocess.h"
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
#define WRONG_TERM 52                                                                             // in no grammar
#define IS_LITERAL(symbol) ((symbol) == 4 || (symbol) == 5 || ((symbol) >= 22 && (symbol) <= 26)) // d, e, v to z

// --- Compile a grammar with the JIT ---

typedef struct {
  LlRules rules;
  MIR_context_t ctx;
  LlCode code;
} Compiled;

static Bitset* _literals(void) {
  Bitset* literals = bitset_new();
  for (uint32_t term_id = 1; term_id < TERM_SIZE; term_id++) {
    if (IS_LITERAL(term_id)) {
      bitset_add_bit(literals, term_id);
    }
  }
  return literals;
}

static MIR_module_t _gen_module(MIR_context_t ctx, LlTable* table, MIR_item_t* expand) {
  Bitset* literals = _literals();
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
  MIR_load_external(c->ctx, "ll_open", (void*)ll_open);
  MIR_load_external(c->ctx, "ll_choose", (void*)ll_choose);
  MIR_load_external(c->ctx, "ll_drop", (void*)ll_drop);
  MIR_link(c->ctx, MIR_set_gen_interface, NULL);
  c->code = (LlCode){.expand = (void (*)(int64_t, int64_t, int64_t))expand->addr,
                     .rule_size = (int32_t)darray_size(c->rules)};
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
// numbers, repetitions. A scope with a parse error is `S[1,5]() !`. With `only_getters`, just what the getters can see:
// no literals, no span on repetitions.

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
  bool only_getters;
  bool with_errors;
  uint32_t* seed;
  Span spans[MAX_EVENT_SIZE + 1]; // by event
  Event events[MAX_EVENT_SIZE + 1];
  int32_t event_size;
  int32_t depth;
  bool too_big;
  bool has_failed;     // the innermost scope
  bool has_lost_scope; // some scope is in no other one
  int32_t failed_size; // scopes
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
  if (d->only_getters && !*name) {
    _print(&d->text, "%c%s%c ", open, children, close);
    return;
  }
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
  bool outer_has_failed = d->has_failed;
  d->has_failed = false;
  _event(d, BEGIN, rule->scope_id);
  if (rule->is_sorry) {
    size_t text_size = d->text.size;
    for (uint32_t size = _rand(d->seed, 4); size; size--) {
      _event(d, FEED, 1 + (int32_t)_rand(d->seed, 5));
      if (_rand(d->seed, 4) == 0 && !d->too_big) {
        d->depth++;
        d->has_lost_scope = true;
        _derive_scope(d, &d->rules[0]); // parsed, but not in the tree
        d->depth--;
      }
    }
    d->text.size = text_size;
  } else {
    _derive_units(d, rule->units);
  }
  _event(d, END, 0);
  d->text.size = d->has_failed ? from : d->text.size;
  _close(d, from, rule->name, first, '(', ')');
  if (d->has_failed) {
    _print(&d->text, "! ");
    d->has_lost_scope = true;
    d->failed_size++;
  }
  d->has_failed = outer_has_failed;
}

static void _derive_symbol(Derivation* d, LlSymbol symbol, bool is_repeated) {
  if (d->too_big) {
    return;
  }
  d->depth++;
  if (d->with_errors && _rand(d->seed, 12) == 0) {
    _event(d, FEED, WRONG_TERM);
    d->has_failed = true;
  }
  LlRule* scope = symbol > 0 ? _scope_rule(d->rules, symbol) : NULL;
  if (symbol < 0) {
    _derive_rule(d, &d->rules[-symbol - 1]);
  } else if (scope) {
    _derive_scope(d, scope);
  } else {
    Span span = d->spans[d->event_size];
    _event(d, FEED, symbol);
    if (IS_LITERAL(symbol) && !is_repeated && !d->only_getters) {
      _print(&d->text, "'%c ", 'a' + symbol - 1);
    } else if (!IS_LITERAL(symbol) || !d->only_getters) {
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
      if (!d->only_getters || !IS_LITERAL(unit->symbol)) {
        _print(&d->text, "?%d ", present);
      }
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
    if (!d->only_getters || !IS_LITERAL(unit->symbol)) {
      _close(d, from, "", first, '{', '}');
    }
  }
}

[[maybe_unused]] static bool _derive_main(Derivation* d, LlRules rules, uint32_t* seed) {
  d->rules = rules;
  d->seed = seed;
  d->event_size = 0;
  d->depth = 0;
  d->too_big = false;
  d->has_failed = false;
  d->has_lost_scope = false;
  d->failed_size = 0;
  d->text.size = 0;
  _random_spans(d);
  _derive_scope(d, &rules[0]);
  return !d->too_big;
}

// --- Run the parser ---

[[maybe_unused]] static void _send(LlParser* p, Event event, Span span) {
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
  TreeErrors errors; // after _finish
  LlParser* parser;
} Run;

static Run _start(const LlCode* code) {
  Run r = {.tree = tree_new()};
  r.parser = ll_new(code, r.tree);
  return r;
}

static void _finish(Run* r) { r->errors = tree_errors(r->tree, r->tree->root); }

static void _stop(Run* r) {
  ll_del(r->parser);
  tree_del(r->tree);
  darray_del(r->errors);
}

// --- Run a program ---

static void _read_all(FILE* f, char* buf, size_t cap) { buf[fread(buf, 1, cap - 1, f)] = 0; }

[[maybe_unused]] static int _run_process(const char* const argv[], char* output, size_t cap) {
  struct subprocess_s proc;
  int exit_code;
  assert(subprocess_create(argv,
                           subprocess_option_inherit_environment | subprocess_option_combined_stdout_stderr |
                               subprocess_option_search_user_path,
                           &proc) == 0);
  _read_all(subprocess_stdout(&proc), output, cap);
  assert(subprocess_join(&proc, &exit_code) == 0);
  subprocess_destroy(&proc);
  if (exit_code) {
    fprintf(stderr, "%s", output);
  }
  return exit_code;
}
