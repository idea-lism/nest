#pragma once

#include <mir.h>
#include <stdio.h>

// Write one self-contained C file: the runtime source, then the module translated to C.
// Every import of the module must be defined by the runtime.
void codegen_write_c(MIR_context_t ctx, MIR_module_t module, const char* runtime, FILE* out);
