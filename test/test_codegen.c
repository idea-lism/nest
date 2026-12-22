#include "../build/subprocess.h"
#include "../src/codegen.h"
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
  assert(subprocess_create(argv, subprocess_option_combined_stdout_stderr | subprocess_option_search_user_path,
                           &proc) == 0);
  _read_all(subprocess_stdout(&proc), output, cap);
  assert(subprocess_join(&proc, &exit_code) == 0);
  subprocess_destroy(&proc);
  return exit_code;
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
      _run((const char*[]){"cc", "-std=c23", BUILD_DIR "/generated_scan.c", "-o", bin, NULL}, output, sizeof(output));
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
  test_write_c();
  printf("test_write_c ok\n");
  return 0;
}
