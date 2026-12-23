#include "../src/darray.h"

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

typedef int32_t* Numbers;

// 1, 2, ... size
static Numbers _count_to(int32_t size) {
  Numbers numbers = darray_new(sizeof(int32_t), 0);
  for (int32_t i = 1; i <= size; i++) {
    darray_push(numbers, i);
  }
  return numbers;
}

static void _expect(Numbers numbers, const int32_t* expected, size_t size) {
  assert(darray_size(numbers) == size);
  assert(memcmp(numbers, expected, size * sizeof(int32_t)) == 0);
}

#define EXPECT(numbers, ...)                                                                                           \
  _expect(numbers, (int32_t[]){__VA_ARGS__}, sizeof((int32_t[]){__VA_ARGS__}) / sizeof(int32_t))

static void test_new(void) {
  Numbers numbers = darray_new(sizeof(int32_t), 6);
  EXPECT(numbers, 0, 0, 0, 0, 0, 0);
  darray_del(numbers);
}

static void test_null(void) {
  assert(darray_size(NULL) == 0);
  assert(darray_grow(NULL, 3) == NULL);
  assert(darray_insert(NULL, 0, &(int32_t){1}) == NULL);
  assert(darray_concat(NULL, NULL) == NULL);
  darray_del(NULL);
}

static void test_push(void) {
  Numbers numbers = _count_to(1000);
  assert(darray_size(numbers) == 1000);
  for (int32_t i = 0; i < 1000; i++) {
    assert(numbers[i] == i + 1);
  }
  darray_del(numbers);

  // the caller's names don't clash with the macro's
  size_t* sizes = darray_new(sizeof(size_t), 1);
  size_t _n = 42;
  darray_push(sizes, _n);
  assert(sizes[1] == 42);
  darray_del(sizes);
}

// New elements are zero, whatever was there, within the capacity or beyond.
static void test_grow(void) {
  for (size_t size = 0; size <= 40; size++) {
    for (size_t new_size = 0; new_size <= 100; new_size++) {
      Numbers numbers = _count_to(40);
      numbers = darray_grow(numbers, size);
      numbers = darray_grow(numbers, new_size);
      assert(darray_size(numbers) == new_size);
      for (size_t i = 0; i < new_size; i++) {
        assert(numbers[i] == (i < size ? (int32_t)i + 1 : 0));
      }
      darray_del(numbers);
    }
  }
}

static void test_concat(void) {
  Numbers a = _count_to(3);
  Numbers b = _count_to(2);
  a = darray_concat(a, b);
  EXPECT(a, 1, 2, 3, 1, 2);
  EXPECT(b, 1, 2);
  assert(darray_concat(a, NULL) == a);
  assert(darray_concat(NULL, a) == a);
  b = darray_grow(b, 0);
  a = darray_concat(a, b);
  EXPECT(a, 1, 2, 3, 1, 2);
  b = darray_concat(b, a);
  EXPECT(b, 1, 2, 3, 1, 2);
  darray_del(a);
  darray_del(b);
}

static void test_insert(void) {
  Numbers numbers = _count_to(3);
  numbers = darray_insert(numbers, 0, &(int32_t){7});
  numbers = darray_insert(numbers, 4, &(int32_t){8}); // at the end, grows
  numbers = darray_insert(numbers, 2, &(int32_t){9});
  EXPECT(numbers, 7, 1, 9, 2, 3, 8);
  darray_del(numbers);
}

int main(void) {
  printf("test_darray:\n");
  RUN(test_new);
  RUN(test_null);
  RUN(test_push);
  RUN(test_grow);
  RUN(test_concat);
  RUN(test_insert);
  printf("all ok\n");
  return 0;
}
