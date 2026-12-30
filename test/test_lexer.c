// Text -> lexer -> parser -> tree, against the same parser fed by hand.
#include "../src/ustr.h"
#include "ll_decode.h"
#include "vpa_grammar.h"

#define LL "M!=P*;P=ab?[c|S];S!=I*;I=[b|S]"
#define VPA "M! - ; a a ; b b ; c c ; z+ ; >S ; EOF .end\nS! ( .begin ; b b ; z+ ; >S ; ) .end"

// Random terms, balanced but often wrong for the parser. `z` is not a token.
static void _random_terms(uint32_t* seed, char* text, int32_t size) {
  int32_t depth = 0;
  for (int32_t i = 0; i < size; i++) {
    char c = depth ? "bbb(()))z"[_rand(seed, 9)] : "aaabcc((z"[_rand(seed, 9)];
    depth += (c == '(') - (c == ')');
    *text++ = c;
  }
  while (depth--) {
    *text++ = ')';
  }
  *text = 0;
}

static void _feed_by_hand(LlParser* p, const char* text) {
  ll_begin(p, MAIN_SCOPE_ID, (Span){0, 0});
  int32_t at = 0;
  for (; text[at]; at++) {
    Span span = {at, at + 1};
    if (text[at] == '(') {
      ll_begin(p, 27 + 'S' - 'A', span);
    } else if (text[at] == ')') {
      ll_end(p, span);
    } else if (text[at] != 'z') {
      ll_feed(p, text[at] - 'a' + 1, span);
    }
  }
  ll_end(p, (Span){at, at});
}

static void test_trees(void) {
  Compiled c;
  assert(_compile(LL, &c));
  Grammar g = _read_grammar(VPA);
  VpaGenInput input = _vpa_input(&g);
  MIR_context_t ctx = MIR_init();
  LexCode code = _jit(ctx, &input);
  uint32_t seed = 1;
  int32_t clean_size = 0;
  int32_t error_size = 0;
  for (int32_t i = 0; i < 5000; i++) {
    char text[64];
    _random_terms(&seed, text, (int32_t)_rand(&seed, 30));
    Run expected = _start(&c.code);
    _feed_by_hand(expected.parser, text);
    _finish(&expected);
    Tree* tree = tree_new();
    char* s = ustr_new(strlen(text), text);
    uint32_t version = lex_run(&code, &c.code, tree, s, NULL, (LexUser){0});
    ustr_del(s);

    static Decoder expected_tree;
    static Decoder actual_tree;
    _decode_version(&expected_tree, c.rules, expected.tree, expected.tree->root);
    _decode_version(&actual_tree, c.rules, tree, version);
    assert(strcmp(expected_tree.text.text, actual_tree.text.text) == 0);
    TreeErrors errors = tree_errors(tree, version);
    size_t size = darray_size(expected.errors);
    assert(darray_size(errors) == size);
    assert(size == 0 || memcmp(errors, expected.errors, size * sizeof(TreeError)) == 0);
    darray_del(errors);
    tree_del(tree);
    clean_size += size == 0 && strlen(text) > 5;
    error_size += (int32_t)size;
    _stop(&expected);
  }
  printf("(%d texts without errors, %d errors) ", clean_size, error_size);
  assert(clean_size > 50 && error_size > 1000);
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  _del_input(&input);
  _del_compiled(&c);
}

