// -DHEADER="..." from `nest c -p bench_lang`. The input is ASCII, so bytes are codepoints.
#include "bench.h"

#define BENCH_LANG_IMPLEMENTATION
#include HEADER

#ifndef USER // what the hooks need, from the text
#define USER(text) {0}
#endif

static const int bench_has_edits = 1;

static BenchLangTree* tree;
static BenchLangVersion version;

static void check(void) {
  int32_t error_size;
  free(bench_lang_errors(tree, version, &error_size));
  if (error_size) {
    bench_fail();
  }
}

// Checks the UTF-8 too
static char* new_text(const char* s, size_t size) {
  char* text = bench_lang_ustr_new(size, s);
  if (!text) {
    bench_fail();
  }
  return text;
}

static void bench_open(const char* s, size_t size) {
  tree = bench_lang_tree_new();
  char* text = new_text(s, size);
  version = bench_lang_parse(tree, text, (BenchLangUser)USER(text));
  bench_lang_ustr_del(text);
  check();
}

static void bench_close(void) { bench_lang_tree_del(tree); }

static void bench_parse(const char* s, size_t size) {
  bench_open(s, size);
  bench_close();
}

static void bench_edit(const char* s, size_t size, BenchEdit e) {
  char* text = new_text(s, size);
  BenchLangEdit edit = {.version = version, .replaced = {(int32_t)e.at, (int32_t)e.at}, .inserted_size = 1};
  version = bench_lang_edit(tree, text, edit, (BenchLangUser)USER(text));
  bench_lang_ustr_del(text);
  check();
}
