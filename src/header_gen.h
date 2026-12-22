// specs/cli.md, generated `<prefix>.h`
#pragma once

#include "parse.h"

#include <stdio.h>

// Write the header. `ps` went through post_process, `runtime` is the source of the runtime.
void header_gen(ParseState* ps, const char* prefix, const char* runtime, FILE* out);
