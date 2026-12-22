#include "../build/subprocess.h"
#include "../src/codegen.h"
#include "vpa_gen_runtime.h"
#include "vpa_grammar.h"

#define MAX_INPUT_SIZE 30

typedef struct {
  Grammar grammar;
  VpaGenInput input;
  MIR_context_t ctx;
  LexCode code;
} Compiled;

static Compiled _compile(const char* src) {
  Compiled c = {.grammar = _read_grammar(src), .ctx = MIR_init()};
  c.input = _vpa_input(&c.grammar);
  c.code = _jit(c.ctx, &c.input);
  c.code.hook = trace_hook;
  return c;
}

static void _del_compiled(Compiled* c) {
  MIR_gen_finish(c->ctx);
  MIR_finish(c->ctx);
  _del_input(&c->input);
}

// --- Cases by hand ---

static void _expect_with(const char* src, const char* text, int32_t* hook_result, const char* expected) {
  Compiled c = _compile(src);
  trace_run(&c.code, text, hook_result);
  if (strcmp(trace, expected) != 0) {
    printf("\n%s\non %s\nexpected %s\nactual   %s\n", src, text, expected, trace);
    exit(1);
  }
  _del_compiled(&c);
}

static void _expect(const char* src, const char* text, const char* expected) {
  _expect_with(src, text, NULL, expected);
}

static void test_scopes(void) {
  const char* src = "M! - ; a+ a ; >S ; >T ; EOF .end\n"
                    "S! ( .v .begin s ; b b ; >S ; >T ; ) .end e\n"
                    "T  { .begin ; c c ; >S ; } .end";
  _expect(src, "aa", "M[0,0]( a[0,2] )[2,2] ");
  // `s` goes to the new scope, `e` to the caller
  _expect(src, "a(b)a", "M[0,0]( a[0,1] .v[1,2] S[1,2]( s[1,2] b[2,3] )[3,4] e[3,4] a[4,5] )[5,5] ");
  // T has no parser: its tokens go to the nearest one
  _expect(src, "{c}", "M[0,0]( c[1,2] )[3,3] ");
  _expect(src, "({c})", "M[0,0]( .v[0,1] S[0,1]( s[0,1] c[2,3] )[4,5] e[4,5] )[5,5] ");
  _expect(src, "{(b)c}", "M[0,0]( .v[1,2] S[1,2]( s[1,2] b[2,3] )[3,4] e[3,4] c[4,5] )[6,6] ");
}

static void test_actions(void) {
  _expect("%ignore x\nM! - ; a x ; b ; c a b ; EOF .end", "abc",
          "M[0,0]( a[2,3] b[2,3] )[3,3] ");                            // ignored, empty, two
  _expect("M! - ; a a ; EOF e", "a", "M[0,0]( a[0,1] e[1,1] )[1,1] "); // without .end
  _expect("M! - ; >S ; EOF .end\nS! ( .begin ; b b ; EOF e .end", "(b",
          "M[0,0]( S[0,1]( b[1,2] e[2,2] )[2,2] )[2,2] "); // both scopes accept the end
  _expect("M! - ; ab a ; a b ; aE*C c ; EOF .end", "abaaéé中", "M[0,0]( a[0,2] b[2,3] c[3,7] )[7,7] ");
}

static void test_errors(void) {
  const char* src = "M! - ; a+ a ; bc b ; q .fail a ; >S ; EOF .end\nS! ( .begin ; b b ; \"\" .fail ; ) .end";
  _expect(src, "axya", "M[0,0]( a[0,1] a[3,4] )[4,4] skipped M[1,3] "); // merged
  _expect(src, "xaE", "M[0,0]( a[1,2] )[3,3] skipped M[0,1] skipped M[2,3] ");
  _expect(src, "bba", "M[0,0]( a[2,3] )[3,3] skipped M[0,2] ");                          // half of bc
  _expect(src, "aqa", "M[0,0]( a[0,1] a[2,3] )[3,3] skipped M[1,2] ");                   // not the action behind .fail
  _expect(src, "(bxxb)", "M[0,0]( S[0,1]( b[1,2] b[4,5] )[5,6] )[6,6] skipped S[2,4] "); // .fail on nothing
  _expect(src, "a(b", "M[0,0]( a[0,1] S[1,2]( b[2,3] )[3,3] )[3,3] unclosed S[3,3] ");
  _expect("M! - ; a a", "a", "M[0,0]( a[0,1] )[1,1] unclosed M[1,1] ");
}

