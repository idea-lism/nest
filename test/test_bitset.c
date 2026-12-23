#include "../src/bitset.h"
#include "rand.h"

#include <assert.h>
#include <stdio.h>

#define BIT_SIZE 400

static void _expect(Bitset* bs, const bool* bits) {
  uint32_t size = 0;
  for (uint32_t i = 0; i < BIT_SIZE + 100; i++) { // beyond what is allocated too
    bool expected = i < BIT_SIZE && bits[i];
    assert(bitset_contains(bs, i) == expected);
    size += expected;
  }
  assert(bitset_size(bs) == size);
}

// Up to `size` bits, some of them twice
static Bitset* _random(uint32_t* seed, bool* bits, uint32_t size) {
  Bitset* bs = bitset_new();
  for (uint32_t i = 0; size && i < _rand(seed, 40); i++) {
    uint32_t bit = _rand(seed, size);
    bitset_add_bit(bs, bit);
    bits[bit] = true;
  }
  return bs;
}

int main(void) {
  printf("test_bitset:\n");
  bitset_del(NULL);

  // around the borders of the chunks
  Bitset* bs = bitset_new();
  bool bits[BIT_SIZE] = {0};
  _expect(bs, bits);
  for (uint32_t i = 0; i < BIT_SIZE; i += i % 64 == 1 ? 62 : 1) {
    bitset_add_bit(bs, i);
    bits[i] = true;
    _expect(bs, bits);
  }
  bitset_del(bs);

  uint32_t seed = 1;
  for (int32_t n = 0; n < 5000; n++) {
    bool a_bits[BIT_SIZE] = {0};
    bool b_bits[BIT_SIZE] = {0};
    bool and_bits[BIT_SIZE];
    bool or_bits[BIT_SIZE];
    Bitset* a = _random(&seed, a_bits, _rand(&seed, BIT_SIZE + 1)); // 0 = empty
    Bitset* b = _random(&seed, b_bits, _rand(&seed, BIT_SIZE + 1));
    for (int32_t i = 0; i < BIT_SIZE; i++) {
      and_bits[i] = a_bits[i] && b_bits[i];
      or_bits[i] = a_bits[i] || b_bits[i];
    }
    Bitset* both = bitset_and(a, b);
    _expect(both, and_bits);
    _expect(a, a_bits);
    bitset_or_into(a, b);
    _expect(a, or_bits);
    _expect(b, b_bits);
    bitset_del(both);
    bitset_del(a);
    bitset_del(b);
  }
  printf("all ok\n");
  return 0;
}
