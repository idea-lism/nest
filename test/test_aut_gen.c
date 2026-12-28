#include "../src/aut_gen.h"
#include "../src/codegen.h"
#include "../src/darray.h"
#include "../src/re_ir.h"
#include "../vendor/subprocess.h"
#include "aut_gen_runtime.h"
#include "cc.h"

#include <assert.h>
#include <mir-gen.h>
#include <stdio.h>

#define MAX_NODE_SIZE 64
#define MAX_ACTION_SIZE 6
#define INPUT_SIZE 10
#define INPUTS_PER_LEXER 30

// --- Random lexers ---

typedef enum { RANGE, SEQ, OR, MAYBE, STAR, PLUS } NodeKind;

typedef struct {
  NodeKind kind;
  int32_t a; // node, or first codepoint of the range
  int32_t b; // node, or last codepoint
} Node;

typedef struct {
  Node nodes[MAX_NODE_SIZE];
  int32_t node_size;
  int32_t action_size;                     // action ids are 1..action_size
  int32_t regexps[MAX_ACTION_SIZE + 1];    // nodes by action id
  int32_t action_ids[MAX_ACTION_SIZE + 1]; // what the scanner calls them
  bool is_conditional[MAX_ACTION_SIZE + 1];
} Lexer;

static uint32_t _rand(uint32_t* seed, uint32_t n) {
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed % n;
}

// Neighbours, and the ends of what a codepoint can be
static const int32_t CODEPOINTS[] = {0, 'a', 'b', 'c', 'd', 0xe9, 0x4e00, 0x10ffff};
#define CODEPOINT_SIZE 8

static int32_t _random_node(Lexer* l, uint32_t* seed, int32_t depth) {
  Node node = {.kind = depth ? (NodeKind)_rand(seed, 6) : RANGE};
  if (node.kind == RANGE) {
    uint32_t first = _rand(seed, CODEPOINT_SIZE);
    node.a = CODEPOINTS[first];
    node.b = CODEPOINTS[first + (_rand(seed, 3) ? 0 : _rand(seed, CODEPOINT_SIZE - first))];
  } else {
    node.a = _random_node(l, seed, depth - 1);
    node.b = node.kind == SEQ || node.kind == OR ? _random_node(l, seed, depth - 1) : 0;
  }
  assert(l->node_size < MAX_NODE_SIZE);
  l->nodes[l->node_size] = node;
  return l->node_size++;
}

static Lexer _random_lexer(uint32_t* seed) {
  Lexer l = {.action_size = 1 + (int32_t)_rand(seed, MAX_ACTION_SIZE)};
  for (int32_t action_id = 1; action_id <= l.action_size; action_id++) {
    l.regexps[action_id] = _random_node(&l, seed, (int32_t)_rand(seed, 4));
    l.is_conditional[action_id] = _rand(seed, 3) == 0;
    l.action_ids[action_id] = 1 + (int32_t)_rand(seed, 20); // in any order, and shared with other lexers
  }
  return l;
}

static ReIr _emit(ReIr ir, ReIrKind kind, int32_t start, int32_t end) { return re_ir_emit(ir, kind, start, end, 0, 0); }

static ReIr _lower(ReIr ir, Lexer* l, int32_t at) {
  Node node = l->nodes[at];
  if (node.kind == RANGE) {
    ir = _emit(ir, RE_IR_RANGE_BEGIN, 0, 0);
    ir = _emit(ir, RE_IR_APPEND_CH, node.a, node.b);
    return _emit(ir, RE_IR_RANGE_END, 0, 0);
  }
  if (node.kind == SEQ) {
    return _lower(_lower(ir, l, node.a), l, node.b);
  }
  ir = _emit(ir, RE_IR_LPAREN, 0, 0);
  ir = _lower(ir, l, node.a);
  if (node.kind == STAR || node.kind == PLUS) {
    ir = _emit(ir, RE_IR_LOOP_BACK, 0, 0);
  }
  if (node.kind != PLUS) {
    ir = _emit(ir, RE_IR_FORK, 0, 0);
  }
  if (node.kind == OR) {
    ir = _lower(ir, l, node.b);
  }
  return _emit(ir, RE_IR_RPAREN, 0, 0);
}

static Aut* _aut(Lexer* l) {
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_lparen(re);
  for (int32_t action_id = 1; action_id <= l->action_size; action_id++) {
    if (action_id > 1) {
      re_fork(re);
    }
    ReIr ir = _lower(re_ir_new(), l, l->regexps[action_id]);
    re_ir_exec(re, ir, NULL);
    re_ir_free(ir);
    re_action(re, action_id);
    if (l->is_conditional[action_id]) {
      aut_conditional(aut, action_id);
    }
  }
  re_rparen(re);
  aut_optimize(aut);
  re_del(re);
  return aut;
}