static void test_lookahead(void) {
  const char* src = "M! - ; a+ &b a ; a+ b ; b !c c ; b d ; c c ; EOF .end";
  _expect(src, "aabcb", "M[0,0]( a[0,2] d[2,3] c[3,4] c[4,5] )[5,5] ");
  _expect(src, "aa", "M[0,0]( b[0,2] )[2,2] "); // the end of input is not a `b`
  // the match is not shortened: `a` alone would be fine
  _expect("M! - ; a+ !c a ; c c ; EOF .end", "aac", "M[0,0]( c[2,3] )[3,3] skipped M[0,2] ");
  _expect("M! - ; a &b+c a ; a b ; b b ; c c ; EOF .end", "abbcab",
          "M[0,0]( a[0,1] b[1,2] b[2,3] c[3,4] b[4,5] b[5,6] )[6,6] ");
  _expect("M! - ; >S ; a a ; EOF .end\nS! ( .begin ; \"\" &a .end ; b b", "(ba",
          "M[0,0]( S[0,1]( b[1,2] )[2,2] a[2,3] )[3,3] ");
  const char* hook = "M! - ; a &.v a ; a !.v b ; EOF .end";
  _expect_with(hook, "a", &(int32_t){1}, "M[0,0]( .v[0,1] a[0,1] )[1,1] ");
  _expect_with(hook, "a", &(int32_t){0}, "M[0,0]( .v[0,1] .v[0,1] b[0,1] )[1,1] ");
}

static void test_effects(void) {
  const char* src = "%.w=c|.end|.fail\nM! - ; >S ; a a ; EOF .end\nS! ( .begin ; a .w d ; b .v b ; ) .end";
  _expect_with(src, "(a)", &(int32_t){0}, "M[0,0]( S[0,1]( .w[1,2] d[1,2] )[2,3] )[3,3] ");
  _expect_with(src, "(a)", &(int32_t){1}, "M[0,0]( S[0,1]( .w[1,2] c[1,2] d[1,2] )[2,3] )[3,3] ");
  _expect_with(src, "(aa", &(int32_t){3}, "M[0,0]( S[0,1]( .w[1,2] c[1,2] )[1,2] d[1,2] a[2,3] )[3,3] ");
  _expect_with(src, "(a)", &(int32_t){4}, "M[0,0]( S[0,1]( .w[1,2] )[2,3] )[3,3] skipped S[1,2] ");
  _expect_with(src, "(b)", &(int32_t){99}, "M[0,0]( S[0,1]( .v[1,2] b[1,2] )[2,3] )[3,3] "); // no %effect: ignored
}

// --- Random grammars against a reference lexer ---

static uint32_t _rand(uint32_t* seed, uint32_t n) {
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed % n;
}

static char* _random_item(uint32_t* seed, char* p) {
  const char* items[] = {"a", "b", "c", "E", "C", "[a-b]", "[b-c]", "[c-C]"};
  return p + sprintf(p, "%s", items[_rand(seed, 8)]);
}

static char* _random_pattern(uint32_t* seed, char* p) {
  p = _random_item(seed, p); // so it can't be empty
  for (uint32_t size = _rand(seed, 3); size; size--) {
    p = _random_item(seed, p);
    p += sprintf(p, "%s", (const char*[]){"", "?", "*", "+"}[_rand(seed, 4)]);
  }
  return p;
}

static char* _random_lookahead(uint32_t* seed, char* p) {
  uint32_t kind = _rand(seed, 8);
  if (kind < 2) {
    *p++ = ' ';
    *p++ = "&!"[kind];
    return _random_pattern(seed, p);
  }
  return p + sprintf(p, "%s", kind == 2 ? " &.v" : kind == 3 ? " !.v" : "");
}

