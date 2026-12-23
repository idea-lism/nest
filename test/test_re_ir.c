#include "../src/aut_intern.h"
#include "../src/darray.h"
#include "../src/re_ir.h"
#include "../src/ustr.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST(name) static void name(void)
#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

// Ops without a location
#define IR(...) _ir((ReIrOp[]){__VA_ARGS__}, sizeof((ReIrOp[]){__VA_ARGS__}) / sizeof(ReIrOp))
#define CH(c) {RE_IR_APPEND_CH, c, c, 0, 0}
#define CH_IC(c) {RE_IR_APPEND_CH_IC, c, c, 0, 0}
#define SPAN(from, to) {RE_IR_APPEND_CH, from, to, 0, 0} // in a range
#define OP(kind) {RE_IR_##kind, 0, 0, 0, 0}
#define FRAG(id) {RE_IR_FRAG_REF, id, 0, 0, 0}
#define RANGE(...) OP(RANGE_BEGIN), __VA_ARGS__, OP(RANGE_END)

static ReIr _ir(const ReIrOp* ops, size_t size) {
  ReIr ir = re_ir_new();
  for (size_t i = 0; i < size; i++) {
    ir = re_ir_emit(ir, ops[i].kind, ops[i].start, ops[i].end, ops[i].line, ops[i].col);
  }
  return ir;
}

static bool _accepts(Aut* aut, const char* text) {
  char* s = ustr_new(strlen(text), text);
  UstrIter it;
  ustr_iter_init(&it, s, 0);
  int32_t state = 0;
  Accept accept = aut->initial_accept;
  for (int32_t cp; state >= 0 && (cp = ustr_iter_next(&it)) >= 0;) {
    int32_t next = -1;
    for (size_t i = 0; i < darray_size(aut->dfa_trans); i++) {
      DfaTrans* t = &aut->dfa_trans[i];
      if (t->from == state && t->cp_start <= cp && cp <= t->cp_end) {
        next = t->to;
        accept = t->accept;
      }
    }
    state = next;
  }
  ustr_del(s);
  return state >= 0 && accept.action_id;
}

// Runs the IR: it matches the whole of each text in `yes`, and none in `no`. Both end with NULL.
static void _expect(ReIr ir, ReFrags frags, const char* const* yes, const char* const* no) {
  assert(re_ir_validate(ir, frags).err_type == RE_IR_OK);
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_ir_exec(re, ir, frags);
  re_action(re, 1);
  aut_optimize(aut);
  for (int32_t expected = 0; expected < 2; expected++) {
    for (const char* const* text = expected ? yes : no; *text; text++) {
      if (_accepts(aut, *text) != expected) {
        printf("\n%s should%s match\n", *text, expected ? "" : " not");
        exit(1);
      }
    }
  }
  re_del(re);
  aut_del(aut);
  re_ir_free(ir);
}

#define TEXTS(...)                                                                                                     \
  (const char*[]) { __VA_ARGS__ __VA_OPT__(, ) NULL }

TEST(test_chars) {
  _expect(IR(CH('a'), CH(0xe9), CH(0x1f600)), NULL, TEXTS("aé😀"), TEXTS("", "a", "aé", "ae😀", "aé😀a"));
  _expect(IR(CH(0x10ffff)), NULL, TEXTS("\xF4\x8F\xBF\xBF"), TEXTS("a"));
  _expect(IR(CH_IC('a'), CH_IC('Z'), CH_IC('1')), NULL, TEXTS("aZ1", "Az1", "az1"), TEXTS("bz1", "az"));
  _expect(re_ir_new(), NULL, TEXTS(""), TEXTS("a"));
}

TEST(test_ranges) {
  _expect(IR(RANGE(SPAN('a', 'c'), CH('x'))), NULL, TEXTS("a", "b", "c", "x"), TEXTS("", "d", "ab", "A"));
  // [^abc]+
  _expect(IR(OP(LPAREN), RANGE(CH('a'), CH('b'), CH('c'), OP(RANGE_NEG)), OP(LOOP_BACK), OP(RPAREN)), NULL,
          TEXTS("xyz", "é\n"), TEXTS("xyzabc", "a", "xbz"));
  _expect(IR(RANGE(CH('a'), CH('c'), OP(RANGE_IC))), NULL, TEXTS("a", "A", "c", "C"), TEXTS("b", "B"));
  _expect(IR(RANGE(CH_IC('a'), CH_IC('c'), OP(RANGE_NEG), OP(RANGE_IC))), NULL, TEXTS("b", "B"),
          TEXTS("a", "A", "c", "C"));
}