// One function for all, like the scopes of a grammar.
static MIR_item_t _gen(MIR_context_t ctx, Lexer* lexers, size_t size) {
  AutInput* inputs = darray_new(sizeof(AutInput), size);
  for (size_t i = 0; i < size; i++) {
    inputs[i] = (AutInput){_aut(&lexers[i]), lexers[i].action_ids};
  }
  MIR_item_t scan = aut_gen(ctx, inputs, size, "scan");
  for (size_t i = 0; i < size; i++) {
    aut_del(inputs[i].aut);
  }
  darray_del(inputs);
  return scan;
}

// --- Reference: straight from the regexps, a set of positions is a bitmask ---

static uint32_t _ends(Lexer* l, int32_t at, const int32_t* input, uint32_t starts) {
  Node node = l->nodes[at];
  uint32_t ends = 0;
  switch (node.kind) {
  case RANGE:
    for (int32_t i = 0; i < INPUT_SIZE; i++) {
      ends |= (uint32_t)((starts >> i & 1) && node.a <= input[i] && input[i] <= node.b) << (i + 1);
    }
    return ends;
  case SEQ:
    return _ends(l, node.b, input, _ends(l, node.a, input, starts));
  case OR:
    return _ends(l, node.a, input, starts) | _ends(l, node.b, input, starts);
  case MAYBE:
    return starts | _ends(l, node.a, input, starts);
  case STAR:
  case PLUS:
    for (uint32_t next = starts; next;) {
      next = _ends(l, node.a, input, next) & ~ends;
      ends |= next;
    }
    return node.kind == STAR ? starts | ends : ends;
  }
  return 0;
}

static int32_t _choose(Lexer* l, const uint32_t* ends, int32_t end) {
  for (int32_t action_id = 1; action_id <= l->action_size; action_id++) {
    if ((ends[action_id] >> end & 1) && (!l->is_conditional[action_id] || rt_holds(end, l->action_ids[action_id]))) {
      return l->action_ids[action_id];
    }
  }
  return 0;
}

// The longest match, then the smallest action whose lookahead holds. If there is none, the same for the empty match.
static int32_t _expected(Lexer* l, const int32_t* input, int32_t start, int32_t* end) {
  uint32_t ends[MAX_ACTION_SIZE + 1];
  uint32_t all = 0;
  for (int32_t action_id = 1; action_id <= l->action_size; action_id++) {
    ends[action_id] = _ends(l, l->regexps[action_id], input, 1u << start);
    all |= ends[action_id];
  }
  *end = start;
  for (int32_t i = start; i <= INPUT_SIZE; i++) {
    *end = all >> i & 1 ? i : *end;
  }
  int32_t action_id = _choose(l, ends, *end);
  if (!action_id && (all >> start & 1)) {
    *end = start;
    action_id = _choose(l, ends, start);
  }
  return action_id;
}

static void _random_input(uint32_t* seed, int32_t* input) {
  for (int32_t i = 0; i < INPUT_SIZE; i++) {
    input[i] = CODEPOINTS[_rand(seed, 3) ? 1 + _rand(seed, 3) : _rand(seed, CODEPOINT_SIZE)];
  }
}

// --- Tests ---

static void _link(MIR_context_t ctx, MIR_module_t module) {
  MIR_load_module(ctx, module);
  MIR_load_external(ctx, "lex_next", (void*)lex_next);
  MIR_load_external(ctx, "lex_accept", (void*)lex_accept);
  MIR_load_external(ctx, "lex_holds", (void*)lex_holds);
  MIR_load_external(ctx, "lex_retreat", (void*)lex_retreat);
  MIR_link(ctx, MIR_set_gen_interface, NULL);
}

static void test_random_lexers(void) {
  enum { LEXER_SIZE = 3 };
  uint32_t seed = 1;
  int32_t matches = 0;
  int32_t rejected = 0; // by every lookahead
  int32_t retreats = 0;
  for (int32_t round = 0; round < 1000; round++) {
    Lexer lexers[LEXER_SIZE];
    for (int32_t i = 0; i < LEXER_SIZE; i++) {
      lexers[i] = _random_lexer(&seed);
    }
    MIR_context_t ctx = MIR_init();
    MIR_gen_init(ctx);
    MIR_module_t module = MIR_new_module(ctx, "m");
    MIR_item_t scan = _gen(ctx, lexers, LEXER_SIZE);
    MIR_finish_module(ctx);
    _link(ctx, module);
    for (int32_t i = 0; i < LEXER_SIZE * INPUTS_PER_LEXER; i++) {
      int32_t at = i % LEXER_SIZE;
      int32_t input[INPUT_SIZE];
      _random_input(&seed, input);
      for (int32_t start = 0; start <= INPUT_SIZE; start++) {
        int32_t end;
        int32_t expected = _expected(&lexers[at], input, start, &end);
        RtLexer rt = {.input = input, .size = INPUT_SIZE, .at = start, .start = start, .end = start};
        int64_t actual = ((int64_t (*)(int64_t, int64_t))scan->addr)((int64_t)&rt, at);
        assert(actual == expected && rt.end == end);
        matches += expected && end > start;
        rejected += !expected && end > start;
        retreats += expected && end == start && rt.at > start + 1;
      }
    }
    MIR_gen_finish(ctx);
    MIR_finish(ctx);
  }
  printf("(%d matches, %d rejected, %d retreats) ", matches, rejected, retreats);
  assert(matches > 100000 && rejected > 1000 && retreats > 1000);
}

