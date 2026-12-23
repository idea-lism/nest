// Test xmalloc traced leak detection
// Strategy: write small C programs, compile+run them, verify stderr output.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../build/subprocess.h"
#include "cc.h"
#include "crlf.h"

#define TEST(name) static void name(void)
#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

// --- Helpers ---

#define SRC_PATH BUILD_DIR "/test_xmalloc_prog.c"
#define BIN_PATH BUILD_DIR "/test_xmalloc_prog"

// Write source to file, compile, run, capture stderr. Returns malloc'd stderr string.
static char* _run_with(const char* option, const char* src, int* exit_code) {
  FILE* f = fopen(SRC_PATH, "w");
  assert(f);
  fputs(src, f);
  fclose(f);

  // Compile
  const char* compile_argv[] = {_cc(),    "-std=c23", option,          "-I",           "src", "-o",
                                BIN_PATH, SRC_PATH,   "src/xmalloc.c", "src/darray.c", NULL};
  struct subprocess_s proc;
  int ret = subprocess_create(compile_argv,
                              subprocess_option_inherit_environment | subprocess_option_combined_stdout_stderr |
                                  subprocess_option_search_user_path,
                              &proc);
  assert(ret == 0);
  int compile_exit = -1;
  subprocess_join(&proc, &compile_exit);
  if (compile_exit != 0) {
    char buf[4096];
    unsigned n = subprocess_read_stdout(&proc, buf, sizeof(buf) - 1);
    buf[n] = '\0';
    fprintf(stderr, "compile failed: %s\n", buf);
    subprocess_destroy(&proc);
    abort();
  }
  subprocess_destroy(&proc);

  // Run, capture stderr
  const char* run_argv[] = {BIN_PATH, NULL};
  ret = subprocess_create(run_argv, 0, &proc);
  assert(ret == 0);

  // Read all before the join: the program can't end while the pipe is full
  size_t cap = 4096;
  size_t total = 0;
  char* out = malloc(cap);
  for (size_t size; (size = fread(out + total, 1, cap - total - 1, subprocess_stderr(&proc)));) {
    total += size;
    cap *= 2;
    out = realloc(out, cap);
  }
  out[total] = '  ret = subprocess_create(run_argv, subprocess_option_enable_async, &proc); assert(ret == 0);
  subprocess_join(&proc, exit_code);

  // Read all stderr in a loop
  size_t cap = 4096;
  size_t total = 0;
  char* out = malloc(cap);
  for (;;) {
    if (total + 1024 > cap) {
      cap *= 2;
      out = realloc(out, cap);
    }
    unsigned n = subprocess_read_stderr(&proc, out + total, (unsigned)(cap - total - 1));
    if (n == 0) {
      break;
    }
    total += n;
  }
  out[total] = '\0';
  crlf_to_lf(out);
  '; subprocess_join(&proc, exit_code);
  crlf_to_lf(out);
  subprocess_destroy(&proc);

  remove(SRC_PATH);
  remove(BIN_PATH);
  return out;
}

static char* _run_program(const char* src, int* exit_code) { return _run_with("-DXMALLOC_TRACE", src, exit_code); }

// --- Tests ---

// Out of memory: abort and say where, with and without traces
TEST(test_oom) {
  const char* calls[] = {"XMALLOC(SIZE_MAX / 2)", "XCALLOC(SIZE_MAX / 4, 2)", "XREALLOC(NULL, SIZE_MAX / 2)"};
  for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); i++) {
    for (int32_t is_traced = 0; is_traced < 2; is_traced++) {
      char src[512];
      snprintf(src, sizeof(src),
               "#include \"xmalloc.h\"\n#include <stdint.h>\nint main(void) {\n  void* volatile p = %s;\n"
               "  return p == NULL;\n}\n",
               calls[i]);
      int ec;
      char* err = _run_with(is_traced ? "-DXMALLOC_TRACE" : "-DNO_TRACE", src, &ec);
      assert(ec != 0);
      assert(strstr(err, "OOM in main:4"));
      free(err);
    }
  }
}

// Each darray function reports the line that called it.
TEST(test_darray_callers) {
  const char* src = "#include \"darray.h\"\n"
                    "int main(void) {\n"
                    "  int* a = darray_new(4, 1);\n"
                    "  a = darray_grow(a, 100);\n"
                    "  int* b = darray_new(4, 100);\n"
                    "  b = darray_concat(b, a);\n"
                    "  int* c = darray_new(4, 4);\n"
                    "  c = darray_insert(c, 0, a);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "main:4\n") && strstr(err, "main:6\n") && strstr(err, "main:8\n"));
  assert(strstr(err, "3 leak(s) detected"));
  free(err);
}

TEST(test_no_leak) {
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* p = XMALLOC(64);\n"
                    "  XFREE(p);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_single_leak) {
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* p = XMALLOC(64);\n"
                    "  (void)p;\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "XMALLOC LEAK REPORT") != NULL);
  assert(strstr(err, "1 leak(s) detected") != NULL);
  assert(strstr(err, "main:3") != NULL);
  free(err);
}

TEST(test_multiple_leaks) {
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* a = XMALLOC(8);\n"
                    "  void* b = XCALLOC(1, 16);\n"
                    "  void* c = XMALLOC(32);\n"
                    "  (void)a; (void)b; (void)c;\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "XMALLOC LEAK REPORT") != NULL);
  assert(strstr(err, "3 leak(s) detected") != NULL);
  free(err);
}