static void _random_scopes(uint32_t* seed, char* p) {
  const char* units[] = {"", " a", " b c", " x d", " .v", " .w a", " .fail", " a .fail b"};
  p += sprintf(p, "%%ignore x\n%%.w=e|.fail\n%%.u=f|.end\n");
  for (int32_t i = 0; i < 3; i++) {
    if (i == 0) {
      p += sprintf(p, "M! - ");
    } else {
      p += sprintf(p, "%c%c ", "MST"[i], " !"[_rand(seed, 2)]);
      p = _random_pattern(seed, p);
      p += sprintf(p, "%s .begin%s ", _rand(seed, 3) ? "" : " .v", _rand(seed, 3) ? "" : " s");
      p += sprintf(p, "; ");
      p = _random_pattern(seed, p);
      p = _random_lookahead(seed, p);
      p += sprintf(p, "%s ", (const char*[]){" .end", " .end e", " a .end", " .u"}[_rand(seed, 4)]);
    }
    for (uint32_t size = 1 + _rand(seed, 4); size; size--) {
      p += sprintf(p, "; ");
      p = _random_pattern(seed, p);
      p = _random_lookahead(seed, p);
      p += sprintf(p, "%s ", units[_rand(seed, 8)]);
    }
    p += sprintf(p, "%s", (const char*[]){"", "; >S ", "; >T ", "; >S ; >T "}[_rand(seed, 4)]);
    if (_rand(seed, 3) == 0) {
      p += sprintf(p, "; \"\"");
      p = _random_lookahead(seed, p);
      p += sprintf(p, "%s ", i && _rand(seed, 2) ? " .end" : " .fail");
    }
    p += sprintf(p, "%s", (const char*[]){"", "; EOF .end ", "; EOF e "}[_rand(seed, 3)]);
    *p++ = '\n';
  }
  *p = 0;
}

typedef struct {
  Grammar* g;
  const int32_t* input;
  int32_t size;
  Scope* scopes[MAX_INPUT_SIZE + 2];
  int32_t depth;
  int32_t start;
  int32_t end;
  bool has_failed;
  struct {
    char kind;
    int32_t scope_id;
    int32_t start;
    int32_t end;
  } errors[MAX_INPUT_SIZE * 2];
  int32_t error_size;
} Reference;

static Scope* _find_scope(Grammar* g, int32_t scope_id) {
  Scope* scope = g->scopes;
  while (scope->id != scope_id) {
    scope++;
  }
  return scope;
}

// Where a match from `start` can end, as a bitmask.
static uint64_t _ends(Reference* r, Pattern* pattern, int32_t start) {
  uint64_t ends = UINT64_C(1) << start;
  for (int32_t i = 0; i < pattern->size; i++) {
    Item item = pattern->items[i];
    bool repeats = item.multiplier == '*' || item.multiplier == '+';
    uint64_t next = 0;
    for (int32_t at = 0; at < r->size; at++) {
      bool from_here = (ends >> at & 1) || (repeats && (next >> at & 1));
      if (from_here && item.first <= r->input[at] && r->input[at] <= item.last) {
        next |= UINT64_C(1) << (at + 1);
      }
    }
    ends = item.multiplier == '?' || item.multiplier == '*' ? ends | next : next;
  }
  return ends;
}

static int32_t _reference_hook(Reference* r, int32_t hook_id) {
  return trace_hook(NULL, hook_id, (Span){r->start, r->end});
}

static bool _reference_holds(Reference* r, Line* line) {
  if (!line->lookahead) {
    return true;
  }
  bool holds = line->lookahead_hook ? _reference_hook(r, line->lookahead_hook) != 0
                                    : _ends(r, &line->lookahead_pattern, r->end) != 0;
  return holds == (line->lookahead == '&');
}

static void _reference_end(Reference* r) {
  if (r->scopes[--r->depth]->has_parser) {
    ll_end(NULL, (Span){r->start, r->end});
  }
}

static void _reference_unit(Reference* r, int32_t unit, Scope* callee) {
  if (r->has_failed) {
    return;
  }
  if (unit > 0) {
    if (unit != r->g->ignored) {
      ll_feed(NULL, unit, (Span){r->start, r->end});
    }
  } else if (unit == -HOOK_ID_BEGIN) {
    r->scopes[r->depth++] = callee;
    if (callee->has_parser) {
      ll_begin(NULL, callee->id, (Span){r->start, r->end});
    }
  } else if (unit == -HOOK_ID_END) {
    _reference_end(r);
  } else if (unit == -HOOK_ID_FAIL) {
    r->has_failed = true;
  } else {
    int32_t letter = -unit - HOOK_ID_BUILTIN_COUNT;
    int32_t result = _reference_hook(r, -unit);
    for (int32_t i = 0; i < r->g->effect_size[letter]; i++) {
      if (result >> i & 1) {
        _reference_unit(r, r->g->effects[letter][i], callee);
      }
    }
  }
}