// How many codepoints the scanner of two literals reads.
static int32_t _reads(const char* x, const char* y, const int32_t* input, int32_t size) {
  MIR_context_t ctx = MIR_init();
  MIR_gen_init(ctx);
  MIR_module_t module = MIR_new_module(ctx, "m");
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_lparen(re);
  for (; *x; x++) {
    re_append_ch(re, *x);
  }
  re_action(re, 1);
  re_fork(re);
  for (; *y; y++) {
    re_append_ch(re, *y);
  }
  re_action(re, 2);
  re_rparen(re);
  aut_optimize(aut);
  MIR_item_t scan = aut_gen(ctx, &(AutInput){.aut = aut}, 1, "scan");
  MIR_finish_module(ctx);
  re_del(re);
  aut_del(aut);
  _link(ctx, module);
  RtLexer rt = {.input = input, .size = size};
  ((int64_t (*)(int64_t, int64_t))scan->addr)((int64_t)&rt, 0);
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  return rt.reads;
}

// Input is not read before it's needed: it may come from a terminal.
static void test_no_extra_reads(void) {
  const int32_t input[] = {'a', 'b', 'c'};
  assert(_reads("ab", "c", input, 3) == 2);
  assert(_reads("ab", "c", input, 1) == 2); // the end of input
  assert(_reads("a", "bc", input, 3) == 1);
  assert(_reads("bc", "a", input, 3) == 1);
}

static void _read_all(FILE* f, char* buf, size_t cap) { buf[fread(buf, 1, cap - 1, f)] = 0; }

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
  if (exit_code) {
    fprintf(stderr, "%s", output);
  }
  return exit_code;
}

static void test_write_c(void) {
  enum { LEXER_SIZE = 50 };
  static Lexer lexers[LEXER_SIZE];
  uint32_t seed = 5;
  MIR_context_t ctx = MIR_init();
  MIR_module_t module = MIR_new_module(ctx, "m");
  for (int32_t i = 0; i < LEXER_SIZE; i++) {
    lexers[i] = _random_lexer(&seed);
  }
  _gen(ctx, lexers, LEXER_SIZE);
  MIR_new_export(ctx, "scan");
  MIR_finish_module(ctx);
  FILE* out = fopen(BUILD_DIR "/generated_aut.c", "w");
  assert(out);
  fputs("#include \"test/aut_gen_runtime.h\"\n#include <stdlib.h>\n", out);
  codegen_write_c(ctx, module, out);
  MIR_finish(ctx);

  fputs("static int32_t input[10];\n"
        "static void check(int32_t lexer, int32_t start, int32_t action_id, int32_t end) {\n"
        "  RtLexer rt = {.input = input, .size = 10, .at = start, .start = start, .end = start};\n"
        "  if (scan((int64_t)&rt, lexer) != action_id || rt.end != end) { puts(\"mismatch\"); exit(1); }\n"
        "}\n"
        "int main(void) {\n",
        out);
  for (int32_t i = 0; i < LEXER_SIZE * INPUTS_PER_LEXER; i++) {
    int32_t input[INPUT_SIZE];
    _random_input(&seed, input);
    for (int32_t j = 0; j < INPUT_SIZE; j++) {
      fprintf(out, "input[%d] = %d; ", j, input[j]);
    }
    int32_t end;
    int32_t start = (int32_t)_rand(&seed, INPUT_SIZE);
    int32_t action_id = _expected(&lexers[i % LEXER_SIZE], input, start, &end);
    fprintf(out, "check(%d, %d, %d, %d);\n", i % LEXER_SIZE, start, action_id, end);
  }
  fputs("}\n", out);
  fclose(out);

  static char output[65536];
  const char* bin = BUILD_DIR "/generated_aut";
  const char* cc[] = {_cc(), "-std=c23", "-I.", BUILD_DIR "/generated_aut.c", "-o", bin, NULL};
  assert(_run(cc, output, sizeof(output)) == 0);
  assert(_run((const char*[]){bin, NULL}, output, sizeof(output)) == 0);
}

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

int main(void) {
  printf("test_aut_gen:\n");
  RUN(test_random_lexers);
  RUN(test_no_extra_reads);
  RUN(test_write_c);
  printf("all ok\n");
  return 0;
}
