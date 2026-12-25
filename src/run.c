#include "run.h"
#include "aut_gen.h"
#include "darray.h"
#include "jit.h"
#include "print.h"
#include "re.h"
#include "ustr.h"

#include <mir-gen.h>
#include <string.h>

// --- nest p ---

typedef struct {
  HookExamples examples;
  const char* text;
} Stub;

static uint32_t _hook(void* data, int32_t hook_id, Span span) {
  Stub* stub = data;
  UstrByteSlice match = ustr_slice_bytes(stub->text, span.start, span.end);
  for (size_t i = 0; i < darray_size(stub->examples); i++) {
    HookExample* example = &stub->examples[i];
    if (example->hook_id == hook_id && darray_size(example->text) == (size_t)match.size &&
        memcmp(example->text, match.s, (size_t)match.size) == 0) {
      return example->result;
    }
  }
  return 0;
}

bool run_parser(ParseState* ps, const char* text) {
  Jit jit = jit_new(ps, _hook);
  Tree* tree = tree_new();
  Stub stub = {ps->examples, text};
  uint32_t version = lex_run(&jit.lex, &jit.ll, tree, text, NULL, (LexUser){.data = &stub});
  TreeErrors errors = tree_errors(tree, version);
  bool ok = darray_size(errors) == 0;
  if (ok) {
    print_tree(ps, tree, version, stdout);
  } else {
    print_errors(ps, errors, text, stderr);
  }
  darray_del(errors);
  tree_del(tree);
  jit_del(&jit);
  return ok;
}

// --- nest l ---

typedef struct {
  UstrIter next; // what the scanner reads
  UstrIter end;  // of the match
} Scanner;

static int64_t _next(int64_t scanner) { return ustr_iter_next(&((Scanner*)scanner)->next); }

static void _accept(int64_t scanner) {
  Scanner* s = (Scanner*)scanner;
  s->end = s->next;
}

static int64_t _holds(int64_t, int64_t) { return 0; } // never called: there are no lookaheads
static int64_t _retreat(int64_t) { return 0; }

static MIR_item_t _scanner(MIR_context_t ctx, TokenDefs token_defs) {
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_lparen(re);
  for (size_t i = 0; i < darray_size(token_defs); i++) {
    re_fork(re);
    re_ir_exec(re, token_defs[i], NULL);
    re_action(re, (int32_t)i + 1);
  }
  re_rparen(re);
  aut_optimize(aut);
  MIR_item_t func = aut_gen(ctx, &(AutInput){.aut = aut}, 1, "scan");
  re_del(re);
  aut_del(aut);
  return func;
}

// Print the tokens, or errors. False if there are any.
static bool _split(int64_t (*scan)(int64_t, int64_t), const char* text) {
  Scanner s;
  ustr_iter_init(&s.end, text, 0);
  int32_t line = 1;
  int32_t line_start = 0; // codepoint index
  int32_t skipped_to = -1;
  bool ok = true;
  while (s.end.byte_index < s.end.bytesize) {
    UstrIter start = s.end;
    s.next = start;
    int64_t action_id = scan((int64_t)&s, 0);
    if (s.end.byte_index > start.byte_index) {
      printf("%d \"", (int)action_id);
      print_escaped(text + start.byte_index, s.end.byte_index - start.byte_index, stdout);
      puts("\"");
    } else {                                // no match, or an empty one
      if (skipped_to != start.byte_index) { // one error for adjacent ones
        fprintf(stderr, "%d:%d: token error\n", line, start.cp_index - line_start + 1);
      }
      ustr_iter_next(&s.end);
      skipped_to = s.end.byte_index;
      ok = false;
    }
    while (start.byte_index < s.end.byte_index) {
      if (ustr_iter_next(&start) == '\n') {
        line++;
        line_start = start.cp_index;
      }
    }
  }
  return ok;
}

bool run_lexer(TokenDefs token_defs, const char* text) {
  MIR_context_t ctx = MIR_init();
  MIR_gen_init(ctx);
  MIR_module_t module = MIR_new_module(ctx, "nest");
  MIR_item_t scan = _scanner(ctx, token_defs);
  MIR_finish_module(ctx);
  MIR_load_module(ctx, module);
  MIR_load_external(ctx, "lex_next", (void*)_next);
  MIR_load_external(ctx, "lex_accept", (void*)_accept);
  MIR_load_external(ctx, "lex_holds", (void*)_holds);
  MIR_load_external(ctx, "lex_retreat", (void*)_retreat);
  MIR_link(ctx, MIR_set_gen_interface, NULL);
  bool ok = _split((int64_t (*)(int64_t, int64_t))scan->addr, text);
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  return ok;
}