static void _reference_step(Reference* r) {
  Scope* scope = r->scopes[r->depth - 1];
  Line* lines[12];
  uint64_t ends[12];
  uint64_t all = 0;
  Line* chosen = NULL;
  Scope* callee = NULL;
  r->start = r->end;
  bool is_eof = r->start == r->size;
  for (int32_t i = 0; i < scope->line_size; i++) {
    Line* line = &scope->lines[i];
    if (line->kind == '$') {
      chosen = is_eof ? line : chosen;
      ends[i] = 0;
      continue;
    }
    lines[i] = line->kind == '>' ? &_find_scope(r->g, line->call_scope_id)->leader : line;
    ends[i] = _ends(r, &lines[i]->pattern, r->start);
    all |= ends[i];
  }
  bool is_eof_line = chosen;
  if (!chosen) {
    for (int32_t at = r->start; at <= r->size; at++) {
      r->end = all >> at & 1 ? at : r->end;
    }
    for (int32_t i = 0; i < scope->line_size && !chosen; i++) {
      if ((ends[i] >> r->end & 1) && _reference_holds(r, lines[i])) {
        chosen = lines[i];
        callee = scope->lines[i].kind == '>' ? _find_scope(r->g, scope->lines[i].call_scope_id) : NULL;
      }
    }
  }
  r->has_failed = !chosen;
  int32_t depth = r->depth;
  for (int32_t i = 0; chosen && i < chosen->unit_size; i++) {
    _reference_unit(r, chosen->units[i], callee);
  }
  if (r->has_failed) {
    if (!is_eof && r->end == r->start) {
      r->end++;
    }
    int32_t last = r->error_size - 1;
    if (!is_eof && last >= 0 && r->errors[last].kind == 's' && r->errors[last].end == r->start) {
      r->errors[last].end = r->end;
      return;
    }
    r->errors[r->error_size].kind = is_eof ? 'u' : 's';
    r->errors[r->error_size].scope_id = scope->id;
    r->errors[r->error_size].start = r->start;
    r->errors[r->error_size++].end = r->end;
  }
  if (is_eof && (r->has_failed || (is_eof_line && r->depth == depth))) {
    _reference_end(r);
  }
}

static void _reference_run(Grammar* g, const int32_t* input, int32_t size) {
  static Reference r;
  r = (Reference){.g = g, .input = input, .size = size};
  trace_size = 0;
  trace[0] = 0;
  r.scopes[r.depth++] = &g->scopes[0];
  ll_begin(NULL, g->scopes[0].id, (Span){0, 0});
  while (r.depth) {
    _reference_step(&r);
  }
  for (int32_t i = 0; i < r.error_size; i++) {
    _trace("%s %c[%d,%d] ", r.errors[i].kind == 's' ? "skipped" : "unclosed", 'A' + r.errors[i].scope_id - 27,
           r.errors[i].start, r.errors[i].end);
  }
}

static int32_t _random_input(uint32_t* seed, int32_t* input, char* text) {
  const int32_t codepoints[] = {'a', 'b', 'c', 0xe9, 0x4e2d, 'z'};
  int32_t size = (int32_t)_rand(seed, MAX_INPUT_SIZE + 1);
  for (int32_t i = 0; i < size; i++) {
    input[i] = codepoints[_rand(seed, _rand(seed, 4) ? 3 : 6)];
    text += ustr_encode_utf8(text, input[i]);
  }
  *text = 0;
  return size;
}

