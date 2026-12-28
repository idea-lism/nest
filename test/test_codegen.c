#include "../src/codegen.h"
#include "../src/darray.h"
#include "../vendor/subprocess.h"
#include "cc.h"
#include "codegen_runtime.h"

#include <assert.h>
#include <mir-gen.h>
#include <stdlib.h>
#include <string.h>

#define INPUT "abc 12x 34 5?z"
#define EXPECTED "1:abc|4: |3:12x|4: |2:34|4: |2:5|0:?|1:z|"

// [a-z]+ = 1, [0-9]+ = 2, [0-9]+x = 3, " "+ = 4
static const char* SCANNER = //
    "m: module\n"
    "  import rt_next, rt_accept\n"
    "  export scan\n"
    "p_next: proto i32, i64:lexer\n"
    "p_accept: proto i64:lexer\n"
    "scan: func i32, i64:lexer\n"
    "  local i64:cp, i64:action\n"
    "  mov action, 0\n"
    "  call p_next, rt_next, cp, lexer\n"
    "  beqs space, cp, 32\n"
    "  blts done, cp, 48\n"
    "  bles digit, cp, 57\n"
    "  blts done, cp, 97\n"
    "  bles alpha, cp, 122\n"
    "  jmp done\n"
    "alpha:\n"
    "  mov action, 1\n"
    "  call p_accept, rt_accept, lexer\n"
    "  call p_next, rt_next, cp, lexer\n"
    "  blts done, cp, 97\n"
    "  bles alpha, cp, 122\n"
    "  jmp done\n"
    "digit:\n"
    "  mov action, 2\n"
    "  call p_accept, rt_accept, lexer\n"
    "  call p_next, rt_next, cp, lexer\n"
    "  beqs digit_x, cp, 120\n"
    "  blts done, cp, 48\n"
    "  bles digit, cp, 57\n"
    "  jmp done\n"
    "digit_x:\n"
    "  mov action, 3\n"
    "  call p_accept, rt_accept, lexer\n"
    "  jmp done\n"
    "space:\n"
    "  mov action, 4\n"
    "  call p_accept, rt_accept, lexer\n"
    "  call p_next, rt_next, cp, lexer\n"
    "  beqs space, cp, 32\n"
    "done:\n"
    "  ret action\n"
    "  endfunc\n"
    "  endmodule\n";

static MIR_module_t _scan_module(MIR_context_t ctx) {
  MIR_scan_string(ctx, SCANNER);
  return DLIST_TAIL(MIR_module_t, *MIR_get_module_list(ctx));
}

static void _read_all(FILE* f, char* buf, size_t cap) { buf[fread(buf, 1, cap - 1, f)] = 0; }

static void test_jit(void) {
  MIR_context_t ctx = MIR_init();
  MIR_gen_init(ctx);
  MIR_module_t module = _scan_module(ctx);
  MIR_load_module(ctx, module);
  MIR_load_external(ctx, "rt_next", (void*)rt_next);
  MIR_load_external(ctx, "rt_accept", (void*)rt_accept);
  MIR_link(ctx, MIR_set_gen_interface, NULL);
  MIR_item_t scan = DLIST_TAIL(MIR_item_t, module->items);

  char actual[256];
  FILE* out = tmpfile();
  rt_run((int32_t (*)(int64_t))scan->addr, INPUT, out);
  rewind(out);
  _read_all(out, actual, sizeof(actual));
  fclose(out);
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  assert(strcmp(actual, EXPECTED) == 0);
}

static int _run(const char* const argv[], char* output, size_t cap) {
  struct subprocess_s proc;
  int exit_code;
  assert(subprocess_create(argv,
                           subprocess_option_inherit_environment | subprocess_option_combined_stdout_stderr |
                               subprocess_option_search_user_path,
                           &proc) == 0);
  _read_all(subprocess_stdout(&proc), output, cap);
  assert(subprocess_join(&proc, &exit_code) == 0);
  subprocess_destroy(&proc);
  return exit_code;
}

