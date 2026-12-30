#include "../src/codegen.h"
#include "../vendor/subprocess.h"
#include "cc.h"
#include "vpa_gen_runtime.h"
#include "vpa_grammar.h"

#define MAX_INPUT_SIZE 30
#define MAX_TRIAL_SIZE 500 // per input: trials in trials can take exponential time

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
  c.code.hook = _trace_hook;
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
  _trace_run(&c.code, text, hook_result);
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
          "M[0,0]( a[2,3] b[2,3] )[3,3] "); // ignored, empty, two
  _expect("M! - ; a a ; EOF e .end", "a", "M[0,0]( a[0,1] e[1,1] )[1,1] ");
  _expect("M! - ; a a ; EOF e .fail", "a", "M[0,0]( a[0,1] e[1,1] )[1,1] unclosed M[1,1] ");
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
  // of the scope where the match began, though it has ended
  _expect("M! - ; >S ; EOF .end\nS! ( .begin ; c .end .fail", "(cx",
          "M[0,0]( S[0,1]( )[1,2] )[3,3] skipped S[1,2] skipped M[2,3] ");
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
  // but if every lookahead fails, an empty line gets its turn
  _expect("M! - ; >S ; ab|c c ; b b ; a a ; EOF .end\nS! ( .begin ; a b ; a+b &c c ; \"\" .end", "(aab",
          "M[0,0]( S[0,1]( )[1,1] a[1,2] c[2,4] )[4,4] ");
  const char* hook = "M! - ; a &.v a ; a !.v b ; EOF .end";
  _expect_with(hook, "a", &(int32_t){1}, "M[0,0]( .v[0,1] a[0,1] )[1,1] ");
  _expect_with(hook, "a", &(int32_t){0}, "M[0,0]( .v[0,1] .v[0,1] b[0,1] )[1,1] ");
  // the same action, but another lookahead
  _expect_with("M! - ; a &.v a ; b &.w a ; EOF .end", "ab", &(int32_t){1},
               "M[0,0]( .v[0,1] a[0,1] .w[1,2] a[1,2] )[2,2] ");
  _expect("M! - ; a &b a ; b &c a ; c c ; EOF .end", "abc", "M[0,0]( a[0,1] a[1,2] c[2,3] )[3,3] ");
}

static void test_trials(void) {
  // L and B begin with the same text: L only in front of names and an `=`
  const char* src = "M! - ; >L ; >B ; EOF .end\n"
                    "L! ( &>X .begin s ; b b ; = ; ) .end\n"
                    "B! ( .begin ; b c ; >L ; >B ; ) .end\n"
                    "X  - ; b d ; >N ; = .end\n"
                    "N! { .begin ; = e ; b ; >N ; } .end";
  _expect(src, "(b=b)", "M[0,0]( L[0,1]( s[0,1] b[1,2] b[3,4] )[4,5] )[5,5] ");
  _expect(src, "(b)", "M[0,0]( B[0,1]( c[1,2] )[2,3] )[3,3] ");
  _expect(src, "((b=))", "M[0,0]( B[0,1]( L[1,2]( s[1,2] b[2,3] )[4,5] )[5,6] )[6,6] ");
  _expect(src, "(b", "M[0,0]( B[0,1]( c[1,2] )[2,2] )[2,2] unclosed B[2,2] "); // X doesn't accept the end
  // the `=` in brackets is not the one, at any depth. L has no line for them.
  _expect(src, "({{=}=}b)", "M[0,0]( B[0,1]( c[7,8] )[8,9] )[9,9] skipped B[1,7] ");
  _expect(src, "({{=}=}=)", "M[0,0]( L[0,1]( s[0,1] )[8,9] )[9,9] skipped L[1,3] skipped L[4,5] skipped L[6,7] ");
  _expect(src, "({{=)", "M[0,0]( B[0,1]( )[4,5] )[5,5] skipped B[1,4] ");

  // yes, by each kind of end
  _expect("M! - ; a &>X a ; b b ; EOF .end\nX  - ; b ; EOF .end", "abb", "M[0,0]( a[0,1] b[1,2] b[2,3] )[3,3] ");
  _expect("M! - ; a &>X a ; b b ; EOF .end\nX  - ; c ; \"\" .end", "ab", "M[0,0]( a[0,1] b[1,2] )[2,2] ");
  // no: .fail, also in a scope of its own
  _expect("M! - ; a !>X a ; b b ; EOF .end\nX  - ; b .fail ; \"\" .end", "ab", "M[0,0]( a[0,1] b[1,2] )[2,2] ");
  _expect("M! - ; a !>X a ; b b ; EOF .end\nX  - ; >S ; \"\" .end\nS! b .begin ; EOF .fail ; c .end", "ab",
          "M[0,0]( a[0,1] b[1,2] )[2,2] ");
  // the action ends with the scope it began in: no second .end, .fail or hook
  _expect("M! - ; >S ; a a ; EOF .end\nS! ( .begin ; b &>X b ; c c ; ) .end\nX  - ; c .end .end .v .fail", "(bc)a",
          "M[0,0]( S[0,1]( b[1,2] c[2,3] )[3,4] a[4,5] )[5,5] ");
  _expect("M! - ; a &>X a ; b b ; c c ; EOF .end\nX  - ; >S ; c .fail\nS! b .begin ; c .end .end .fail", "abc",
          "M[0,0]( a[0,1] b[1,2] c[2,3] )[3,3] ");
  // a trial in a trial. The match is still the outer one.
  _expect("M! - ; a+ &>X a ; b b ; c c ; EOF .end\nX  - ; b &>Y .end\nY  - ; c .end", "aabc",
          "M[0,0]( a[0,2] b[2,3] c[3,4] )[4,4] ");
  _expect("M! - ; a &>X a ; b b ; EOF .end\nX  - ; b &>X ; b .end", "abbb",
          "M[0,0]( a[0,1] b[1,2] b[2,3] b[3,4] )[4,4] ");
  // the same action, but another trial
  _expect("M! - ; a &>X a ; b &>Y a ; c c ; EOF .end\nX  - ; b .end\nY  - ; c .end", "abc",
          "M[0,0]( a[0,1] a[1,2] c[2,3] )[3,3] ");
  // hooks of the trial get their own match, and an empty line can start one
  _expect_with("M! - ; aa &>X a ; b b ; c c ; EOF .end\nX  - ; b &.v ; c .w .end", "aabc", &(int32_t){1},
               "M[0,0]( .v[2,3] .w[3,4] a[0,2] b[2,3] c[3,4] )[4,4] ");
  _expect("M! - ; >S ; a a ; EOF .end\nS! ( .begin ; b b ; \"\" &>X .end\nX  - ; a .end", "(ba",
          "M[0,0]( S[0,1]( b[1,2] )[2,2] a[2,3] )[3,3] ");
}