// One error for an unclosed scope. It has failed if something is missing in it.
static void test_unclosed(void) {
  static const struct {
    const char* text;
    const char* errors;
    bool has_failed; // S
  } cases[] = {
      {"(bb)", "", false},
      {"(bb", "unclosed S 3 ", false},
      {"(b", "unclosed S 2 ", true},
      {"(b)", "rejected S 2 ", true},
      {"(ba", "rejected S 2 unclosed S 3 ", true}, // two mistakes
  };
  Compiled c;
  assert(_compile("M!=S;S!=bb", &c));
  Grammar g = _read_grammar("M! - ; >S ; EOF .end\nS! ( .begin ; a a ; b b ; ) .end");
  VpaGenInput input = _vpa_input(&g);
  MIR_context_t ctx = MIR_init();
  LexCode code = _jit(ctx, &input);
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    Tree* tree = tree_new();
    char* s = ustr_new(strlen(cases[i].text), cases[i].text);
    uint32_t version = lex_run(&code, &c.code, tree, s, NULL, (LexUser){0});
    ustr_del(s);
    char actual[100] = "";
    TreeErrors errors = tree_errors(tree, version);
    for (size_t j = 0; j < darray_size(errors); j++) {
      sprintf(actual + strlen(actual), "%s %c %d ", errors[j].kind == TREE_UNCLOSED ? "unclosed" : "rejected",
              'A' + errors[j].scope_id - 27, errors[j].span.start);
    }
    assert(strcmp(actual, cases[i].errors) == 0);
    TreeChild main_scope = tree_main(tree, version);
    TreePiece piece = tree_piece(tree, main_scope.piece_at);
    TreeChildren children = tree_children(tree, &piece, main_scope.start);
    assert((tree->bytes.data[children.child.piece_at] & 1) == cases[i].has_failed);
    darray_del(errors);
    tree_del(tree);
  }
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  _del_input(&input);
  _del_compiled(&c);
}

// --- Edits: the same tree and errors as a full parse of the new text ---

#define MAX_TEXT_CP 60
#define EDIT_LL "M!=I*;I=[a|b|c|d|e|f|s|S|T|A|B];S!=J*;J=[a|b|e|s|S|T];T!=K+<c>;K=[a|b|s|S];A!=I*;B!=I*"
#define VERSION_SIZE 12

typedef struct {
  const char* text;
  int32_t state;
} HookUser;

static bool has_state = true; // of the hooks

// Depends on the matched text and the state, not on the position. `w` and `u` change the state.
static uint32_t _edit_hook(void* data, int32_t hook_id, Span span) {
  HookUser* user = data;
  int32_t sum = hook_id + user->state;
  for (int32_t i = span.start; i < span.end; i++) {
    sum += ustr_cp_at(user->text, i);
  }
  int32_t letter = hook_id - HOOK_ID_FIRST_USER + 'a';
  if (has_state && (letter == 'w' || letter == 'u')) {
    user->state = (user->state * 3 + sum) % 5;
  }
  return (uint32_t)sum % 4;
}

static int32_t _save_user(void* data) { return ((HookUser*)data)->state; }

static void _load_user(void* data, int32_t state) { ((HookUser*)data)->state = state; }

typedef struct {
  int32_t cps[MAX_TEXT_CP];
  int32_t size;
  uint32_t version;
} Version;

// `b` and `c` open and close S, which can also end with more tokens, or after a long look ahead. T has no parser.
#define NESTED                                                                                                         \
  "%.w=e|.fail\n%.u=.end|f\n"                                                                                          \
  "M! - ; a+ a ; z .w a ; >S ; >T ; EOF .end\n"                                                                        \
  "S! b .v .begin s ; a a ; ab+z b ; Ea !c .w b ; z .w ; >S ; >T ; c .end ; ca+z .end e ; cE .u\n"                     \
  "T  C !>X .begin ; a s ; >S ; E .end\n"                                                                              \
  "X  - ; a+ ; >S ; E .end ; z .w"

static void _random_cps(uint32_t* seed, int32_t* cps, int32_t size) {
  const int32_t codepoints[] = {'a', 'b', 'c', 'c', 0xe9, 0x4e2d, 'z'};
  for (int32_t i = 0; i < size; i++) {
    cps[i] = codepoints[_rand(seed, _rand(seed, 4) ? 4 : 7)];
  }
}

static char* _text(Version* v) {
  char buf[MAX_TEXT_CP * 4];
  size_t size = 0;
  for (int32_t i = 0; i < v->size; i++) {
    size += (size_t)ustr_encode_utf8(buf + size, v->cps[i]);
  }
  return ustr_new(size, buf);
}

static uint32_t _run_text(LexCode* code, Compiled* c, Tree* tree, Version* v, const LexEdit* edit) {
  char* s = _text(v);
  HookUser user = {.text = s, .state = edit && has_state ? 3 : 0}; // something left over
  LexUser lex_user = has_state ? (LexUser){&user, _save_user, _load_user} : (LexUser){&user, NULL, NULL};
  uint32_t version = lex_run(code, &c->code, tree, s, edit, lex_user);
  ustr_del(s);
  return version;
}

