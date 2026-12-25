#include "codegen.h"
#include "darray.h"

#include <ctype.h>
#include <mir2c/mir2c.h>
#include <mir2wasm/mir2wasm.h>

void codegen_write_c(MIR_context_t ctx, MIR_module_t module, FILE* out) {
  // mir2c declares an import as `extern char name[]`, which clashes with the runtime's definition.
  // It skips items that already have an address.
  for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items); item; item = DLIST_NEXT(MIR_item_t, item)) {
    if (item->item_type == MIR_import_item) {
      item->addr = (void*)1;
    }
  }
  MIR_module2c(ctx, out, module);
}

void codegen_write_wasm(MIR_context_t ctx, MIR_module_t module, FILE* out) {
  for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items); item; item = DLIST_NEXT(MIR_item_t, item)) {
    item->export_p |= item->item_type == MIR_func_item;
  }
  // Asks MIR to import the memory. Not in `module`: the JIT and C have no such thing.
  MIR_new_module(ctx, "memory");
  MIR_new_import(ctx, "memory");
  MIR_finish_module(ctx);
  MIR_module2wasm(ctx, out, NULL); // all modules
}

// Over ranges[from..to].
static void _branch(MIR_context_t ctx, MIR_item_t func, MIR_op_t value, CodegenRanges ranges, size_t from, size_t to) {
  if (from + 2 == to && ranges[from].target == ranges[to].target && ranges[from].last + 1 == ranges[from + 1].last) {
    MIR_append_insn(ctx, func,
                    MIR_new_insn(ctx, MIR_BEQ, MIR_new_label_op(ctx, ranges[from + 1].target), value,
                                 MIR_new_int_op(ctx, ranges[from + 1].last)));
    from = to;
  }
  if (from == to) {
    MIR_append_insn(ctx, func, MIR_new_insn(ctx, MIR_JMP, MIR_new_label_op(ctx, ranges[from].target)));
    return;
  }
  size_t mid = (from + to) / 2;
  MIR_label_t low = from == mid ? ranges[from].target : MIR_new_label(ctx);
  MIR_append_insn(ctx, func,
                  MIR_new_insn(ctx, MIR_BLE, MIR_new_label_op(ctx, low), value, MIR_new_int_op(ctx, ranges[mid].last)));
  _branch(ctx, func, value, ranges, mid + 1, to);
  if (from < mid) {
    MIR_append_insn(ctx, func, low);
    _branch(ctx, func, value, ranges, from, mid);
  }
}

void codegen_branch(MIR_context_t ctx, MIR_item_t func, MIR_op_t value, CodegenRanges ranges) {
  _branch(ctx, func, value, ranges, 0, darray_size(ranges) - 1);
}

void codegen_camel(FILE* out, const char* name) {
  bool is_start = true;
  for (; *name; name++) {
    if (*name != '_') {
      fputc(is_start ? toupper((uint8_t)*name) : *name, out);
    }
    is_start = *name == '_';
  }
}

void codegen_template(FILE* out, const char* prefix, const char* text) {
  for (; *text; text++) {
    if (*text == '$') {
      fputs(prefix, out);
    } else if (*text == '@') {
      codegen_camel(out, prefix);
    } else {
      fputc(*text, out);
    }
  }
}
