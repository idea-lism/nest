// specs/bootstrap.nest through the whole pipeline: the parser generated from it against src/parse.c.
#include "../src/darray.h"
#include "../src/lexer.h"
#include "../src/ll_gen.h"
#include "../src/post_process.h"
#include "../src/ustr.h"
#include "../src/vpa_gen.h"

#include <assert.h>
#include <mir-gen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

typedef struct {
  ParseState ps;
  MIR_context_t ctx;
  LexCode lex;
  LlCode ll;
  int32_t set_quote; // hook ids
  int32_t str_check_end;
} Generated;

typedef struct {
  const Generated* g;
  const char* text;
  int32_t quote;
} HookData;

static int32_t _hook(void* data, int32_t hook_id, Span span) {
  HookData* d = data;
  int32_t cp = ustr_cp_at(d->text, span.start);
  if (hook_id == d->g->set_quote) {
    d->quote = cp;
  } else if (hook_id == d->g->str_check_end) {
    return cp == d->quote ? 2 : 1; // = @plain_char | .end
  }
  return 0;
}

static void _generate(Generated* g, const char* text) {
  ParseState* ps = &g->ps;
  if (!parse_nest(ps, text) || !post_process(ps)) {
    printf("\n%s\n", ps->error);
    exit(1);
  }
  g->set_quote = symtab_find(&ps->vpa.hooks, "set_quote");
  g->str_check_end = symtab_find(&ps->vpa.hooks, "str_check_end");
  g->ctx = MIR_init();
  MIR_gen_init(g->ctx);
  MIR_module_t module = MIR_new_module(g->ctx, "m");
  VpaFuncs funcs = vpa_gen(g->ctx, &ps->vpa);
  LlError error;
  LlTable* table = ll_compile(ps->ll_rules, &error);
  MIR_item_t expand = ll_gen(g->ctx, table, ps->literals);
  ll_table_del(table);
  MIR_finish_module(g->ctx);
  MIR_load_module(g->ctx, module);
#define LOAD(name) MIR_load_external(g->ctx, #name, (void*)name)
  LOAD(lex_next);
  LOAD(lex_accept);
  LOAD(lex_holds);
  LOAD(lex_retreat);
  LOAD(lex_try);
  LOAD(lex_feed);
  LOAD(lex_begin);
  LOAD(lex_end);
  LOAD(lex_fail);
  LOAD(lex_hook);
  LOAD(lex_undeclared);
  LOAD(ll_push);
  LOAD(ll_enter);
  LOAD(ll_open);
  LOAD(ll_choose);
  LOAD(ll_drop);
  MIR_link(g->ctx, MIR_set_gen_interface, NULL);
  int32_t token_size = (int32_t)symtab_count(&ps->vpa.tokens);
  g->lex = (LexCode){
      .scan = (int64_t (*)(int64_t, int64_t))funcs.scan->addr,
      .look = (int64_t (*)(int64_t, int64_t))funcs.look->addr,
      .act = (void (*)(int64_t, int64_t))funcs.act->addr,
      .eof = (int64_t (*)(int64_t, int64_t))funcs.eof->addr,
      .hook = _hook,
  };
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    if (strcmp(ps->vpa.scopes[i].name, "main") == 0) {
      g->lex.main_scope_id = ps->vpa.scopes[i].scope_id;
    }
  }
  g->ll = (LlCode){
      .expand = (void (*)(int64_t, int64_t, int64_t))expand->addr,
      .term_size = token_size + (int32_t)darray_size(ps->vpa.scopes) + 1,
  };
}

static void _del_generated(Generated* g) {
  MIR_gen_finish(g->ctx);
  MIR_finish(g->ctx);
  parse_state_free(&g->ps);
}

static TreeErrors _parse(const Generated* g, const char* text) {
  HookData data = {.g = g, .text = text};
  Tree* tree = tree_new();
  uint32_t version = lex_run(&g->lex, &g->ll, tree, text, NULL, (LexUser){.data = &data});
  TreeErrors errors = tree_errors(tree, version);
  tree_del(tree);
  return errors;
}

static char* _read_bootstrap(void) {
  FILE* f = fopen("specs/bootstrap.nest", "r");
  assert(f);
  char* text = ustr_from_file(f);
  fclose(f);
  return text;
}

static void _print_errors(const Generated* g, TreeErrors errors) {
  for (size_t i = 0; i < darray_size(errors); i++) {
    TreeError e = errors[i];
    size_t token_size = symtab_count(&g->ps.vpa.tokens);
    printf("  %d-%d %s in %s", e.span.start, e.span.end,
           e.kind == TREE_REJECTED  ? "rejected"
           : e.kind == TREE_SKIPPED ? "skipped"
                                    : "unclosed",
           g->ps.vpa.scopes[(size_t)e.scope_id - token_size - 1].name);
    printf(" %s\n", e.term_id <= 0                   ? ""
                    : (size_t)e.term_id > token_size ? g->ps.vpa.scopes[(size_t)e.term_id - token_size - 1].name
                                                     : symtab_get(&g->ps.vpa.tokens, e.term_id));
  }
}

