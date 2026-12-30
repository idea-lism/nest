// specs/server.md: where the names of a .nest file lead
#pragma once

#include "parse.h"
#include "tree.h"

typedef Span* Spans;

// Of the name at `at`, in source order. `grammar` is bootstrap.nest, `tree` and `version` are of `text`, which may have
// errors. Caller frees the darray.
Spans definition_find(const ParseState* grammar, const Tree* tree, uint32_t version, const char* text, int32_t at);
