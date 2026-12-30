#include "../src/darray.h"
#include "../src/json.h"
#include "../src/ustr.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

static bool _is_json(const char* s) {
  char* text = ustr_new(strlen(s), s);
  bool ok = json_parse(text) != NULL;
  ustr_del(text);
  return ok;
}

static void test_syntax(void) {
  const char* good[] = {"0",       "-0.5e+3", "12E-1",   " null ",    "true",
                        "[]",      "[ ]",     "{ }",     "[1 , [2]]", "{\"a\" : 1, \"\\u00e9\":{}}",
                        "\"\\/\"", "\"é\"",   "\"\\\"\""};
  for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
    assert(_is_json(good[i]));
  }
  const char* bad[] = {"",          " ",          "01",      "-",         "1.",          ".5",      "1e",
                       "+1",        "nul",        "[",       "[1",        "[1,",         "[1,]",    "[,1]",
                       "[1 2]",     "]",          "{",       "{\"a\"",    "{1:2}",       "{\"a\":", "{\"a\":}",
                       "{\"a\" 1}", "{\"a\":1,}", "[1}",     "{\"a\":1]", "1 2",         "'a'",     "\"",
                       "\"a",       "\"\\",       "\"\\x\"", "\"\\u12\"", "\"\\u12g4\"", "\"\n\""};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    if (_is_json(bad[i])) {
      printf("\naccepted: %s\n", bad[i]);
      assert(false);
    }
  }
  char* text = ustr_new(3, "1\0"
                           "1");
  assert(!json_parse(text));
  ustr_del(text);
}

static void test_depth(void) {
  char deep[2001];
  memset(deep, '[', 1000);
  memset(deep + 1000, ']', 1000);
  deep[2000] = '\0';
  assert(!_is_json(deep));
  assert(!_is_json("[[[[")); // the end inside
  deep[1100] = '\0';
  assert(_is_json(deep + 900));
}

static void _expect_string(Json value, const char* expected, size_t size) {
  char* s = json_string(value);
  assert(s && darray_size(s) == size && memcmp(s, expected, size) == 0);
  darray_del(s);
}

static void test_numbers(void) {
  static const struct {
    const char* text;
    int32_t size; // of the number
    int64_t number;
  } cases[] = {
      {"0", 1, 0},
      {"-7,", 2, -7},
      {"12:34", 2, 12},
      {"2147483647", 10, INT32_MAX},
      {"-2147483648", 11, INT32_MIN},
      {"", 0, 0},
      {"-", 0, 0},
      {"x1", 0, 0},
      {" 1", 0, 0},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    int64_t number = 0;
    assert(json_read_number(cases[i].text, &number) - cases[i].text == cases[i].size && number == cases[i].number);
  }
  static const char* too_large[] = {"2147483648", "99999999999999999999999999", "18446744073709551617"}; // 2^64 + 1
  for (size_t i = 0; i < sizeof(too_large) / sizeof(too_large[0]); i++) {
    int64_t number;
    assert(!*json_read_number(too_large[i], &number) && number > INT32_MAX);
  }
}

static void test_access(void) {
  const char* src = " { \"b\" : [ 1, -20 , \"x\" ] , \"\\u0061\" : { \"b\" : 2147483648 }, \"n\": 1.5, \"e\": [] } ";
  char* text = ustr_new(strlen(src), src);
  Json object = json_parse(text);
  int32_t n;
  Json item = json_first(json_get(object, "b"));
  assert(json_int(item, &n) && n == 1);
  item = json_next(item);
  assert(json_int(item, &n) && n == -20 && json_end(item) - item == 3);
  item = json_next(item);
  assert(!json_int(item, &n));
  _expect_string(item, "x", 1);
  assert(!json_next(item));
  assert(!json_int(json_get(json_get(object, "a"), "b"), &n)); // too large
  assert(!json_int(json_get(object, "n"), &n));
  assert(!json_first(json_get(object, "e")));
  // missing, or of another type
  assert(!json_get(object, "c") && !json_get(json_get(object, "c"), "d") && !json_get(json_get(object, "b"), "b"));
  assert(!json_first(object) && !json_first(NULL) && !json_string(object) && !json_string(NULL) && !json_int(NULL, &n));
  ustr_del(text);
}

static void test_strings(void) {
  const char* src = "[\"\\\"\\\\\\/\\b\\f\\n\\r\\t\", \"\\u0000\\u00e9\\u20AC\\ud83d\\ude00😀\", "
                    "\"\\ud83d\", \"\\ude00\\ud83d\\u0041\", \"\\ud83d\\n\\ud83d\\ue000\", \"\"]";
  char* text = ustr_new(strlen(src), src);
  Json s = json_first(json_parse(text));
  _expect_string(s, "\"\\/\b\f\n\r\t", 8);
  s = json_next(s);
  _expect_string(s, "\0é€😀😀", 14);
  s = json_next(s);
  _expect_string(s, "\xef\xbf\xbd", 3); // half a pair
  s = json_next(s);
  _expect_string(s,
                 "\xef\xbf\xbd\xef\xbf\xbd"
                 "A",
                 7);
  s = json_next(s);
  _expect_string(s, "\xef\xbf\xbd\n\xef\xbf\xbd\xee\x80\x80", 10); // U+E000 is the first one behind the surrogates
  s = json_next(s);
  _expect_string(s, "", 0);
  ustr_del(text);
}

static void test_write(void) {
  char* out = darray_new(sizeof(char), 0);
  json_add(&out, "[%d,", 12);
  json_add_string(&out, "a\"\\\n\0é", 7);
  json_add(&out, "]");
  const char* expected = "[12,\"a\\\"\\\\\\u000a\\u0000é\"]";
  assert(darray_size(out) == strlen(expected) && memcmp(out, expected, strlen(expected)) == 0);
  darray_del(out);
}

int main(void) {
  printf("test_json:\n");
  RUN(test_syntax);
  RUN(test_depth);
  RUN(test_numbers);
  RUN(test_access);
  RUN(test_strings);
  RUN(test_write);
  printf("all ok\n");
  return 0;
}
