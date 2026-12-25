Dynamic array util.

### Idea

A typical dynamic array is:

```c
struct A {
  Elem* elems;
  size_t size;
  size_t cap;
};
```

With fat pointer trick, we can put size / cap before the elems start, on heap it is:

```c
struct Heap {
  uint32_t byte_cap;
  uint32_t elem_size;
  uint64_t elem_count; // 16 bytes on 32-bit targets too, so elems are aligned
  Elem elems[]; // after alloc / realloc, we return the start address of elems
}
```

Then the usage site is simply:

```c
struct A {
  Elem* elems;
};
```

### Interface

```c
// Element size is fixed for the lifetime of the array. NULL is a valid empty
// array for reads (darray_size(NULL) == 0), but grow/insert on NULL return NULL
// instead of allocating.
void* darray_new(uint32_t elem_size, size_t elem_count);   // zero-filled
void* darray_grow(void* a, size_t new_elem_count);         // new space zero-filled
size_t darray_size(void* a);                               // element count, not bytes
void darray_del(void* a);                                  // frees the heap, not the elements

// Append one element. Implemented as a macro: evaluates `elem` once.
#define darray_push(arr, elem) /* ... */

// Append `b` to `a`, of equal elem_size. If one is NULL, return the other one.
void* darray_concat(void* a, void* b);

// Insert `elem` at `pos`, shifting the tail right. `pos <= size`.
void* darray_insert(void* a, size_t pos, const void* elem);
```

`darray_size()` is cheap; don't pre-assign it to a local variable.

### Leak Detection

darray is used a lot. So for more helpful [leak detection](xmalloc.md), the APIs are macros. With
`XMALLOC_TRACE` they add `__FUNCTION__, __LINE__`, which the functions pass on to `xmalloc_traced`.
