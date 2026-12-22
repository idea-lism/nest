// specs/example_test.md, the generated program
#pragma once

#include "parse.h"

#include <stdio.h>

// Goes between the runtime and the generated lexer: records the tokens it feeds.
void main_gen_trace(const char* prefix, FILE* out);
// `main`, behind everything else: prints the errors, the tokens and the tree of a file.
void main_gen(ParseState* ps, const char* prefix, FILE* out);
