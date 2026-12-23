#include "../src/darray.h"
#include "../src/symtab.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TEST(name) static void name(void)
#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

TEST(test_init_free) {
  Symtab st = {0};
  symtab_init(&st, 0);
  assert(symtab_count(&st) == 0);
  symtab_free(&st);
}

TEST(test_intern_single) {
  Symtab st = {0};
  symtab_init(&st, 0);
  int32_t id = symtab_intern(&st, "foo");
  assert(id == 0);
  assert(symtab_count(&st) == 1);
  assert(strcmp(symtab_get(&st, 0), "foo") == 0);
  symtab_free(&st);
}

TEST(test_intern_dedup) {
  Symtab st = {0};
  symtab_init(&st, 0);
  int32_t id1 = symtab_intern(&st, "foo");
  int32_t id2 = symtab_intern(&st, "foo");
  assert(id1 == id2);
  assert(symtab_count(&st) == 1);
  symtab_free(&st);
}

TEST(test_intern_multiple) {
  Symtab st = {0};
  symtab_init(&st, 0);
  int32_t a = symtab_intern(&st, "alpha");
  int32_t b = symtab_intern(&st, "beta");
  int32_t c = symtab_intern(&st, "gamma");
  assert(a == 0);
  assert(b == 1);
  assert(c == 2);
  assert(symtab_count(&st) == 3);
  assert(strcmp(symtab_get(&st, 0), "alpha") == 0);
  assert(strcmp(symtab_get(&st, 1), "beta") == 0);
  assert(strcmp(symtab_get(&st, 2), "gamma") == 0);
  symtab_free(&st);
}

TEST(test_find_present) {
  Symtab st = {0};
  symtab_init(&st, 0);
  symtab_intern(&st, "x");
  symtab_intern(&st, "y");
  assert(symtab_find(&st, "x") == 0);
  assert(symtab_find(&st, "y") == 1);
  symtab_free(&st);
}

TEST(test_find_absent) {
  Symtab st = {0};
  symtab_init(&st, 0);
  symtab_intern(&st, "x");
  assert(symtab_find(&st, "z") == -1);
  symtab_free(&st);
}

TEST(test_find_empty) {
  Symtab st = {0};
  symtab_init(&st, 0);
  assert(symtab_find(&st, "anything") == -1);
  symtab_free(&st);
}

TEST(test_intern_empty_string) {
  Symtab st = {0};
  symtab_init(&st, 0);
  int32_t id = symtab_intern(&st, "");
  assert(id == 0);
  assert(strcmp(symtab_get(&st, 0), "") == 0);
  int32_t id2 = symtab_intern(&st, "");
  assert(id2 == 0);
  symtab_free(&st);
}

TEST(test_prefixed_keys) {
  Symtab st = {0};
  symtab_init(&st, 0);
  int32_t t1 = symtab_intern(&st, "tok:NUM");
  int32_t t2 = symtab_intern(&st, "scope:main");
  int32_t t3 = symtab_intern(&st, "tok:IDENT");
  int32_t t4 = symtab_intern(&st, "tok:NUM");
  assert(t1 == 0);
  assert(t2 == 1);
  assert(t3 == 2);
  assert(t4 == 0);
  assert(strcmp(symtab_get(&st, 1), "scope:main") == 0);
  symtab_free(&st);
}

TEST(test_many_entries) {
  Symtab st = {0};
  symtab_init(&st, 0);
  char buf[32];
  for (int32_t i = 0; i < 200; i++) {
    snprintf(buf, sizeof(buf), "sym_%d", i);
    int32_t id = symtab_intern(&st, buf);
    assert(id == i);
  }
  assert(symtab_count(&st) == 200);
  for (int32_t i = 0; i < 200; i++) {
    snprintf(buf, sizeof(buf), "sym_%d", i);
    assert(symtab_find(&st, buf) == i);
    assert(strcmp(symtab_get(&st, i), buf) == 0);
  }
  symtab_free(&st);
}

TEST(test_get_stable_after_growth) {
  Symtab st = {0};
  symtab_init(&st, 0);
  symtab_intern(&st, "first");
  for (int32_t i = 0; i < 100; i++) {
    char buf[32];
    snprintf(buf, sizeof(buf), "grow_%d", i);
    symtab_intern(&st, buf);
  }
  assert(strcmp(symtab_get(&st, 0), "first") == 0);
  symtab_free(&st);
}

TEST(test_intern_f) {
  Symtab st = {0};
  symtab_init(&st, 5);
  char name[401];
  memset(name, 'x', 400);
  name[400] = 0;
  assert(symtab_intern_f(&st, "%s.%d", "lit", 7) == 5);
  assert(symtab_intern_f(&st, "%.*s", 300, name) == 6);
  assert(symtab_intern_f(&st, "%s", name) == 7); // differs only behind 300
  size_t bytesize = darray_size(st.buf);
  assert(symtab_intern_f(&st, "lit.%s", "7") == 5); // nothing is added
  assert(symtab_intern_f(&st, "%s", name) == 7);
  assert(symtab_count(&st) == 3 && darray_size(st.buf) == bytesize);
  assert(symtab_intern(&st, "next") == 8);
  assert(strcmp(symtab_get(&st, 5), "lit.7") == 0 && strcmp(symtab_get(&st, 7), name) == 0);
  assert(strcmp(symtab_get(&st, 8), "next") == 0 && symtab_find(&st, "lit.7") == 5);
  symtab_free(&st);
}

TEST(test_double_free) {
  Symtab st = {0};
  symtab_init(&st, 0);
  symtab_intern(&st, "x");
  symtab_free(&st);
  symtab_free(&st);
}

TEST(test_start_num) {
  Symtab st = {0};
  symtab_init(&st, 10);
  int32_t a = symtab_intern(&st, "alpha");
  int32_t b = symtab_intern(&st, "beta");
  assert(a == 10);
  assert(b == 11);
  assert(symtab_find(&st, "alpha") == 10);
  assert(symtab_find(&st, "beta") == 11);
  assert(symtab_find(&st, "nope") == -1);
  assert(strcmp(symtab_get(&st, 10), "alpha") == 0);
  assert(strcmp(symtab_get(&st, 11), "beta") == 0);
  assert(symtab_count(&st) == 2);
  symtab_free(&st);
}

int main(void) {
  printf("test_symtab:\n");
  RUN(test_init_free);
  RUN(test_intern_single);
  RUN(test_intern_dedup);
  RUN(test_intern_multiple);
  RUN(test_find_present);
  RUN(test_find_absent);
  RUN(test_find_empty);
  RUN(test_intern_empty_string);
  RUN(test_prefixed_keys);
  RUN(test_many_entries);
  RUN(test_get_stable_after_growth);
  RUN(test_intern_f);
  RUN(test_double_free);
  RUN(test_start_num);
  printf("all ok\n");
  return 0;
}
