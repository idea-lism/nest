// Text -> lexer -> parser -> tree, against the same parser fed by hand.
#include "../src/ustr.h"
#include "ll_sentence.h"
#include "vpa_grammar.h"

#define LL "M!=P*;P=ab?[c|S];S!=I*;I=[b|S]"
#define VPA "M! - ; a a ; b b ; c c ; z+ ; >S ; EOF .end\nS! ( .begin ; b b ; z+ ; >S ; ) .end"

// Random terms, balanced but often wrong for the parser. `z` is not a token.
static void _random_terms(uint32_t* seed, char* text, int32_t size) {
  int32_t depth = 0;
  for (int32_t i = 0; i < size; i++) {
    char c = depth ? "bbb(()))z"[_rand(seed, 9)] : "aaabcc((z"[_rand(seed, 9)];
    depth += (c == '(') - (c == ')');
    *text++ = c;
  }
  while (depth--) {
    *text++ = ')';
  }
  *text = 0;
}

static void _feed_by_hand(LlParser* p, const char* text) {
  ll_begin(p, MAIN_SCOPE_ID, (Span){0, 0});
  int32_t at = 0;
  for (; text[at]; at++) {
    Span span = {at, at + 1};
    if (text[at] == '(') {
      ll_begin(p, 27 + 'S' - 'A', span);
    } else if (text[at] == ')') {
      ll_end(p, span);
    } else if (text[at] != 'z') {
      ll_feed(p, text[at] - 'a' + 1, span);
    }
  }
  ll_end(p, (Span){at, at});
}

static void test_trees(void) {
  Compiled c;
  assert(_compile(LL, &c));
  Grammar g = _read_grammar(VPA);
  VpaGenInput input = _vpa_input(&g);
  MIR_context_t ctx = MIR_init();
  LexCode code = _jit(ctx, &input);
  LexErrors lex_errors = darray_new(sizeof(LexError), 0);
  uint32_t seed = 1;
  int32_t clean_size = 0;
  int32_t error_size = 0;
  for (int32_t i = 0; i < 5000; i++) {
    char text[64];
    _random_terms(&seed, text, (int32_t)_rand(&seed, 30));
    Run expected = _start();
    expected.parser = ll_new(&c.code, expected.tree, &expected.errors);
    _feed_by_hand(expected.parser, text);
    Run actual = _start();
    actual.parser = ll_new(&c.code, actual.tree, &actual.errors);
    char* s = ustr_new(strlen(text), text);
    lex_run(&code, s, actual.parser, &lex_errors, NULL);
    ustr_del(s);

    TreeBuffer bytes = expected.tree->bytes;
    assert(actual.tree->bytes.size == bytes.size && actual.tree->root == expected.tree->root);
    assert(memcmp(actual.tree->bytes.data, bytes.data, bytes.size) == 0);
    size_t size = darray_size(expected.errors);
    assert(darray_size(actual.errors) == size);
    assert(size == 0 || memcmp(actual.errors, expected.errors, size * sizeof(LlParseError)) == 0);
    clean_size += size == 0 && strlen(text) > 5;
    error_size += (int32_t)size;
    _stop(&expected);
    _stop(&actual);
  }
  assert(darray_size(lex_errors) == 0);
  printf("(%d texts without errors, %d errors) ", clean_size, error_size);
  assert(clean_size > 50 && error_size > 1000);
  darray_del(lex_errors);
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  _del_input(&input);
  _del_compiled(&c);
}

int main(void) {
  printf("test_lexer:\n");
  RUN(test_trees);
  printf("all ok\n");
  return 0;
}