// Nothing runs behind the end of `main`.
static void test_end_of_main(void) {
  _expect("M! - ; a a ; EOF .end a .v .end", "a", "M[0,0]( a[0,1] )[1,1] ");
  _expect("M! - ; >S ; EOF .end\nS! ( .begin ; ) .end .end a", "()a", "M[0,0]( S[0,1]( )[1,2] )[1,2] ");
}

static uint32_t _count_hook(void* data, int32_t hook_id, Span span) {
  (void)hook_id;
  _trace("%d[%d,%d] ", (int)++*(int32_t*)data, span.start, span.end);
  return 1;
}

static int32_t _save_count(void* data) { return *(int32_t*)data; }

static void _load_count(void* data, int32_t state) { *(int32_t*)data = state; }

// Each trial begins with the state around it, and leaves it as it was.
static void test_hook_state(void) {
  Compiled c =
      _compile("M! - ; a &>X .v ; a .v ; b .v ; c ; EOF .end\nX  - ; b &>Y .v ; b .v ; c .end\nY  - ; b .v .end");
  c.code.hook = _count_hook;
  int32_t count = 0;
  Tree* tree = tree_new();
  char* text = ustr_new(6, "abbcab");
  trace_size = 0;
  lex_run(&c.code, NULL, tree, text, NULL, (LexUser){&count, _save_count, _load_count});
  const char* expected = "M[0,0]( 1[2,3] 1[1,2] 2[2,3] 1[0,1] 2[1,2] 3[2,3] 4[5,6] 4[4,5] 5[5,6] )[6,6] ";
  if (strcmp(trace, expected) != 0) {
    printf("\nexpected %s\nactual   %s\n", expected, trace);
    exit(1);
  }
  tree_del(tree);
  ustr_del(text);
  _del_compiled(&c);
}

static void test_effects(void) {
  const char* src = "%.w=c|.end|.fail\nM! - ; >S ; a a ; EOF .end\nS! ( .begin ; a .w d ; b .v b ; ) .end";
  _expect_with(src, "(a)", &(int32_t){0}, "M[0,0]( S[0,1]( .w[1,2] d[1,2] )[2,3] )[3,3] ");
  _expect_with(src, "(a)", &(int32_t){1}, "M[0,0]( S[0,1]( .w[1,2] c[1,2] d[1,2] )[2,3] )[3,3] ");
  _expect_with(src, "(aa", &(int32_t){3}, "M[0,0]( S[0,1]( .w[1,2] c[1,2] )[1,2] d[1,2] a[2,3] )[3,3] ");
  _expect_with(src, "(a)", &(int32_t){4}, "M[0,0]( S[0,1]( .w[1,2] )[2,3] )[3,3] skipped S[1,2] ");
  _expect_with(src, "(b)", &(int32_t){99}, "M[0,0]( S[0,1]( .v[1,2] b[1,2] )[2,3] )[3,3] "); // no %effect: ignored
  _expect_with("%.w=.begin|c|d\nM! - ; >S ; EOF .end\nS! ( .w ; ) .end", "()", &(int32_t){5},
               "M[0,0]( .w[0,1] S[0,1]( d[0,1] )[1,2] )[2,2] ");
}

