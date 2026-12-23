#include "bitset.h"
#include "xmalloc.h"

#include <string.h>

struct Bitset {
  uint64_t* chunks;
  uint32_t chunk_size;
};

static uint32_t _chunk_index(uint32_t offset) { return offset / 64; }
static uint64_t _chunk_mask(uint32_t offset) { return (uint64_t)1 << (offset % 64); }

static void _ensure_capacity(Bitset* bs, uint32_t chunk_idx) {
  if (chunk_idx < bs->chunk_size) {
    return;
  }
  uint32_t new_size = chunk_idx + 1;
  bs->chunks = XREALLOC(bs->chunks, new_size * sizeof(uint64_t));
  memset(bs->chunks + bs->chunk_size, 0, (new_size - bs->chunk_size) * sizeof(uint64_t));
  bs->chunk_size = new_size;
}

Bitset* bitset_new(void) { return XCALLOC(1, sizeof(Bitset)); }

void bitset_del(Bitset* bs) {
  if (!bs) {
    return;
  }
  XFREE(bs->chunks);
  XFREE(bs);
}

void bitset_add_bit(Bitset* bs, uint32_t offset) {
  uint32_t ci = _chunk_index(offset);
  _ensure_capacity(bs, ci);
  bs->chunks[ci] |= _chunk_mask(offset);
}

bool bitset_contains(Bitset* bs, uint32_t offset) {
  uint32_t ci = _chunk_index(offset);
  if (ci >= bs->chunk_size) {
    return false;
  }
  return (bs->chunks[ci] & _chunk_mask(offset)) != 0;
}

void bitset_or_into(Bitset* dest, Bitset* src) {
  for (uint32_t i = 0; i < src->chunk_size; i++) {
    if (src->chunks[i]) {
      _ensure_capacity(dest, i);
      dest->chunks[i] |= src->chunks[i];
    }
  }
}

Bitset* bitset_and(Bitset* s1, Bitset* s2) {
  uint32_t min_size = s1->chunk_size < s2->chunk_size ? s1->chunk_size : s2->chunk_size;
  Bitset* result = bitset_new();
  if (min_size == 0) {
    return result;
  }
  result->chunks = XCALLOC(min_size, sizeof(uint64_t));
  result->chunk_size = min_size;
  for (uint32_t i = 0; i < min_size; i++) {
    result->chunks[i] = s1->chunks[i] & s2->chunks[i];
  }
  return result;
}

uint32_t bitset_size(Bitset* bs) {
  uint32_t count = 0;
  for (uint32_t i = 0; i < bs->chunk_size; i++) {
    count += (uint32_t)__builtin_popcountll(bs->chunks[i]);
  }
  return count;
}
