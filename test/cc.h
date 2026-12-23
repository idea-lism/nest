#pragma once

#include <stdlib.h>

// The compiler for generated code
static const char* _cc(void) { return getenv("CC") ? getenv("CC") : "cc"; }