// --- Random grammars against a reference lexer ---

typedef struct {
  Grammar* g;
  const int32_t* input;
  int32_t size;
  Scope* scopes[MAX_INPUT_SIZE + 2];
  int32_t depth;
  int32_t start;
  int32_t end;
  bool has_failed;
  bool is_trial;
  int32_t* trial_sizes; // by answer
  struct {
    char kind;
    int32_t scope_id;
    int32_t piece; // which begin of a scope with a parser
    int32_t start;
    int32_t end;
  } errors[MAX_INPUT_SIZE * 2];
  int32_t error_size;
  int32_t pieces[MAX_INPUT_SIZE + 2]; // open ones
  int32_t piece_size;
  int32_t piece_count;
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
  return (int32_t)_trace_hook(NULL, hook_id, (Span){r->start, r->end});
}

static void _reference_step(Reference* r);

static int32_t _sum(const int32_t* sizes) { return sizes[0] + sizes[1]; }

static bool _reference_try(const Reference* r, int32_t scope_id) {
  if (_sum(r->trial_sizes) > MAX_TRIAL_SIZE) {
    return false; // not compared
  }
  Reference trial = *r;
  trial.is_trial = true;
  trial.scopes[0] = _find_scope(r->g, scope_id);
  trial.depth = 1;
  do {
    _reference_step(&trial);
  } while (trial.depth && !trial.has_failed);
  r->trial_sizes[!trial.has_failed]++;
  return !trial.has_failed;
}

static bool _reference_holds(Reference* r, Line* line) {
  if (!line->lookahead) {
    return true;
  }
  bool holds = line->lookahead_scope_id ? _reference_try(r, line->lookahead_scope_id)
               : line->lookahead_hook   ? _reference_hook(r, line->lookahead_hook) != 0
                                        : _ends(r, &line->lookahead_pattern, r->end) != 0;
  return holds == (line->lookahead == '&');
}

static void _reference_end(Reference* r) {
  if (r->scopes[--r->depth]->has_parser && !r->is_trial) {
    r->piece_size--;
    ll_end(NULL, (Span){r->start, r->end});
  }
}

