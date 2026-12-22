#pragma once

#include <mir.h>
#include <stdio.h>

// Write the implementation part of the generated header: the runtime source, then the module translated to C.
// Every import of the module must be defined by the runtime.
void codegen_write_c(MIR_context_t ctx, MIR_module_t module, const char* runtime, FILE* out);

// Values up to `last`, and above the previous range, go to `target`.
typedef struct {
  int32_t last;
  MIR_label_t target;
} CodegenRange;
typedef CodegenRange* CodegenRanges;

// Jump by value, with a binary search. Ranges are ascending, the last one also takes everything above.
void codegen_branch(MIR_context_t ctx, MIR_item_t func, MIR_op_t value, CodegenRanges ranges);

// Write a piece of C: `$` stands for the prefix, `@` for the prefix in camel case.
void codegen_template(FILE* out, const char* prefix, const char* text);
void codegen_camel(FILE* out, const char* name);
