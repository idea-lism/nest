// The parser generated from specs/bootstrap.nest against src/parse.c: the same sources, content and errors.
#include "../src/ustr.h"
#include "bootstrap_dump.h"
#include "rand.h"

#include <assert.h>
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

static char* _read_file(const char* path, size_t* size) {
  FILE* f = fopen(path, "rb");
  assert(f);
  char* text = malloc(1 << 20);
  *size = fread(text, 1, 1 << 20, f);
  fclose(f);
  return text;
}

// What a grammar can't say
static bool _is_beyond_grammar(const char* error) {
  const char* messages[] = {
      "undefined",         "recursive", "already defined", "is a codepoint",
      "not supported yet", "is above",  "range ends",      "can't contain",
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

static void _expect_same_content(const ParseState* ps, const Dump* actual) {
  static Dump expected[DUMP_SIZE];
  dump_parse_state(expected, ps);
  for (int32_t i = 0; i < DUMP_SIZE; i++) {
    if (actual[i].size != expected[i].size || memcmp(actual[i].s, expected[i].s, expected[i].size) != 0) {
      size_t at = 0;
      while (at < actual[i].size && at < expected[i].size && actual[i].s[at] == expected[i].s[at]) {
        at++;
      }
      at -= at < 60 ? at : 60;
      printf("\npart %d differs\nparse.c:\n%.120s\ngenerated:\n%.120s\n", i, expected[i].s + at, actual[i].s + at);
      exit(1);
    }
  }
}

// parse.c reports a bad `:` or `\{` as a whole. They are scopes in the grammar, so the error is what is wrong inside,
// or the start too if none can stand there.
static void _expect_same_position(const char* expected, Position actual) {
  Position start;
  sscanf(expected, "%d:%d", &start.line, &start.col);
  bool is_inside = strstr(expected, "expected a tag name behind ':'") || strstr(expected, "in \\{...}");
  if (actual.line != start.line || (is_inside ? actual.col < start.col : actual.col != start.col)) {
    printf("\nparse.c: %s\ngenerated: error at %d:%d\n", expected, actual.line, actual.col);
    exit(1);
  }
}

static void _compare(const char* src, size_t size, Counts* counts) {
  static Dump dumps[DUMP_SIZE];
  char* text = ustr_new(size, src);
  ParseState ps;
  bool ok = parse_nest(&ps, text);
  if (!ok && _is_beyond_grammar(ps.error)) {
    counts->beyond++;
  } else {
    Position error = {0};
    if (dump_generated(dumps, src, size, &error) != ok) {
      printf("\nparse.c: %s\ngenerated: error at %d:%d\n", ok ? "ok" : ps.error, error.line, error.col);
      exit(1);
    }
    if (ok) {
      _expect_same_content(&ps, dumps);
    } else {
      _expect_same_position(ps.error, error);
    }
    counts->accepted += ok;
    counts->rejected += !ok;
  }
  parse_state_free(&ps);
  ustr_del(text);
}

static void test_grammars(void) {
  Counts counts = {0};
  const char* paths[] = {"specs/bootstrap.nest", "test/examples/kotlin/grammar.nest",
                         "test/examples/minilang/grammar.nest", "test/examples/sorry/grammar.nest"};
  for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
    size_t size;
    char* text = _read_file(paths[i], &size);
    _compare(text, size, &counts);
    free(text);
  }
  const char* commas = "[[vpa]]\nmain = {, /[,]/ @a, \",\" @b,,EOF .end }, *m = @{ \"x\", \"y\" } # a, b\n"
                       "[[ll]]\nmain = c [@a, @b : t, 'x' : u] [,@a,] , c = @a+";
  _compare(commas, strlen(commas), &counts);
  assert(counts.accepted == sizeof(paths) / sizeof(paths[0]) + 1);
}

// The file with a piece removed, copied elsewhere, or replaced by something else.
static void test_same_language(void) {
  static const char* pieces[] = {
      "\r",     "\r\n",    "[[ll]]\r\n", "[[vpa]]\r\n", "\n",        ",",
      " ",      "#",       "/",          "[",           "]",         "{",
      "}",      "@{",      "\"",         "'",           "\\",        "-",
      "=",      "|",       "*",          "+",           "?",         "<",
      ">",      ":",       ": tag",      "&",           "!",         "@x",
      ".h",     "x",       "ID",         "EOF",         "*m",        "i/",
      "\\w",    "[\\d]",   "[a-b]",      "\\{41}",      "\\{ID}",    "sorry",
      ".begin", ".end",    "é",          "\t",          "(",         ")",
      ".",      "%ignore", "[[ll]]",     "[[ll]]\n",    "[[vpa]]\n", "\\n",
      "''",     "\"a\"",   "/a/",        "true",        "%example",  "\n%example 'a' .h = ",
  };
  size_t text_size;
  char* text = _read_file("specs/bootstrap.nest", &text_size);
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
    _compare(src, start + size + text_size - end, &counts);
  }
  free(src);
  free(text);
  printf("(%d accepted, %d rejected, %d beyond the grammar) ", counts.accepted, counts.rejected, counts.beyond);
  assert(counts.accepted > 1000 && counts.rejected > 1000);
}

int main(void) {
  printf("test_bootstrap:\n");
  RUN(test_grammars);
  RUN(test_same_language);
  printf("all ok\n");
  return 0;
}
