#include "module_gen.h"
#include "ll_gen.h"

GrammarModule module_gen(MIR_context_t ctx, ParseState* ps) {
  GrammarModule m = {.module = MIR_new_module(ctx, "nest")};
  m.lexer = vpa_gen(ctx, &ps->vpa);
  LlError error;
  LlTable* table = ll_compile(ps->ll_rules, &error); // post_process has checked it
  m.expand = ll_gen(ctx, table, ps->literals);
  ll_table_del(table);
  MIR_finish_module(ctx);
  return m;
}
