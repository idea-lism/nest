#pragma once

#include <mir.h>
#include <stdio.h>

// Write the implementation part of the generated header: the runtime source, then the module translated to C.
// Every import of the module must be defined by the runtime.
void codegen_write_c(MIR_context_t ctx, MIR_module_t module, const char* runtime, FILE* out);
