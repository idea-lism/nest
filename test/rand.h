#pragma once

#include <stdint.h>

static uint32_t _rand(uint32_t* seed, uint32_t n) {
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed % n;
}