TEST(test_partial_free) {
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* a = XMALLOC(8);\n"
                    "  void* b = XMALLOC(16);\n"
                    "  void* c = XMALLOC(32);\n"
                    "  XFREE(b);\n"
                    "  (void)a; (void)c;\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "2 leak(s) detected") != NULL);
  free(err);
}

TEST(test_calloc_no_leak) {
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* p = XCALLOC(10, 8);\n"
                    "  XFREE(p);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_realloc_tracked) {
  // realloc should update tracking — no leak if freed
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* p = XMALLOC(8);\n"
                    "  p = XREALLOC(p, 1024);\n"
                    "  XFREE(p);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_realloc_leak) {
  // realloc without free — should report 1 leak
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* p = XMALLOC(8);\n"
                    "  p = XREALLOC(p, 1024);\n"
                    "  (void)p;\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "1 leak(s) detected") != NULL);
  free(err);
}

TEST(test_caller_name_from_function) {
  // Leak report should show the allocating function name and line
  const char* src = "#include \"xmalloc.h\"\n"
                    "void* my_alloc_func(void) { return XMALLOC(64); }\n"
                    "int main(void) {\n"
                    "  void* p = my_alloc_func();\n"
                    "  (void)p;\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "my_alloc_func:2") != NULL);
  free(err);
}

TEST(test_many_allocs_trigger_expand) {
  // Allocate >4096 pointers to force hash table expansion (initial cap=1024)
  const char* src = "#include \"xmalloc.h\"\n"
                    "#include <stddef.h>\n"
                    "#define N 5000\n"
                    "int main(void) {\n"
                    "  void* ptrs[N];\n"
                    "  for (int i = 0; i < N; i++) ptrs[i] = XMALLOC(1);\n"
                    "  for (int i = 0; i < N; i++) XFREE(ptrs[i]);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_many_allocs_expand_with_leaks) {
  // Allocate many, free half — verify correct leak count
  const char* src = "#include \"xmalloc.h\"\n"
                    "#include <stddef.h>\n"
                    "#define N 2000\n"
                    "int main(void) {\n"
                    "  void* ptrs[N];\n"
                    "  for (int i = 0; i < N; i++) ptrs[i] = XMALLOC(1);\n"
                    "  for (int i = 0; i < N; i += 2) XFREE(ptrs[i]);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "XMALLOC LEAK REPORT") != NULL);
  assert(strstr(err, "1000 leak(s) detected") != NULL);
  free(err);
}

TEST(test_realloc_null_is_malloc) {
  // realloc(NULL, size) should behave like malloc — tracked
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  void* p = XREALLOC(NULL, 64);\n"
                    "  XFREE(p);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_free_null_safe) {
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  XFREE(NULL);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_alloc_free_cycle) {
  // Repeated alloc/free to same variable
  const char* src = "#include \"xmalloc.h\"\n"
                    "int main(void) {\n"
                    "  for (int i = 0; i < 10000; i++) {\n"
                    "    void* p = XMALLOC(16);\n"
                    "    XFREE(p);\n"
                    "  }\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_darray_leak) {
  // darray_new without darray_del should report leak with caller:line
  const char* src = "#include \"darray.h\"\n"
                    "#include <stdint.h>\n"
                    "void leaky(void) {\n"
                    "  int32_t* arr = darray_new(sizeof(int32_t), 0);\n"
                    "  (void)arr;\n"
                    "}\n"
                    "int main(void) {\n"
                    "  leaky();\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "XMALLOC LEAK REPORT") != NULL);
  assert(strstr(err, "1 leak(s) detected") != NULL);
  assert(strstr(err, "leaky:4") != NULL);
  free(err);
}

TEST(test_darray_no_leak) {
  const char* src = "#include \"darray.h\"\n"
                    "#include <stdint.h>\n"
                    "int main(void) {\n"
                    "  int32_t* arr = darray_new(sizeof(int32_t), 0);\n"
                    "  darray_del(arr);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

TEST(test_darray_grow_realloc_tracked) {
  // grow triggers realloc — should still be tracked correctly
  const char* src = "#include \"darray.h\"\n"
                    "#include <stdint.h>\n"
                    "int main(void) {\n"
                    "  int32_t* arr = darray_new(sizeof(int32_t), 0);\n"
                    "  for (int i = 0; i < 1000; i++) darray_push(arr, i);\n"
                    "  darray_del(arr);\n"
                    "  return 0;\n"
                    "}\n";
  int ec;
  char* err = _run_program(src, &ec);
  assert(ec == 0);
  assert(strstr(err, "LEAK") == NULL);
  free(err);
}

int main(void) {
  printf("--- %s ---\n", BUILD_DIR);

  RUN(test_oom);
  RUN(test_darray_callers);
  RUN(test_no_leak);
  RUN(test_single_leak);
  RUN(test_multiple_leaks);
  RUN(test_partial_free);
  RUN(test_calloc_no_leak);
  RUN(test_realloc_tracked);
  RUN(test_realloc_leak);
  RUN(test_caller_name_from_function);
  RUN(test_many_allocs_trigger_expand);
  RUN(test_many_allocs_expand_with_leaks);
  RUN(test_realloc_null_is_malloc);
  RUN(test_free_null_safe);
  RUN(test_alloc_free_cycle);
  RUN(test_darray_leak);
  RUN(test_darray_no_leak);
  RUN(test_darray_grow_realloc_tracked);

  printf("all ok\n");
  return 0;
}