static void _print_errors(Text* t, Tree* tree, uint32_t version) {
  TreeErrors errors = tree_errors(tree, version);
  for (size_t i = 0; i < darray_size(errors); i++) {
    TreeError e = errors[i];
    _print(t, "error %d %d@%d %d %d %d[%d,%d] ", e.kind, e.scope_id, e.scope_start, e.term_id, e.rule_id, e.expected,
           e.span.start, e.span.end);
  }
  darray_del(errors);
}

// A full parse in a new tree. Returns its bytes.
static uint32_t _check_version(LexCode* code, Compiled* c, Tree* tree, Version* v, const char* src) {
  static Decoder expected;
  static Decoder actual;
  Tree* fresh = tree_new();
  uint32_t fresh_version = _run_text(code, c, fresh, v, NULL);
  _decode_version(&expected, c->rules, fresh, fresh_version);
  _print_errors(&expected.text, fresh, fresh_version);
  _decode_version(&actual, c->rules, tree, v->version);
  _print_errors(&actual.text, tree, v->version);
  if (strcmp(expected.text.text, actual.text.text) != 0) {
    char* s = _text(v);
    printf("\n%s\non %s\nexpected %s\nactual   %s\n", src, s, expected.text.text, actual.text.text);
    exit(1);
  }
  uint32_t size = fresh->bytes.size;
  tree_del(fresh);
  return size;
}

static Version _random_edit(uint32_t* seed, const Version* from, LexEdit* edit) {
  Version v = {0};
  int32_t start = (int32_t)_rand(seed, (uint32_t)from->size + 1);
  int32_t left = from->size - start;
  int32_t removed = (int32_t)_rand(seed, _rand(seed, 6) ? 2 : 8);
  int32_t end = start + (removed < left ? removed : left);
  int32_t inserted = (int32_t)_rand(seed, _rand(seed, 6) ? 3 : 8);
  int32_t room = MAX_TEXT_CP - (from->size - end + start);
  inserted = inserted < room ? inserted : room;
  memcpy(v.cps, from->cps, (size_t)start * sizeof(int32_t));
  _random_cps(seed, v.cps + start, inserted);
  memcpy(v.cps + start + inserted, from->cps + end, (size_t)(from->size - end) * sizeof(int32_t));
  v.size = from->size - end + start + inserted;
  *edit = (LexEdit){from->version, {start, end}, inserted};
  return v;
}

// One edit after the other, `at`: where one codepoint is replaced.
static void _expect_edits(const char* src, const char* text, const int32_t* at, const char* inserted) {
  Compiled c;
  assert(_compile(EDIT_LL, &c));
  Grammar g = _read_grammar(src);
  VpaGenInput input = _vpa_input(&g);
  MIR_context_t ctx = MIR_init();
  LexCode code = _jit(ctx, &input);
  code.hook = _edit_hook;
  Tree* tree = tree_new();
  Version v = {.size = (int32_t)strlen(text)};
  for (int32_t i = 0; i < v.size; i++) {
    v.cps[i] = text[i];
  }
  v.version = _run_text(&code, &c, tree, &v, NULL);
  for (int32_t i = 0; inserted[i]; i++) {
    LexEdit edit = {v.version, {at[i], at[i] + 1}, 1};
    v.cps[at[i]] = inserted[i];
    v.version = _run_text(&code, &c, tree, &v, &edit);
    _check_version(&code, &c, tree, &v, src);
  }
  tree_del(tree);
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  _del_input(&input);
  _del_compiled(&c);
}