static void _reference_unit(Reference* r, int32_t unit, Scope* callee) {
  if (r->has_failed || !r->depth) {
    return;
  }
  if (unit > 0) {
    if (unit != r->g->ignored && !r->is_trial) {
      ll_feed(NULL, unit, (Span){r->start, r->end});
    }
  } else if (unit == -HOOK_ID_BEGIN) {
    r->scopes[r->depth++] = callee;
    if (callee->has_parser && !r->is_trial) {
      r->pieces[r->piece_size++] = ++r->piece_count;
      ll_begin(NULL, callee->id, (Span){r->start, r->end});
    }
  } else if (unit == -HOOK_ID_END) {
    _reference_end(r);
  } else if (unit == -HOOK_ID_FAIL) {
    r->has_failed = true;
  } else {
    int32_t letter = -unit - HOOK_ID_FIRST_USER;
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
  if (!chosen) {
    for (int32_t at = r->start; at <= r->size; at++) {
      r->end = all >> at & 1 ? at : r->end;
    }
    for (;;) {
      for (int32_t i = 0; i < scope->line_size && !chosen; i++) {
        if ((ends[i] >> r->end & 1) && _reference_holds(r, lines[i])) {
          chosen = lines[i];
          callee = scope->lines[i].kind == '>' ? _find_scope(r->g, scope->lines[i].call_scope_id) : NULL;
        }
      }
      if (chosen || r->end == r->start || !(all >> r->start & 1)) {
        break;
      }
      r->end = r->start; // the empty lines get their turn
    }
  }
  r->has_failed = !chosen;
  for (int32_t i = 0; chosen && i < chosen->unit_size; i++) {
    _reference_unit(r, chosen->units[i], callee);
  }
  if (r->has_failed && r->is_trial) {
    return;
  }
  if (r->has_failed) {
    if (!is_eof && r->end == r->start) {
      r->end++;
    }
    int32_t last = r->error_size - 1;
    int32_t piece = r->pieces[r->piece_size - 1];
    if (!is_eof && last >= 0 && r->errors[last].kind == 's' && r->errors[last].end == r->start &&
        r->errors[last].piece == piece && r->errors[last].scope_id == scope->id) {
      r->errors[last].end = r->end;
      return;
    }
    r->errors[r->error_size].kind = is_eof ? 'u' : 's';
    r->errors[r->error_size].scope_id = scope->id;
    r->errors[r->error_size].piece = piece;
    r->errors[r->error_size].start = r->start;
    r->errors[r->error_size++].end = r->end;
  }
  if (is_eof && r->has_failed) {
    _reference_end(r);
  }
}

static void _reference_run(Grammar* g, const int32_t* input, int32_t size, int32_t* trial_sizes) {
  static Reference r;
  r = (Reference){.g = g, .input = input, .size = size, .trial_sizes = trial_sizes};
  trace_size = 0;
  trace[0] = 0;
  r.scopes[r.depth++] = &g->scopes[0];
  r.piece_size = 1;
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
  int32_t all_trial_sizes[2] = {0};
  int32_t skipped_size = 0;
  for (int32_t round = 0; round < 1200; round++) {
    char src[2048];
    _random_scopes(&seed, src);
    Compiled c = _compile(src);
    for (int32_t i = 0; i < 20; i++) {
      int32_t input[MAX_INPUT_SIZE];
      char text[MAX_INPUT_SIZE * 4 + 1];
      int32_t size = _random_input(&seed, input, text);
      int32_t trial_sizes[2] = {0};
      _reference_run(&c.grammar, input, size, trial_sizes);
      if (_sum(trial_sizes) > MAX_TRIAL_SIZE) {
        skipped_size++;
        continue;
      }
      all_trial_sizes[0] += trial_sizes[0];
      all_trial_sizes[1] += trial_sizes[1];
      strcpy(expected, trace);
      _trace_run(&c.code, text, NULL);
      if (strcmp(trace, expected) != 0) {
        printf("\n%s\non %s\nexpected %s\nactual   %s\n", src, text, expected, trace);
        exit(1);
      }
      trace_total += trace_size;
      clean_size += size > 5 && !strstr(trace, "skipped") && !strstr(trace, "unclosed");
    }
    _del_compiled(&c);
  }
  printf("(%zu bytes of trace, %d inputs without errors, trials: %d yes, %d no, %d inputs skipped) ", trace_total,
         clean_size, all_trial_sizes[1], all_trial_sizes[0], skipped_size);
  assert(trace_total > 1000000 && clean_size > 80 && all_trial_sizes[1] > 5000 && all_trial_sizes[0] > 5000);
}

// --- The same module as C ---

static void _read_all(FILE* f, char* buf, size_t cap) { buf[fread(buf, 1, cap - 1, f)] = 0; }

static int _run_process(const char* const argv[], char* output, size_t cap) {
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

static void test_write_c(void) {
  const char* src = "%ignore x\n%.w=e|.fail\n%.u=f|.end\n"
                    "M! - ; a+ &b a ; a+ b ; [b-c]a* !.v c ; >S ; b x d ; EOF .end a\n"
                    "S! bE? .v .begin s ; a .w a ; c .end e ; E .u ; >T ; \"\" &C .end\n"
                    "T  C &>X .begin ; a a ; c .end ; EOF e .end\n"
                    "X  - ; [a-c]+ .v ; >S ; z .end .end ; C .end";
  uint32_t seed = 3;
  Compiled c = _compile(src);
  FILE* out = fopen(BUILD_DIR "/generated_vpa.c", "w");
  assert(out);
  MIR_context_t ctx = MIR_init();
  MIR_module_t module = MIR_new_module(ctx, "m");
  VpaGenInput input = _vpa_input(&c.grammar);
  vpa_gen(ctx, &input);
  MIR_finish_module(ctx);
  fputs("#include \"test/vpa_gen_runtime.h\"\n#include <stdlib.h>\n", out);
  codegen_write_c(ctx, module, out);
  MIR_finish(ctx);
  _del_input(&input);
  fprintf(out,
          "static LexCode code = {lex_scan, lex_look, lex_act, lex_eof, _trace_hook, %d};\n"
          "static int argc_;\n"
          "static void check(const char* text, const char* expected) {\n"
          "  _trace_run(&code, text, argc_ > 1 ? &argc_ : NULL);\n"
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
    _trace_run(&c.code, text, NULL);
    fprintf(out, "  check(\"%s\", \"%s\");\n", text, trace);
  }
  fprintf(out, "}\n");
  fclose(out);
  _del_compiled(&c);

  static char output[65536];
  const char* bin = BUILD_DIR "/generated_vpa";
  const char* cc[] = {_cc(),
                      "-std=c23",
                      "-I.",
                      BUILD_DIR "/generated_vpa.c",
                      "src/lexer.c",
                      "src/tree.c",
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
  RUN(test_trials);
  RUN(test_end_of_main);
  RUN(test_hook_state);
  RUN(test_effects);
  RUN(test_random_grammars);
  RUN(test_write_c);
  printf("all ok\n");
  return 0;
}
