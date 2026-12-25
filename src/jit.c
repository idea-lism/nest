#include "jit.h"
#include "darray.h"
#include "module_gen.h"

#include <mir-gen.h>

static void _load_runtime(MIR_context_t ctx) {
  const struct {
    const char* name;
    void* addr;
  } imports[] = {
      {"lex_next", (void*)lex_next},       {"lex_accept", (void*)lex_accept},
      {"lex_holds", (void*)lex_holds},     {"lex_feed", (void*)lex_feed},
      {"lex_begin", (void*)lex_begin},     {"lex_end", (void*)lex_end},
      {"lex_fail", (void*)lex_fail},       {"lex_hook", (void*)lex_hook},
      {"ll_push", (void*)ll_push},         {"lex_undeclared", (void*)lex_undeclared},
      {"ll_enter", (void*)ll_enter},       {"ll_open", (void*)ll_open},
      {"ll_choose", (void*)ll_choose},     {"ll_drop", (void*)ll_drop},
      {"lex_retreat", (void*)lex_retreat}, {"lex_try", (void*)lex_try},
  };
  for (size_t i = 0; i < sizeof(imports) / sizeof(imports[0]); i++) {
    MIR_load_external(ctx, imports[i].name, imports[i].addr);
  }
}

Jit jit_new(ParseState* ps, uint32_t (*hook)(void* user, int32_t hook_id, Span span)) {
  MIR_context_t ctx = MIR_init();
  MIR_gen_init(ctx);
  GrammarModule m = module_gen(ctx, ps);
  MIR_load_module(ctx, m.module);
  _load_runtime(ctx);
  MIR_link(ctx, MIR_set_gen_interface, NULL);
  return (Jit){
      .ctx = ctx,
      .lex =
          {
              .scan = (int64_t (*)(int64_t, int64_t))m.lexer.scan->addr,
              .look = (int64_t (*)(int64_t, int64_t))m.lexer.look->addr,
              .act = (void (*)(int64_t, int64_t))m.lexer.act->addr,
              .eof = (int64_t (*)(int64_t, int64_t))m.lexer.eof->addr,
              .hook = hook,
              .main_scope_id = vpa_main_scope_id(&ps->vpa),
          },
      .ll =
          {
              .expand = (void (*)(int64_t, int64_t, int64_t))m.expand->addr,
              .term_size = (int32_t)(symtab_count(&ps->vpa.tokens) + darray_size(ps->vpa.scopes)) + 1,
          },
  };
}

void jit_del(Jit* jit) {
  MIR_gen_finish(jit->ctx);
  MIR_finish(jit->ctx);
}
