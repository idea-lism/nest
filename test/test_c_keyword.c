#include "../src/c_keyword.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

int main(void) {
  const char* keywords[] = {"alignas", "asm", "char", "int", "nullptr", "typeof", "while", "_Bool", "_Thread_local"};
  for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
    assert(is_c_keyword(keywords[i]));
  }
  const char* others[] = {"", "Char", "chars", "cha", "plain_char", "is", "number"};
  for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
    assert(!is_c_keyword(others[i]));
  }
  printf("test_c_keyword: all ok\n");
  return 0;
}
