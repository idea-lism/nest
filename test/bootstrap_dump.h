// What a .nest source says, as text: once from the ParseState, once from the tree of the generated parser.
#pragma once

#include "../src/parse.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { DUMP_IGNORED, DUMP_EFFECTS, DUMP_EXAMPLES, DUMP_FRAGS, DUMP_SCOPES, DUMP_RULES, DUMP_SIZE };

typedef struct {
  char s[1 << 17];
  size_t size;
} Dump;

typedef struct {
  int32_t line;
  int32_t col;
} Position;

__attribute__((format(printf, 2, 3))) void dump(Dump* d, const char* fmt, ...);

// The ParseState comes from parse_nest, without post_process.
void dump_parse_state(Dump dumps[DUMP_SIZE], const ParseState* ps);

// Runs the parser generated from specs/bootstrap.nest. False with the position of the first error.
bool dump_generated(Dump dumps[DUMP_SIZE], const char* src, size_t size, Position* error);
