// specs/wasm.md
#pragma once

#include "parse.h"

#include <stdio.h>

// `nest w`. The grammar went through post_process.
bool wasm_gen(ParseState* ps, FILE* out);       // the JS module. False on error, which is in errno
void wasm_gen_types(ParseState* ps, FILE* out); // for TypeScript
