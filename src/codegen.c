#include "codegen.h"

#include <mir2c/mir2c.h>

void codegen_write_c(MIR_context_t ctx, MIR_module_t module, const char* runtime, FILE* out) {
  // mir2c declares an import as `extern char name[]`, which clashes with the runtime's definition.
  // It skips items that already have an address.
  for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items); item; item = DLIST_NEXT(MIR_item_t, item)) {
    if (item->item_type == MIR_import_item) {
      item->addr = (void*)1;
    }
  }
  fputs(runtime, out);
  MIR_module2c(ctx, out, module);
}