// f(x) returns the number of the range that x is in, with 0 to 6 ranges and all kinds of neighbours.
static void test_branch(void) {
  const struct {
    int32_t last[6];
    int32_t target[6]; // the same number: one label for both
    size_t size;
  } cases[] = {
      {{9}, {1}, 1},
      {{4, 9}, {1, 2}, 2},
      {{4, 5, 9}, {1, 2, 1}, 3}, // one number apart from the rest: a single comparison
      {{4, 6, 9}, {1, 2, 1}, 3},
      {{4, 5, 9}, {1, 2, 3}, 3},
      {{-3, 0, 1, 2, 20, 30}, {1, 2, 3, 2, 1, 4}, 6},
      {{INT32_MIN, -1, 0, INT32_MAX}, {1, 2, 3, 4}, 4},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    MIR_context_t ctx = MIR_init();
    MIR_gen_init(ctx);
    MIR_module_t module = MIR_new_module(ctx, "branch");
    MIR_type_t ret = MIR_T_I64;
    MIR_item_t func = MIR_new_func(ctx, "f", 1, &ret, 1, MIR_T_I64, "x");
    MIR_label_t labels[7];
    for (int32_t j = 1; j < 7; j++) {
      labels[j] = MIR_new_label(ctx);
    }
    CodegenRanges ranges = darray_new(sizeof(CodegenRange), 0);
    for (size_t j = 0; j < cases[i].size; j++) {
      darray_push(ranges, ((CodegenRange){cases[i].last[j], labels[cases[i].target[j]]}));
    }
    codegen_branch(ctx, func, MIR_new_reg_op(ctx, MIR_reg(ctx, "x", func->u.func)), ranges);
    darray_del(ranges);
    for (int32_t j = 1; j < 7; j++) {
      MIR_append_insn(ctx, func, labels[j]);
      MIR_append_insn(ctx, func, MIR_new_ret_insn(ctx, 1, MIR_new_int_op(ctx, j)));
    }
    MIR_finish_func(ctx);
    MIR_finish_module(ctx);
    MIR_load_module(ctx, module);
    MIR_link(ctx, MIR_set_gen_interface, NULL);
    int64_t (*f)(int64_t) = (int64_t (*)(int64_t))func->addr;
    const int64_t values[] = {INT32_MIN, INT32_MIN + 1, INT32_MAX - 1, INT32_MAX, INT64_C(1) << 40};
    for (int64_t n = -50; n < 50; n++) {
      int64_t x = n < -45 ? values[n + 50] : n;
      size_t range = 0;
      while (range + 1 < cases[i].size && x > cases[i].last[range]) {
        range++;
      }
      assert(f(x) == cases[i].target[range]);
    }
    MIR_gen_finish(ctx);
    MIR_finish(ctx);
  }
}

static void test_template(void) {
  char actual[256];
  FILE* out = tmpfile();
  codegen_template(out, "my_calc", "@Ref $_get(@Ref); // 50% #\n");
  codegen_camel(out, "_foo__bar_x9_Yz_");
  rewind(out);
  _read_all(out, actual, sizeof(actual));
  fclose(out);
  assert(strcmp(actual, "MyCalcRef my_calc_get(MyCalcRef); // 50% #\nFooBarX9Yz") == 0);
}

static void test_write_c(void) {
  char runtime[4096];
  FILE* f = fopen("test/codegen_runtime.h", "r");
  assert(f);
  _read_all(f, runtime, sizeof(runtime));
  fclose(f);

  FILE* out = fopen(BUILD_DIR "/generated_scan.c", "w");
  assert(out);
  MIR_context_t ctx = MIR_init();
  fputs(runtime, out);
  codegen_write_c(ctx, _scan_module(ctx), out);
  MIR_finish(ctx);
  fputs("int main(void) { rt_run(scan, \"" INPUT "\", stdout); }\n", out);
  fclose(out);

  char output[4096];
  const char* bin = BUILD_DIR "/generated_scan";
  int exit_code =
      _run((const char*[]){_cc(), "-std=c23", BUILD_DIR "/generated_scan.c", "-o", bin, NULL}, output, sizeof(output));
  if (exit_code != 0) {
    fprintf(stderr, "%s", output);
  }
  assert(exit_code == 0);
  assert(_run((const char*[]){bin, NULL}, output, sizeof(output)) == 0);
  assert(strcmp(output, EXPECTED) == 0);
}

int main(void) {
  test_jit();
  printf("test_jit ok\n");
  test_branch();
  test_template();
  test_write_c();
  printf("test_write_c ok\n");
  return 0;
}