// The text of an old scope is the same, but it can't be used again.
static void test_edits_outside(void) {
  // the leader gets longer
  _expect_edits("M! - ; >S ; [a-z] a ; EOF .end\nS! b|bacz .begin ; a a ; c .end", "bacq", (int32_t[]){3}, "z");
  // the parent becomes another scope, where `b` begins another scope
  _expect_edits("M! - ; >A ; >B ; EOF .end\nA! xa .begin ; >S ; c .end\nB! xb .begin ; >T ; c .end\n"
                "S! b .begin ; a a ; c .end\nT! b .begin ; a b ; c .end",
                "xabacc", (int32_t[]){1}, "b");
  // the inner scope has read past the end of the outer one, also when it was reused in between
  const char* nested = "M! - ; >A ; [a-z] a ; EOF .end\nA! x .begin ; [a-b] a ; >S ; e .end\nS! y .begin ; c|ceaz .end";
  _expect_edits(nested, "xaycea.", (int32_t[]){6}, "z");
  _expect_edits(nested, "xaycea.", (int32_t[]){1, 6}, "bz");
  // the first lookahead has read further than the one that holds
  _expect_edits("M! - ; >S ; [a-z] a ; EOF .end\nS! b .begin ; c &az a .end ; c &a .end", "bca.", (int32_t[]){3}, "z");
  // a trial has read further than the scope that ran it, before it said no
  _expect_edits("M! - ; >S ; [a-z] a ; EOF .end\nS! b .begin ; c &>X a .end ; c .end\nX  - ; [a-b] ; z .end", "bcaba.",
                (int32_t[]){5}, "z");
  // its first step has read further than its last one
  _expect_edits("M! - ; >S ; [a-z] a ; EOF .end\nS! b .begin ; c &>X a .end ; c .end\nX  - ; a|abcz ; b .end", "bcabc.",
                (int32_t[]){5}, "z");
  // what the leader tries is behind the scope
  _expect_edits(
      "M! - ; >S ; >T ; [a-z] a ; EOF .end\nS! b &>X .begin ; c .end\nT! b .begin ; c b .end\nX  - ; [a-c] ; z .end",
      "bcaba.", (int32_t[]){5, 5}, "z.");
}

static void test_edits(void) {
  Compiled c;
  assert(_compile(EDIT_LL, &c));
  uint32_t seed = 1;
  uint32_t added[2] = {0}; // bytes, by kind of grammar
  uint32_t full[2] = {0};
  for (int32_t round = 0; round < 1000; round++) {
    char src[2048];
    int32_t is_nested = round % 2;
    has_state = round % 4 < 2;
    _random_scopes(&seed, src);
    if (is_nested) {
      strcpy(src, NESTED);
    }
    Grammar g = _read_grammar(src);
    VpaGenInput input = _vpa_input(&g);
    MIR_context_t ctx = MIR_init();
    LexCode code = _jit(ctx, &input);
    code.hook = _edit_hook;
    Tree* tree = tree_new();
    Version versions[VERSION_SIZE] = {{.size = 30 + (int32_t)_rand(&seed, 20)}};
    _random_cps(&seed, versions[0].cps, versions[0].size);
    versions[0].version = _run_text(&code, &c, tree, &versions[0], NULL);
    for (int32_t i = 1; i < VERSION_SIZE; i++) {
      // mostly the last one, or go on from an older one, as after an undo
      const Version* from = &versions[_rand(&seed, 4) ? i - 1 : (int32_t)_rand(&seed, (uint32_t)i)];
      LexEdit edit;
      versions[i] = _random_edit(&seed, from, &edit);
      uint32_t size = tree->bytes.size;
      versions[i].version = _run_text(&code, &c, tree, &versions[i], &edit);
      added[is_nested] += tree->bytes.size - size;
      full[is_nested] += _check_version(&code, &c, tree, &versions[i], src);
    }
    for (int32_t i = 0; i < VERSION_SIZE; i++) {
      _check_version(&code, &c, tree, &versions[i], src);
    }
    tree_del(tree);
    MIR_gen_finish(ctx);
    MIR_finish(ctx);
    _del_input(&input);
  }
  _del_compiled(&c);
  printf("(%u of %u bytes added, nested: %u of %u) ", added[0], full[0], added[1], full[1]);
  assert(added[0] < full[0] && added[1] < full[1] * 3 / 5);
}

int main(void) {
  printf("test_lexer:\n");
  RUN(test_trees);
  RUN(test_unclosed);
  RUN(test_edits_outside);
  RUN(test_edits);
  printf("all ok\n");
  return 0;
}