static void test_random_grammars(void) {
  uint32_t seed = 1;
  static char expected[sizeof(trace)];
  size_t trace_total = 0;
  int32_t clean_size = 0;
  for (int32_t round = 0; round < 500; round++) {
    char src[2048];
    _random_scopes(&seed, src);
    Compiled c = _compile(src);
    for (int32_t i = 0; i < 20; i++) {
      int32_t input[MAX_INPUT_SIZE];
      char text[MAX_INPUT_SIZE * 4 + 1];
      int32_t size = _random_input(&seed, input, text);
      _reference_run(&c.grammar, input, size);
      strcpy(expected, trace);
      trace_run(&c.code, text, NULL);
      if (strcmp(trace, expected) != 0) {
        printf("\n%s\non %s\nexpected %s\nactual   %s\n", src, text, expected, trace);
        exit(1);
      }
      trace_total += trace_size;
      clean_size += size > 5 && !strstr(trace, "skipped") && !strstr(trace, "unclosed");
    }
    _del_compiled(&c);
  }
  printf("(%zu bytes of trace, %d inputs without errors) ", trace_total, clean_size);
  assert(trace_total > 1000000 && clean_size > 80);
}

// --- The same module as C ---

static void _read_all(FILE* f, char* buf, size_t cap) { buf[fread(buf, 1, cap - 1, f)] = 0; }

static int _run_process(const char* const argv[], char* output, size_t cap) {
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
  const char* src = "%ignore x\n%.w=e|.fail\n%.u=f|.end\n"
                    "M! - ; a+ &b a ; a+ b ; [b-c]a* !.v c ; >S ; b x d ; EOF .end\n"
                    "S! bE? .v .begin s ; a .w a ; c .end e ; E .u ; >T ; \"\" &C .end\n"
                    "T  C .begin ; a a ; c .end ; EOF e";
  uint32_t seed = 3;
  Compiled c = _compile(src);
  FILE* out = fopen(BUILD_DIR "/generated_vpa.c", "w");
  assert(out);
  MIR_context_t ctx = MIR_init();
  MIR_module_t module = MIR_new_module(ctx, "m");
  VpaGenInput input = _vpa_input(&c.grammar);
  vpa_gen(ctx, &input);
  MIR_finish_module(ctx);
  codegen_write_c(ctx, module, "#include \"test/vpa_gen_runtime.h\"\n#include <stdlib.h>\n", out);
  MIR_finish(ctx);
  _del_input(&input);
  fprintf(out,
          "static LexCode code = {lex_scan, lex_look, lex_act, lex_eof, trace_hook, %d};\n"
          "static int argc_;\n"
          "static void check(const char* text, const char* expected) {\n"
          "  trace_run(&code, text, argc_ > 1 ? &argc_ : NULL);\n"
          "  if (strcmp(trace, expected) != 0) { printf(\"%%s\\nexpected %%s\\nactual   %%s\\n\", text, expected, "
          "trace); exit(1); }\n"
          "}\n"
          "int main(int argc, char** argv) {\n  (void)argv;\n"
          "  argc_ = argc == 1 ? 1 : 99; // an undeclared effect\n",
          MAIN_SCOPE_ID);
  for (int32_t i = 0; i < 500; i++) {
    int32_t cps[MAX_INPUT_SIZE];
    char text[MAX_INPUT_SIZE * 4 + 1];
    _random_input(&seed, cps, text);
    trace_run(&c.code, text, NULL);
    fprintf(out, "  check(\"%s\", \"%s\");\n", text, trace);
  }
  fprintf(out, "}\n");
  fclose(out);
  _del_compiled(&c);

  static char output[65536];
  const char* bin = BUILD_DIR "/generated_vpa";
  const char* cc[] = {"cc",
                      "-std=c23",
                      "-I.",
                      BUILD_DIR "/generated_vpa.c",
                      "src/lexer.c",
                      "src/darray.c",
                      "src/xmalloc.c",
                      "src/ustr.c",
                      "src/ustr_neon.c",
                      "src/ustr_avx.c",
                      "-o",
                      bin,
                      NULL};
  int exit_code = _run_process(cc, output, sizeof(output));
  exit_code = exit_code ? exit_code : _run_process((const char*[]){bin, NULL}, output, sizeof(output));
  if (exit_code) {
    printf("%s\n", output);
  }
  assert(exit_code == 0);
  assert(_run_process((const char*[]){bin, "undeclared", NULL}, output, sizeof(output)) != 0);
  assert(strstr(output, "returned an undeclared effect"));
}

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

int main(void) {
  printf("test_vpa_gen:\n");
  RUN(test_scopes);
  RUN(test_actions);
  RUN(test_errors);
  RUN(test_lookahead);
  RUN(test_effects);
  RUN(test_random_grammars);
  RUN(test_write_c);
  printf("all ok\n");
  return 0;
}
