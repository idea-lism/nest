// The parser generated from specs/bootstrap.nest, with its hooks
#define USER(text) {.data = (text)}
#include "nest.c"

static char quote;

static char first_char(const char* text, BenchLangSpan span) { return *bench_lang_slice(text, span).s; }

uint32_t bench_lang_hook_set_quote(void* text, BenchLangSpan span) {
  quote = first_char(text, span);
  return 0;
}

uint32_t bench_lang_hook_str_check_end(void* text, BenchLangSpan span) {
  return first_char(text, span) == quote ? 2 : 1; // = @plain_char | .end
}

uint32_t bench_lang_hook_set_re_mode(void*, BenchLangSpan) { return 0; }

uint32_t bench_lang_hook_set_cc_kind(void*, BenchLangSpan) { return 0; }