static void test_reads_itself(void) {
  Generated g;
  char* text = _read_bootstrap();
  _generate(&g, text);
  TreeErrors errors = _parse(&g, text);
  _print_errors(&g, errors);
  assert(darray_size(errors) == 0);
  darray_del(errors);
  ustr_del(text);
  _del_generated(&g);
}

// What the grammar can't say, or lets through on purpose
static bool _is_beyond_grammar(const char* error) {
  const char* messages[] = {
      "undefined",  "recursive",     "already defined", "is a codepoint",     "not supported yet",   "is above",
      "range ends", "can't contain", "a tag name",      "a fragment name or", "expected ']', a sla",
  };
  for (size_t i = 0; i < sizeof(messages) / sizeof(messages[0]); i++) {
    if (strstr(error, messages[i])) {
      return true;
    }
  }
  return false;
}

typedef struct {
  int32_t accepted;
  int32_t rejected;
  int32_t beyond;
} Counts;

static void _compare(const Generated* g, const char* src, size_t size, Counts* counts) {
  char* text = ustr_new(size, src);
  ParseState ps;
  bool ok = parse_nest(&ps, text);
  if (!ok && _is_beyond_grammar(ps.error)) {
    counts->beyond++;
  } else {
    TreeErrors errors = _parse(g, text);
    if (ok != (darray_size(errors) == 0)) {
      printf("\nparse.c: %s\ngenerated:\n", ok ? "ok" : ps.error);
      _print_errors(g, errors);
      if (size < 200) {
        printf("%s\n", src);
      }
      exit(1);
    }
    darray_del(errors);
    counts->accepted += ok;
    counts->rejected += !ok;
  }
  parse_state_free(&ps);
  ustr_del(text);
}

static uint32_t _rand(uint32_t* seed, uint32_t n) {
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed % n;
}

// The file with a piece removed, copied elsewhere, or replaced by something else.
static void test_same_language(void) {
  static const char* pieces[] = {
      "\n",     " ",        "#",         "/",        "[",
      "]",      "{",        "}",         "@{",       "\"",
      "'",      "\\",       "-",         "=",        "|",
      "*",      "+",        "?",         "<",        ">",
      ":",      ": tag",    "&",         "!",        "@x",
      ".h",     "x",        "ID",        "EOF",      "*m",
      "i/",     "\\w",      "[\\d]",     "[a-b]",    "\\{41}",
      "\\{ID}", "sorry",    ".begin",    ".end",     "é",
      "\t",     "(",        ")",         ".",        "%ignore",
      "[[ll]]", "[[ll]]\n", "[[vpa]]\n", "\\n",      "''",
      "\"a\"",  "/a/",      "true",      "%example", "\n%example 'a' .h = ",
  };
  Generated g;
  char* text = _read_bootstrap();
  size_t text_size = (size_t)ustr_bytesize(text);
  _generate(&g, text);
  Counts counts = {0};
  uint32_t seed = 1;
  char* src = malloc(text_size + 256);
  for (int32_t i = 0; i < 6000; i++) {
    size_t start = _rand(&seed, (uint32_t)text_size);
    size_t cut = _rand(&seed, 3) ? _rand(&seed, 3) : _rand(&seed, 40);
    size_t end = start + cut < text_size ? start + cut : text_size;
    char insert[64] = "";
    if (_rand(&seed, 3)) {
      strcpy(insert, pieces[_rand(&seed, sizeof(pieces) / sizeof(pieces[0]))]);
    } else if (_rand(&seed, 2)) {
      size_t from = _rand(&seed, (uint32_t)text_size - 32);
      size_t size = _rand(&seed, 32);
      memcpy(insert, text + from, size);
      insert[size] = '\0';
    }
    size_t size = strlen(insert);
    memcpy(src, text, start);
    memcpy(src + start, insert, size);
    memcpy(src + start + size, text + end, text_size - end);
    _compare(&g, src, start + size + text_size - end, &counts);
  }
  free(src);
  ustr_del(text);
  _del_generated(&g);
  printf("(%d accepted, %d rejected, %d beyond the grammar) ", counts.accepted, counts.rejected, counts.beyond);
  assert(counts.accepted > 1000 && counts.rejected > 1000);
}

int main(void) {
  printf("test_bootstrap:\n");
  RUN(test_reads_itself);
  RUN(test_same_language);
  printf("all ok\n");
  return 0;
}
