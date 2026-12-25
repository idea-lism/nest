// specs/wasm.md: what the runtime needs of libc
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- Memory: blocks of 2^n bytes, a list of free ones for each n ---

typedef struct Block {
  size_t n;
  struct Block* next; // while it is free
} Block;

#define MIN_N 5
#define MAX_N 40
#define PAGE_BYTESIZE 65536

extern char __heap_base[]; // by the linker

static Block* free_blocks[MAX_N + 1];
static uintptr_t used_end; // no block has been behind it, 0 = there is none at all

static size_t _n(size_t size) {
  size_t n = MIN_N;
  while (((size_t)1 << n) - sizeof(Block) < size) {
    n++;
  }
  return n;
}

static Block* _new_block(size_t n) {
  uintptr_t start = used_end ? used_end : ((uintptr_t)__heap_base + 15) / 16 * 16;
  uintptr_t end = start + ((uintptr_t)1 << n);
  size_t page_size = (end + PAGE_BYTESIZE - 1) / PAGE_BYTESIZE;
  size_t old_page_size = __builtin_wasm_memory_size(0);
  if (page_size > old_page_size && __builtin_wasm_memory_grow(0, page_size - old_page_size) == SIZE_MAX) {
    return NULL;
  }
  used_end = end;
  Block* block = (Block*)start;
  block->n = n;
  return block;
}

void* malloc(size_t size) {
  if (size > ((size_t)1 << MAX_N) - sizeof(Block)) {
    return NULL;
  }
  size_t n = _n(size);
  Block* block = free_blocks[n];
  if (block) {
    free_blocks[n] = block->next;
  } else {
    block = _new_block(n);
  }
  return block ? block + 1 : NULL;
}

void free(void* ptr) {
  if (ptr) {
    Block* block = (Block*)ptr - 1;
    block->next = free_blocks[block->n];
    free_blocks[block->n] = block;
  }
}

void* calloc(size_t count, size_t size) {
  if (count >> 32 || size >> 32) { // the product would need 128 bits, and so libc
    return NULL;
  }
  void* ptr = malloc(count * size);
  return ptr ? memset(ptr, 0, count * size) : NULL;
}

void* realloc(void* ptr, size_t size) {
  size_t old_size = ptr ? ((size_t)1 << ((Block*)ptr - 1)->n) - sizeof(Block) : 0;
  if (ptr && size <= old_size) {
    return ptr;
  }
  void* new_ptr = malloc(size);
  if (new_ptr && ptr) {
    memcpy(new_ptr, ptr, old_size);
    free(ptr);
  }
  return new_ptr;
}

// Each is one instruction of wasm.

void* memcpy(void* restrict to, const void* restrict from, size_t size) { return __builtin_memcpy(to, from, size); }

void* memmove(void* to, const void* from, size_t size) { return __builtin_memmove(to, from, size); }

void* memset(void* to, int byte, size_t size) { return __builtin_memset(to, byte, size); }

// --- Fatal errors ---

[[noreturn]] __attribute__((import_name("fatal"))) void fatal(const char* message);

static char message[512]; // what does not fit is cut
static size_t message_size;

static void _add_char(char c) {
  if (message_size < sizeof(message) - 1) {
    message[message_size++] = c;
  }
}

static void _add_string(const char* s) {
  while (*s) {
    _add_char(*s++);
  }
}

static void _add_number(uint64_t number) {
  if (number > 9) {
    _add_number(number / 10);
  }
  _add_char((char)('0' + number % 10));
}

int fprintf(FILE*, const char* format, ...) {
  va_list args;
  va_start(args, format);
  for (const char* f = format; *f; f++) {
    if (*f != '%') {
      _add_char(*f);
      continue;
    }
    switch (*++f) {
    case 's':
      _add_string(va_arg(args, const char*));
      break;
    case 'd': {
      int64_t number = va_arg(args, int);
      _add_string(number < 0 ? "-" : "");
      _add_number((uint64_t)(number < 0 ? -number : number));
      break;
    }
    case 'z':
      f++;
      _add_number(va_arg(args, size_t));
      break;
    default:
      __builtin_trap();
    }
  }
  va_end(args);
  return 0;
}

void abort(void) {
  message[message_size] = '\0';
  fatal(message);
}

void assert_fail(const char* condition, const char* file, int line) {
  fprintf(stderr, "%s:%d: assertion failed: %s", file, line, condition);
  abort();
}
