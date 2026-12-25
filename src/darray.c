#include "darray.h"
#include "xmalloc.h"

#include <assert.h>
#include <string.h>

#ifdef XMALLOC_TRACE
#define DARRAY_PASS_CALLER , caller, line
#define DARRAY_ALLOC(size) xmalloc_traced(size, caller, line)
#define DARRAY_REALLOC(ptr, size) xrealloc_traced(ptr, size, caller, line)
#define DARRAY_FREE(ptr) xfree_traced(ptr, caller, line)
#else
#define DARRAY_PASS_CALLER
#define DARRAY_ALLOC XMALLOC
#define DARRAY_REALLOC XREALLOC
#define DARRAY_FREE XFREE
#endif

typedef struct {
  uint32_t elem_cap;
  uint32_t elem_size;
  uint64_t elem_count; // 16 bytes on 32-bit targets too, so elems are aligned
} DarrayHeader;

static DarrayHeader* _header(void* a) { return (DarrayHeader*)a - 1; }

void* darray_new_(uint32_t elem_size, size_t elem_count DARRAY_CALLER_PARAMS) {
  size_t cap = elem_count > 4 ? elem_count : 4;
  assert(cap <= UINT32_MAX);
  DarrayHeader* h = DARRAY_ALLOC(sizeof(DarrayHeader) + cap * elem_size);
  *h = (DarrayHeader){(uint32_t)cap, elem_size, elem_count};
  return memset(h + 1, 0, elem_count * elem_size);
}

static DarrayHeader* _reserve(DarrayHeader* h, size_t elem_count DARRAY_CALLER_PARAMS) {
  size_t cap = h->elem_cap;
  while (cap < elem_count) {
    cap *= 2;
  }
  assert(cap <= UINT32_MAX);
  h = DARRAY_REALLOC(h, sizeof(DarrayHeader) + cap * h->elem_size);
  h->elem_cap = (uint32_t)cap;
  return h;
}

void* darray_grow_(void* a, size_t new_elem_count DARRAY_CALLER_PARAMS) {
  if (!a) {
    return NULL;
  }
  DarrayHeader* h = _header(a);
  if (new_elem_count > h->elem_cap) {
    h = _reserve(h, new_elem_count DARRAY_PASS_CALLER);
  }
  size_t old_elem_count = h->elem_count;
  h->elem_count = new_elem_count;
  if (new_elem_count > old_elem_count) {
    memset((char*)(h + 1) + old_elem_count * h->elem_size, 0, (new_elem_count - old_elem_count) * h->elem_size);
  }
  return h + 1;
}

size_t darray_size(void* a) {
  if (!a) {
    return 0;
  }
  return _header(a)->elem_count;
}

void darray_del_(void* a DARRAY_CALLER_PARAMS) {
  if (!a) {
    return;
  }
  DARRAY_FREE(_header(a));
}

void* darray_concat_(void* a, void* b DARRAY_CALLER_PARAMS) {
  if (!a) {
    return b;
  }
  if (!b) {
    return a;
  }
  assert(a != b);
  uint32_t elem_size = _header(a)->elem_size;
  assert(elem_size == _header(b)->elem_size);
  size_t a_size = darray_size(a);
  size_t b_size = darray_size(b);
  a = darray_grow_(a, a_size + b_size DARRAY_PASS_CALLER);
  memcpy((char*)a + a_size * elem_size, b, b_size * elem_size);
  return a;
}

void* darray_insert_(void* a, size_t pos, const void* elem DARRAY_CALLER_PARAMS) {
  if (!a) {
    return a;
  }
  size_t size = darray_size(a);
  assert(pos <= size);
  uint32_t elem_size = _header(a)->elem_size;
  a = darray_grow_(a, size + 1 DARRAY_PASS_CALLER);
  char* p = (char*)a + pos * elem_size;
  memmove(p + elem_size, p, (size - pos) * elem_size);
  memcpy(p, elem, elem_size);
  return a;
}