TEST(test_groups) {
  _expect(IR(RANGE(OP(APPEND_GROUP_S))), NULL, TEXTS(" ", "\t", "\n", "\v", "\f", "\r"), TEXTS("a", "\b"));
  _expect(IR(RANGE(OP(APPEND_GROUP_W))), NULL, TEXTS("a", "Z", "0", "_"), TEXTS("-", "é", " "));
  _expect(IR(RANGE(OP(APPEND_GROUP_D))), NULL, TEXTS("0", "9"), TEXTS("a", "/", ":"));
  _expect(IR(RANGE(OP(APPEND_GROUP_H))), NULL, TEXTS("0", "9", "a", "f", "A", "F"), TEXTS("g", "G", "@", "`"));
  _expect(IR(RANGE(OP(APPEND_GROUP_DOT))), NULL, TEXTS("a", "é", "\r", "\t"), TEXTS("\n", ""));
  _expect(IR(RANGE(OP(APPEND_GROUP_D), CH('x'))), NULL, TEXTS("5", "x"), TEXTS("y"));
}

TEST(test_parens) {
  // (a|bc)d
  _expect(IR(OP(LPAREN), CH('a'), OP(FORK), CH('b'), CH('c'), OP(RPAREN), CH('d')), NULL, TEXTS("ad", "bcd"),
          TEXTS("d", "abcd", "bd", "a"));
  // ((a|)b)+
  _expect(IR(OP(LPAREN), OP(LPAREN), CH('a'), OP(FORK), OP(RPAREN), CH('b'), OP(LOOP_BACK), OP(RPAREN)), NULL,
          TEXTS("ab", "b", "bab", "abb"), TEXTS("", "a", "aab"));
}

TEST(test_frags) {
  ReFrags frags = darray_new(sizeof(ReIr), 0);
  darray_push(frags, IR(CH('x'), OP(LPAREN), CH('y'), OP(FORK), CH('z'), OP(RPAREN)));
  darray_push(frags, IR(FRAG(0), CH('-'), FRAG(0)));
  _expect(IR(CH('a'), FRAG(1), FRAG(0)), frags, TEXTS("axy-xzxy"), TEXTS("axy-xz", "xy-xzxy"));
  re_ir_free(frags[0]);
  re_ir_free(frags[1]);
  darray_del(frags);
}

TEST(test_clone) {
  ReIr ir = IR({RE_IR_LPAREN, 1, 2, 3, 4}, {RE_IR_APPEND_CH, 'a', 'b', 5, 6});
  ReIr clone = re_ir_clone(ir);
  assert(darray_size(clone) == 2 && memcmp(clone, ir, 2 * sizeof(ReIrOp)) == 0);
  clone = re_ir_emit(clone, RE_IR_RPAREN, 0, 0, 7, 8);
  clone[0].start = 9;
  assert(darray_size(ir) == 2 && ir[0].start == 1);
  re_ir_free(ir);
  re_ir_free(clone);
  assert(!re_ir_clone(NULL));
}

static void _expect_error(ReIr ir, ReFrags frags, ReIrErrKind err_type, int32_t frag_id, int32_t line, int32_t col) {
  ReIrValidateResult r = re_ir_validate(ir, frags);
  assert(r.err_type == err_type && r.frag_id == frag_id && r.line == line && r.col == col);
  re_ir_free(ir);
}

#define FRAG_AT(id, line, col) {RE_IR_FRAG_REF, id, 0, line, col}

TEST(test_validate) {
  assert(re_ir_validate(NULL, NULL).err_type == RE_IR_OK);
  _expect_error(IR(CH('a'), FRAG_AT(0, 5, 3)), NULL, RE_IR_ERR_MISSING_FRAG_ID, 0, 5, 3);

  ReFrags frags = darray_new(sizeof(ReIr), 6);
  frags[0] = IR(CH('a'));
  frags[1] = IR(FRAG_AT(1, 10, 1)); // itself
  frags[2] = IR(FRAG_AT(3, 11, 2)); // each other
  frags[3] = IR(FRAG(0), FRAG_AT(2, 12, 3));
  frags[4] = IR(CH('b'), FRAG_AT(5, 13, 4));                     // 5 is NULL
  _expect_error(IR(FRAG(0), FRAG(0)), frags, RE_IR_OK, 0, 0, 0); // twice is no recursion
  _expect_error(IR(FRAG_AT(-1, 1, 2)), frags, RE_IR_ERR_MISSING_FRAG_ID, -1, 1, 2);
  _expect_error(IR(FRAG_AT(6, 1, 2)), frags, RE_IR_ERR_MISSING_FRAG_ID, 6, 1, 2);
  _expect_error(IR(FRAG_AT(4, 1, 2)), frags, RE_IR_ERR_MISSING_FRAG_ID, 5, 13, 4);
  _expect_error(IR(FRAG_AT(1, 1, 2)), frags, RE_IR_ERR_RECURSION, 1, 10, 1);
  _expect_error(IR(FRAG_AT(0, 1, 2), FRAG_AT(2, 1, 3)), frags, RE_IR_ERR_RECURSION, 2, 12, 3);
  for (size_t i = 0; i < 6; i++) {
    re_ir_free(frags[i]);
  }
  darray_del(frags);
}

int main(void) {
  printf("test_re_ir:\n");
  RUN(test_chars);
  RUN(test_ranges);
  RUN(test_groups);
  RUN(test_parens);
  RUN(test_frags);
  RUN(test_clone);
  RUN(test_validate);
  printf("all ok\n");
  return 0;
}
