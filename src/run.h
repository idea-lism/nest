// specs/cli.md: grammars run in memory, by MIR's JIT
#pragma once

#include "parse.h"

// `nest p`: the tree of a ustr goes to stdout, or its errors to stderr. False if there are any.
// The grammar went through post_process. Its hooks return what the %example lines say.
bool run_parser(ParseState* ps, const char* text);

typedef ReIr* TokenDefs; // the n-th one is action n

// `nest l`: the tokens go to stdout, errors to stderr. False if there are any.
// `text` is a ustr.
bool run_lexer(TokenDefs token_defs, const char* text);
