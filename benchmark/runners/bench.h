// The same measurement for all parsers. A runner defines the functions below.
// Usage: runner <file>. Prints "parse_us,memory_kb,edit_us", edit_us is 0 without incremental parsing.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

typedef struct {
  size_t at; // one byte was inserted here
  uint32_t row;
  uint32_t col;
} BenchEdit;

// Text to result, freed again.
static void bench_parse(const char* s, size_t size);
// Parse and keep the result, then update it after each edit. `s` is the whole new text.
static void bench_open(const char* s, size_t size);
static void bench_edit(const char* s, size_t size, BenchEdit edit);
static void bench_close(void);
static const int bench_has_edits;

// All parsers must accept the whole input.
[[noreturn]] static void bench_fail(void) {
  fputs("the parser rejects the input\n", stderr);
  exit(1);
}

static double bench_now_us(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
}

static int bench_compare(const void* a, const void* b) {
  double x = *(const double*)a;
  double y = *(const double*)b;
  return (x > y) - (x < y);
}

static double bench_median(double* times, int size) {
  qsort(times, (size_t)size, sizeof(double), bench_compare);
  return times[size / 2];
}

static long bench_peak_memory(void) {
  struct rusage usage;
  getrusage(RUSAGE_SELF, &usage);
#ifdef __APPLE__
  return usage.ru_maxrss / 1024;
#else
  return usage.ru_maxrss;
#endif
}

static uint32_t bench_rand(uint32_t* seed) {
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed;
}

enum { BENCH_MAX_RUNS = 100000, BENCH_EDITS = 200 };

static double bench_times[BENCH_MAX_RUNS];

// Type a digit behind another one, at random places: the text stays valid.
static double bench_edits(char* s, size_t size) {
  uint32_t seed = 1;
  bench_open(s, size);
  for (int i = 0; i < BENCH_EDITS; i++) {
    size_t at = bench_rand(&seed) % size;
    while (s[at] < '1' || s[at] > '9') {
      at = (at + 1) % size;
    }
    at++;
    memmove(s + at + 1, s + at, size - at + 1);
    s[at] = '7';
    size++;
    BenchEdit edit = {.at = at};
    for (size_t j = 0; j < at; j++) {
      edit.col = s[j] == '\n' ? 0 : edit.col + 1;
      edit.row += s[j] == '\n';
    }
    double start = bench_now_us();
    bench_edit(s, size, edit);
    bench_times[i] = bench_now_us() - start;
  }
  bench_close();
  return bench_median(bench_times, BENCH_EDITS);
}

int main(int argc, char** argv) {
  FILE* f = argc == 2 ? fopen(argv[1], "rb") : NULL;
  if (!f) {
    fputs("usage: runner <file>\n", stderr);
    return 2;
  }
  fseek(f, 0, SEEK_END);
  size_t size = (size_t)ftell(f);
  rewind(f);
  char* s = calloc(size + BENCH_EDITS + 1, 1);
  if (fread(s, 1, size, f) != size) {
    return 2;
  }
  fclose(f);
  memset(bench_times, 0, sizeof(bench_times)); // so it does not count as memory of the parser

  long memory = bench_peak_memory();
  bench_parse(s, size);
  memory = bench_peak_memory() - memory;

  int runs = 0;
  for (double total = 0; runs < BENCH_MAX_RUNS && (total < 1e6 || runs < 11); runs++) {
    double start = bench_now_us();
    bench_parse(s, size);
    bench_times[runs] = bench_now_us() - start;
    total += bench_times[runs];
  }
  double parse_us = bench_median(bench_times, runs);
  printf("%.2f,%ld,%.2f\n", parse_us, memory, bench_has_edits ? bench_edits(s, size) : 0.0);
  free(s);
}
