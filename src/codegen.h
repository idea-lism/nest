#pragma once

#include <mir.h>
#include <stdio.h>

// Write the module as C. The runtime comes before it, and defines every import of the module.
void codegen_write_c(MIR_context_t ctx, MIR_module_t module, FILE* out);

// Write the only module of `ctx` as wasm: its functions are exported, the runtime's and the memory are imported.
void codegen_write_wasm(MIR_context_t ctx, MIR_module_t module, FILE* out);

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
