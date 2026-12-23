// -DPARSER="..." from `packcc`, -DLANG(name)=<prefix>_##name. The grammars are PackCC's own ones: no tree is built.
#include "bench.h"

#include <stdarg.h>

static const int bench_has_edits = 0;

static const char* input;
static size_t input_size;

// calc prints each answer or "error", kotlin the package or "Syntax error ..."
static int bench_print(const char* fmt, ...) {
  if (strstr(fmt, "error")) {
    bench_fail();
  }
  return 0;
}

#define PCC_GETCHAR(auxil) (input_size ? (input_size--, (unsigned char)*input++) : -1)
#define PCC_ERROR(auxil) bench_fail()
#define printf bench_print
#define main packcc_main
#include PARSER
#undef main
#undef printf

static void bench_parse(const char* s, size_t size) {
  input = s;
  input_size = size;
  LANG(context_t)* ctx = LANG(create)(NULL);
  while (LANG(parse)(ctx, NULL)) {
  }
  LANG(destroy)(ctx);
}

static void bench_open(const char*, size_t) {}
static void bench_edit(const char*, size_t, BenchEdit) {}
static void bench_close(void) {}
