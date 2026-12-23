#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef XMALLOC_TRACE // leak reports name the caller
#define DARRAY_CALLER_PARAMS , const char *caller, int line
#define DARRAY_CALLER , __FUNCTION__, __LINE__
#else
#define DARRAY_CALLER_PARAMS
#define DARRAY_CALLER
#endif

// Use the macros below.
void* darray_new_(uint32_t elem_size, size_t elem_count DARRAY_CALLER_PARAMS);
void* darray_grow_(void* a, size_t new_elem_count DARRAY_CALLER_PARAMS);
void darray_del_(void* a DARRAY_CALLER_PARAMS);
void* darray_concat_(void* a, void* b DARRAY_CALLER_PARAMS);
void* darray_insert_(void* a, size_t pos, const void* elem DARRAY_CALLER_PARAMS);

// returns elem count (not bytesize)
size_t darray_size(void* a);

#define darray_new(elem_size, elem_count) darray_new_(elem_size, elem_count DARRAY_CALLER)
// New elements are zero.
#define darray_grow(arr, new_elem_count) darray_grow_(arr, new_elem_count DARRAY_CALLER)
// free the heap, not the elem
#define darray_del(arr) darray_del_(arr DARRAY_CALLER)
// Appends b to a, both have the same elem_size. If one is NULL, returns the other.
#define darray_concat(a, b) darray_concat_(a, b DARRAY_CALLER)
#define darray_insert(a, pos, elem) darray_insert_(a, pos, elem DARRAY_CALLER)

#define darray_push(arr, elem)                                                                                         \
  do {                                                                                                                 \
    size_t darray_push_at = darray_size(arr);                                                                          \
    (arr) = darray_grow((arr), darray_push_at + 1);                                                                    \
    (arr)[darray_push_at] = (elem);                                                                                    \
  } while (0)
