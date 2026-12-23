// src/parse.c, written by hand
#include "bench.h"

#include "../../src/parse.h"
#include "../../src/ustr.h"

static const int bench_has_edits = 0;

// Checks the UTF-8 too
static void bench_parse(const char* s, size_t size) {
  char* text = ustr_new(size, s);
  ParseState ps;
  if (!text || !parse_nest(&ps, text)) {
    bench_fail();
  }
  parse_state_free(&ps);
  ustr_del(text);
}

static void bench_open(const char*, size_t) {}
static void bench_edit(const char*, size_t, BenchEdit) {}
static void bench_close(void) {}
