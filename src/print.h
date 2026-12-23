// specs/example_test.md: the same output as the generated program, without generating C
#pragma once

#include "parse.h"
#include "tree.h"

#include <stdio.h>

void print_escaped(const char* s, int32_t size, FILE* out);
// `text`: the ustr that was parsed
void print_errors(ParseState* ps, TreeErrors errors, const char* text, FILE* out);
// Of a version without errors
void print_tree(ParseState* ps, const Tree* tree, uint32_t version, FILE* out);
