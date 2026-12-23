#include "ustr.h"
#include "ustr_intern.h"
#include <string.h>

static int32_t _bytesize(const char* s) { return *(const int32_t*)(s - sizeof(int32_t)); }

static const uint8_t* _marks(const char* s, int32_t size) { return (const uint8_t*)(s + size + 1); }

int32_t ustr_size_naive(const char* s) {
  int32_t size = _bytesize(s);
  const uint8_t* marks = _marks(s, size);
  int32_t count = 0;
  for (int32_t i = 0; i < size; i++) {
    if (marks[i / 8] & (1u << (i % 8))) {
      count++;
    }
  }
  return count;
}

UstrByteSlice ustr_slice_bytes_naive(const char* s, int32_t cp_start, int32_t cp_end) {
  int32_t size = _bytesize(s);
  const uint8_t* marks = _marks(s, size);
  int32_t cp = 0;
  int32_t byte_start = size;
  int32_t byte_end = size;
  for (int32_t i = 0; i < size; i++) {
    if (marks[i / 8] & (1u << (i % 8))) {
      byte_start = cp == cp_start ? i : byte_start;
      byte_end = cp == cp_end ? i : byte_end;
      cp++;
    }
  }
  return (UstrByteSlice){.s = s + byte_start, .size = byte_end > byte_start ? byte_end - byte_start : 0};
}
