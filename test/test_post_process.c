#include "../src/darray.h"
#include "../src/post_process.h"
#include "../src/ustr.h"
#include "ll_grammar.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

// NULL = no error
typedef struct {
  const char* src;
  const char* error;
} Case;

static bool _run(ParseState* ps, const char* src) {
  char* s = ustr_new(strlen(src), src);
  bool ok = parse_nest(ps, s);
  ustr_del(s);
  if (!ok) {
    printf("\n%s\nparse error %s\n", src, ps->error);
    exit(1);
  }
  return post_process(ps);
}

static void _expect_all(const Case* cases, size_t size) {
  int32_t failed = 0;
  for (size_t i = 0; i < size; i++) {
    ParseState ps;
    const char* expected = cases[i].error ? cases[i].error : "";
    bool ok = _run(&ps, cases[i].src);
    if (ok != !cases[i].error || strcmp(ps.error, expected) != 0) {
      printf("\n%s\nexpected %s\nactual   %s\n", cases[i].src, expected, ps.error);
      failed++;
    }
    parse_state_free(&ps);
  }
  assert(!failed);
}

#define EXPECT_ALL(cases) _expect_all(cases, sizeof(cases) / sizeof(cases[0]))

// --- Macros ---

static void test_inline_macros(void) {
  // *c is used before it is expanded itself, and twice
  const char* src = "[[vpa]]\n"
                    "*a = {\n  *b\n  /a/ .h @a\n  *c\n}\n"
                    "main = {\n  *a\n  EOF .end\n  *b\n}\n"
                    "*b = {\n  /b/ &/x/ @b\n  *c\n}\n"
                    "*c = @{\n  \"c\"\n}\n"
                    "[[ll]]\nmain = x*\nx = [\n  @a\n  @b\n  \"c\" : c\n]";
  ParseState ps;
  if (!_run(&ps, src)) {
    printf("\n%s\n", ps.error);
    exit(1);
  }
  assert(darray_size(ps.vpa.scopes) == 1);
  VpaScope* scope = &ps.vpa.scopes[0];
  assert(strcmp(scope->name, "main") == 0 && !scope->is_macro);
  char lines[64] = "";
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    VpaUnit* unit = &scope->children[i];
    assert(unit->kind != VPA_MACRO_REF);
    VpaActionUnits units = unit->action_units;
    int32_t last = units[darray_size(units) - 1];
    const char* name = last > 0 ? symtab_get(&ps.vpa.tokens, last) : symtab_get(&ps.vpa.hooks, -last);
    sprintf(lines + strlen(lines), "%s:%d%s ", name, unit->source_line, unit->lookahead.re ? "&" : "");
  }
  assert(strcmp(lines, "b:13& lit.c:17 a:4 lit.c:17 end:9 b:13& lit.c:17 ") == 0);
  assert(darray_size(scope->children[2].action_units) == 2);
  parse_state_free(&ps);
}

#define LL "\n[[ll]]\nmain = @a"

static void test_macro_errors(void) {
  static const Case cases[] = {
      {"[[vpa]]\nmain = {\n  *x\n}" LL, "3:3: undefined macro *x"},
      {"[[vpa]]\nmain = {\n  /a/ @a\n  EOF .end\n}\n*x = {\n  *y\n}" LL, "7:3: undefined macro *y"},
      {"[[vpa]]\nmain = {\n  *x\n}\nx = 'a' .begin {\n  'b' .end\n}" LL, "3:3: undefined macro *x"},
      {"[[vpa]]\nmain = {\n  *x\n}\n*x = {\n  *x\n}" LL, "6:3: macro *x contains itself"},
      {"[[vpa]]\nmain = {\n  *x\n  EOF .end\n}\n*x = {\n  /a/ @a\n}\n*x = {\n  /b/ @b\n}" LL,
       "9:1: macro *x is already defined"},
      {"[[vpa]]\nmain = {\n  *x\n}\n*x = {\n  *y\n}\n*y = {\n  *z\n}\n*z = {\n  *y\n}" LL,
       "12:3: macro *y contains itself"},
  };
  EXPECT_ALL(cases);
}

// --- Rules ---

// 6 lines in front
#define VPA "[[vpa]]\nmain = {\n  *t\n  EOF .end\n}\n"
#define ABC "*t = {\n  /a/ @a\n  /b/ @b\n  /c/ @c\n}\n[[ll]]\n" // rules start at line 12

static void test_tags(void) {
  static const char* src =
      VPA "s = '(' .begin {\n  ')' .end\n}\n"
          "*t = {\n  /a/ @a\n  /b/ @b\n  s\n  '+' @op\n  '-'  @minus\n  /c/ @c\n}\n"
          "[[ll]]\nmain = x\ns = sorry\n"
          "x = [\n  @a @b\n  y\n  s\n  @op : tagged\n] [\n  @a : last\n  : none\n]\ny = @c @minus\n";
  ParseState ps;
  if (!_run(&ps, src)) {
    printf("\n%s\n", ps.error);
    exit(1);
  }
  char tags[64] = "";
  LlUnits units = ps.ll_rules[2].units;
  for (size_t i = 0; i < 2; i++) {
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      sprintf(tags + strlen(tags), "%s ", symtab_get(&ps.tags, units[i].branches[j].tag_id));
    }
  }
  assert(strcmp(tags, "a y s tagged last none ") == 0);
  parse_state_free(&ps);

  static const Case cases[] = {
      {VPA ABC "main = [\n  @a\n  @b @a\n  @c : a\n]", "15:3: tag a is already used in rule main, add another tag"},
      {VPA ABC "main = [\n  @a\n  @b\n] [\n  @c\n  : b\n]",
       "17:3: tag b is already used in rule main, add another tag"},
      {VPA ABC "main = [\n  @a\n  @b\n] x\nx = [\n  @a\n  @c\n]", NULL}, // another rule
      {VPA ABC "main = [\n  @a : if\n]", "13:3: tag if is a C keyword, add another tag"},
      {VPA ABC "main = [\n  int\n]\nint = @a", "13:3: tag int is a C keyword, add another tag"},
      {VPA ABC "main = [\n  @a\n  'x' @b\n]", "14:3: a branch that starts with a string needs a tag"},
  };
  EXPECT_ALL(cases);
}

static void test_c_names(void) {
#define TOKENS "*t = {\n  /a/ @a\n  /b/ @b\n}\n[[ll]]\n" // rules start at line 11
  static const Case cases[] = {
      {VPA TOKENS "main = foo_bar fooBar\nfoo_bar = @a\nfooBar = @b",
       "13:1: rules fooBar and foo_bar have the same name in C, rename one"},
      {VPA TOKENS "main = foo__bar _foo_Bar\n_foo_Bar = @a\nfoo__bar = @b",
       "13:1: rules foo__bar and _foo_Bar have the same name in C, rename one"},
      {VPA TOKENS "main = foobar fooBar foo_barr\nfoobar = @a\nfooBar = @b\nfoo_barr = @a", NULL}, // Foobar, FooBar
      {VPA TOKENS "main = tree\ntree = @a @b", "12:1: rule tree has the name of a type in the header, rename it"},
      {VPA TOKENS "main = error_kind\nerror_kind = @a @b",
       "12:1: rule error_kind has the name of a type in the header, rename it"},
      {VPA TOKENS "main = is\nis = @a @b", "11:8: is holds the tags in C, rename it"},
      {VPA "*t = {\n  /a/ @a\n  /b/ @is\n}\n[[ll]]\nmain = @a [\n  @is\n]", "12:3: is holds the tags in C, rename it"},
      // scopes: SCOPE_FOOBAR
      {"[[vpa]]\nmain = {\n  foobar\n  fooBar\n  EOF .end\n}\nfoobar = 'a' .begin {\n  'b' .end\n}\n"
       "fooBar = 'b' .begin {\n  'b' .end\n}\n[[ll]]\nmain = foobar fooBar\nfoobar = sorry\nfooBar = sorry",
       "10:1: scopes fooBar and foobar have the same name in C, rename one"},
  };
  EXPECT_ALL(cases);
}

// "@a [ @b :x | :y ]"
static void _show_units(ParseState* ps, LlUnits units, char* out) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (!unit->branches) {
      const char* name =
          unit->symbol < 0 ? ps->ll_rules[-unit->symbol - 1].name : symtab_get(&ps->vpa.tokens, unit->symbol);
      sprintf(out + strlen(out), "%s%s ", name, (const char*[]){"", "?", "*", "+"}[unit->multiplier]);
      continue;
    }
    strcat(out, "[ ");
    for (size_t j = 0; j < darray_size(unit->branches); j++) {
      LlBranch* branch = &unit->branches[j];
      strcat(out, j ? "| " : "");
      _show_units(ps, branch->units, out);
      if (branch->tag_id) {
        sprintf(out + strlen(out), ":%s ", symtab_get(&ps->tags, branch->tag_id));
      }
    }
    strcat(out, "] ");
  }
}

static void test_prefixes(void) {
  static const struct {
    const char* branches;
    const char* expected;
  } shapes[] = {
      {"@a @b : x\n  @a @c : y", "[ a [ b :x | c :y ] ] "},
      {"@a @b : x\n  @a : y\n  @c", "[ a [ b :x | :y ] | c :c ] "},
      {"@a @b : x\n  @c\n  @a : y", "[ a b :x | c :c | a :y ] "}, // no neighbours
      {"@a @b? @a : x\n  @a @b? @b : y\n  @a @c : z\n  @b", "[ a [ b? [ a :x | b :y ] | c :z ] | b :b ] "}, // twice
      {"@a* @b : x\n  @a* @c : y", "[ a* [ b :x | c :y ] ] "},
      {"@a+<@b> @c : x\n  @a+<@b> : y", "[ a+ [ c :x | :y ] ] "},
      {"@a+<@b> @c : x\n  @a+<@c> : y", "[ a+ c :x | a+ :y ] "},
      {"r @b : x\n  r @c : y\n  : none", "[ r [ b :x | c :y ] | :none ] "},
      {"@a @c\n  @b @c", "[ a c :a | b c :b ] "}, // the same end is no prefix
  };
  for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
    char src[512];
    snprintf(src, sizeof(src), VPA ABC "main = p r @a @b @c\nr = @a\np = [\n  %s\n]\n", shapes[i].branches);
    ParseState ps;
    char* s = ustr_new(strlen(src), src);
    assert(parse_nest(&ps, s) && pp_inline_macros(&ps) && pp_auto_tag_branches(&ps));
    ustr_del(s);
    pp_extract_prefixes(&ps);
    char shape[256] = "";
    _show_units(&ps, ps.ll_rules[2].units, shape);
    if (strcmp(shape, shapes[i].expected) != 0) {
      printf("\n%s\nexpected %s\nactual   %s\n", src, shapes[i].expected, shape);
      exit(1);
    }
    parse_state_free(&ps);
  }

  static const Case cases[] = {
      {VPA ABC "main = [\n  @c\n  @a @b : x\n  @a @c : y\n]", NULL},
      {VPA ABC "main = [\n  @c\n  @a @b\n  @a @c\n]", "15:3: tag a is already used in rule main, add another tag"},
      // the first branch always wins
      {VPA ABC "main = [\n  @c\n  @a : x\n  @a @b : y\n]",
       "14:3: rule main: a branch that can be empty must be the last one"},
      {VPA ABC "main = [\n  @c\n  @a @b : x\n  @a @b : y\n]",
       "14:3: rule main: a branch that can be empty must be the last one"},
      {VPA ABC "main = [\n  @a @b : x\n  @c\n  @a @c : y\n]", "12:8: rule main: @a can go two ways here"},
      {VPA ABC "main = [\n  @a @b : x\n  @c?\n  @a @c : y\n]",
       "12:8: rule main: a branch that can be empty must be the last one"},
      // different units that begin with the same token
      {VPA ABC "main = [\n  @a? @b : x\n  @a @c : y\n]", "12:8: rule main: @a can go two ways here"},
      {VPA ABC "main = [\n  r @b\n  @a @c\n]\nr = @a", "12:8: rule main: @a can go two ways here"},
  };
  EXPECT_ALL(cases);
}

static bool _has_shared_prefix(LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlBranches branches = units[i].branches;
    for (size_t j = 0; j < darray_size(branches); j++) {
      LlUnits a = branches[j].units;
      LlUnits b = j ? branches[j - 1].units : NULL;
      if (darray_size(a) && darray_size(b) && a->symbol && a->symbol == b->symbol && a->multiplier == b->multiplier &&
          a->separator == b->separator) {
        return true;
      }
      if (_has_shared_prefix(branches[j].units)) {
        return true;
      }
    }
  }
  return false;
}

// Whatever becomes LL(1) this way still matches the same inputs, to the same end.
static void test_random_prefixes(void) {
  uint32_t seed = 3;
  int32_t accepted = 0;
  int32_t matches = 0;
  for (int32_t round = 0; round < 80000; round++) {
    char src[256] = "M!=[";
    char* p = src + strlen(src);
    for (uint32_t branch = 2 + _rand(&seed, 3); branch; branch--) {
      for (uint32_t size = _rand(&seed, 5); size; size--) {
        p += sprintf(p, "%s", (const char*[]){"a", "a", "b", "c", "A", "b?", "c*", "a+<b>"}[_rand(&seed, 8)]);
      }
      *p++ = branch > 1 ? '|' : ']';
    }
    strcpy(p, "d?;A=bc?");
    LlRules original = _read(src);
    ParseState ps = {.ll_rules = _read(src)};
    bool has_prefix = _has_shared_prefix(original[0].units);
    pp_extract_prefixes(&ps);
    assert(!_has_shared_prefix(ps.ll_rules[0].units));
    LlError error = {0};
    LlTable* table = ll_compile(ps.ll_rules, &error);
    if (table && has_prefix) {
      accepted++;
      for (int32_t code = 0; code < 4096; code++) { // every input of 6 tokens out of 4
        int32_t input[7] = {0};
        for (int32_t i = 0; i < 6; i++) {
          input[i] = 1 + (code >> 2 * i & 3);
        }
        int32_t end = _peg_units(original, original[0].units, input, 0);
        if (end != _peg_units(ps.ll_rules, ps.ll_rules[0].units, input, 0)) {
          printf("\n%s differs on %d %d %d %d %d %d\n", src, input[0], input[1], input[2], input[3], input[4],
                 input[5]);
          exit(1);
        }
        matches += end > 0;
      }
    }
    ll_table_del(table);
    _del_rules(original);
    _del_rules(ps.ll_rules);
  }
  printf("(%d grammars, %d matches) ", accepted, matches);
  assert(accepted > 500 && matches > 100000);
}

static void test_ll_rules(void) {
  static const Case cases[] = {
      {VPA ABC "x = @a @b @c", "12:1: there is no rule main"},
      {VPA ABC "main = @a @b @c\nmain = @a", "13:1: rule main is already defined"},
      {VPA ABC "main = x @b @c\nx = @a\n\nx = @a", "15:1: rule x is already defined"},
      {VPA ABC "main = @a @b @c for\nfor = @a", "12:17: for is a C keyword, rename it"},
      {VPA ABC "main = x\nx = sorry", "13:1: rule x is `sorry`, but there is no scope with this name"},
      {VPA "*t = {\n  /a/ @char\n}\n[[ll]]\nmain = @char", "10:8: char is a C keyword, rename it"},
      {VPA "*t = {\n  /a/ @a\n  /,/ @int\n}\n[[ll]]\nmain = [\n  @a+<@int> : x\n]",
       "12:3: int is a C keyword, rename it"},
      // neither the literal nor the scope is a keyword
      {"[[vpa]]\nmain = {\n  xint\n  *t\n  EOF .end\n}\nxint = '(' .begin {\n  ')' .end\n}\n*t = @{\n  "
       "\"if\"\n}\n[[ll]]\nmain = xint\nxint = sorry",
       "14:1: scope main emits \"if\", but its rule doesn't use it"},
  };
  EXPECT_ALL(cases);
}

static void test_ll1(void) {
  static const Case cases[] = {
      {VPA ABC "main = x* @c\nx = [\n  @a @b\n  y\n]\ny = @a", "13:5: rule x: @a can go two ways here"},
      {VPA ABC "main = @a+<@b> @b* @c", "12:8: rule main: @b can go two ways here"}, // one more round, or stop
      {VPA ABC "main = [\n  @a? : maybe\n  @b\n] @c",
       "12:8: rule main: a branch that can be empty must be the last one"},
      {VPA ABC "main = x @c\nx = y? x @a @b\ny = @b",
       "13:1: rule x: left recursion, it can get back here without a token"},
      {VPA ABC "main = x* @c\nx = @a? @b?", "12:8: rule main: left recursion, it can get back here without a token"},
      {VPA ABC "main = x*<y> @c\nx = @a?\ny = @b?", "12:8: rule main: both sides of the interlace can be empty"},
      {VPA ABC "main = x @b @c\nx = @a x", "13:1: rule x can never finish"},
      {VPA ABC "main = x @c\nx = @a y\ny = @b x", "13:1: rule x can never finish"},
      {"[[vpa]]\nmain = {\n  s\n  EOF .end\n}\ns = '(' .begin {\n  s\n  ')' .end\n}\n[[ll]]\nmain = s\ns = s",
       "12:1: rule s can never finish"},
      {VPA ABC "main = x @a @b @c\nx = [\n  @a\n  : none\n]", "13:5: rule x: @a can go two ways here"}, // FOLLOW
      {VPA ABC "main = @a @b @c\nx = @a", "13:1: rule x is not reachable from main"},
  };
  EXPECT_ALL(cases);

  for (int32_t bit_size = 32; bit_size <= 33; bit_size++) {
    char src[512];
    size_t size = (size_t)sprintf(src, VPA "*t = {\n  /a/ @a\n  /b/ @b\n}\n[[ll]]\nmain =");
    for (int32_t i = 0; i < bit_size; i++) {
      size += (size_t)sprintf(src + size, i % 2 ? " @a? @b" : " @b? @a");
    }
    Case limit = {src, bit_size == 32 ? NULL : "11:1: the choices of rule main take 33 bits, at most 32 are allowed"};
    _expect_all(&limit, 1);
  }
}

// --- Scopes ---

#define S_LL "\n[[ll]]\nmain = s\ns = sorry"

// `s` begins with this
static void _expect_leader(const char* leader, bool can_be_empty) {
  char src[512];
  snprintf(src, sizeof(src),
           "[[vpa]]\n%%define X /x?|y*/\n%%define Y /\\{X}z/\nmain = {\n  s\n  EOF .end\n}\n"
           "s = %s .begin {\n  ')' .end\n}" S_LL,
           leader);
  Case c = {src, can_be_empty ? "8:1: scope s must begin with at least one character" : NULL};
  _expect_all(&c, 1);
}

static void test_empty_leaders(void) {
  const char* empty[] = {"''",     "/a?|b/",         "/a*|b|c/", "/a?/",         "/a*/", "/(a?)+/",
                         "/a|b*/", "/(a|(b|c?))d?/", "X",        "/\\{X}\\{X}/", "EOF"};
  const char* not_empty[] = {"'a'",          "/a+/", "/a?b/",        "/a|b/",  "/(a?|b)c/",
                             "/(a|b*)[^x]/", "Y",    "/\\{X}\\{Y}/", "/a*.b*/"};
  for (size_t i = 0; i < sizeof(empty) / sizeof(empty[0]); i++) {
    _expect_leader(empty[i], true);
  }
  for (size_t i = 0; i < sizeof(not_empty) / sizeof(not_empty[0]); i++) {
    _expect_leader(not_empty[i], false);
  }
}

#define MAIN "[[vpa]]\nmain = {\n  s\n  EOF .end\n}\n" // s starts at line 6

#define TRY "[[vpa]]\nmain = {\n  s\n  EOF .end\n}\ns = '(' &t .begin {\n  ')' .end\n}\n" // t starts at line 9

static void test_scopes(void) {
  static const Case cases[] = {
      {"[[vpa]]\ns = 'a' .begin {\n  'b' .end\n}\n[[ll]]\nmain = s\ns = sorry", "1:1: there is no scope main"},
      {"[[vpa]]\nmain = {\n  s\n  'x' .end\n}\ns = '(' .begin {\n  ')' .end\n}" S_LL,
       "2:1: scope main has no EOF line"},
      {"[[vpa]]\nmain = {\n  s\n  EOF\n}\ns = '(' .begin {\n  ')' .end\n}" S_LL,
       "4:3: this line can match nothing, so it needs .end or .fail"},
      {"[[vpa]]\nmain = 'x' .begin {\n  s\n  EOF .end\n}\ns = '(' .begin {\n  ')' .end\n}" S_LL,
       "2:1: scope main begins with the input, nothing can stand in front of its {"},
      {MAIN "s = '(' .begin {\n  ')' .end\n  main\n}" S_LL, "8:3: scope main can't be called, it has no leader"},
      {MAIN "s = '(' .begin {\n  ')' .end\n}\ns = '[' .begin {\n  ']' .end\n}" S_LL, "9:1: scope s is already defined"},
      {MAIN "s = '(' .begin {\n  ')' .end\n}\nt = '[' .begin {\n  ']' .end\n}" S_LL,
       "9:1: scope t is not reachable from main"},
      {MAIN "s = '(' .begin {\n  t\n  ')' .end\n}\nt = '[' .begin {\n  s\n  ']' .end\n}" S_LL, NULL},
      {MAIN "s = '(' @x {\n  ')' .end\n}" S_LL, "6:1: scope s has no .begin"},
      {MAIN "s = '(' .begin" S_LL, "6:1: scope s has no .end"},
      {MAIN "s = '(' .begin {\n  ')' @x\n}" S_LL, "6:1: scope s has no .end"},
      // as effects, also of a lookalike without %effect
      {MAIN "%effect .h = .fail | .begin\n%effect .g = .fail | .end\ns = '(' .h {\n  ')' .g\n}" S_LL, NULL},
      {MAIN "s = '(' .h {\n  ')' .end\n}" S_LL, "6:1: scope s has no .begin"},
      {MAIN "s = '(' .begin {\n  s @x\n  ')' .end\n}" S_LL,
       "7:3: a scope call can't have actions, they belong to the scope"},
      {MAIN "s = '(' .begin {\n  '[' .begin\n  ')' .end\n}" S_LL, "7:3: .begin is only for the start of a scope"},
      {MAIN "s = '(' .begin {\n  EOF .end\n  ')' .end\n  EOF .fail\n}" S_LL, "9:3: scope s has more than one EOF line"},
      // lines that match nothing
      {MAIN "s = '(' .begin {\n  ')' .end\n  \"\" @x .end\n}" S_LL, NULL},
      {MAIN "s = '(' .begin {\n  ')' .end\n  /x*/ .fail\n}" S_LL, NULL},
      {MAIN "s = '(' .begin {\n  ')' .end\n  /x*/ @x\n}" S_LL,
       "8:3: this line can match nothing, so it needs .end or .fail"},
      {MAIN "%effect .h = .end\ns = '(' .begin {\n  '' .h\n}" S_LL,
       "8:3: this line can match nothing, so it needs .end or .fail"},
      {MAIN "s = '(' .begin {\n  '' &'x' .end\n  /x?/ .fail\n}" S_LL,
       "8:3: scope s has more than one line that can match nothing"},
      {MAIN "s = '(' .begin {\n  '' .end\n  *m\n}\n*m = {\n  '' .end\n}" S_LL,
       "11:3: scope s has more than one line that can match nothing"},
      // the scope is closed when .fail runs
      {MAIN "s = '(' .begin {\n  ')' .end\n  EOF .end .fail\n}" S_LL,
       "8:3: this line can match nothing, so .fail can't stand behind .end"},
      {MAIN "s = '(' .begin {\n  ')' .end\n  '' .end @x .fail\n}" S_LL,
       "8:3: this line can match nothing, so .fail can't stand behind .end"},
      {MAIN "%effect .h = @x | .end\ns = '(' .begin {\n  ')' .end\n  EOF .h .fail\n}" S_LL,
       "9:3: this line can match nothing, so .fail can't stand behind .end"},
      {MAIN "%effect .h = .end | .fail\ns = '(' .begin {\n  ')' .end\n  EOF .h .end\n}" S_LL,
       "9:3: this line can match nothing, so .fail can't stand behind .end"},
      {MAIN "%effect .h = .fail | .end\ns = '(' .begin {\n  ')' .end .fail\n  EOF .h .end\n}" S_LL, NULL},
      // trials
      {TRY "t = {\n  ')' .end\n}" S_LL, NULL},
      {TRY "t = {\n  ')' .end\n  t\n}" S_LL, "11:3: scope t can't be called, it has no leader"},
      {TRY "t = {\n  ')'\n}" S_LL, "9:1: scope t has no .end"},
      {TRY "t = '(' .begin {\n  ')' .end\n}" S_LL, "6:5: a lookahead can't try scope t, only one without a leader"},
      {MAIN "s = '(' .begin {\n  ')' !main .end\n}" S_LL,
       "7:3: a lookahead can't try scope main, only one without a leader"},
      {MAIN "s = '(' .begin {\n  ')' .end\n}\nt = {\n  ')' .end\n}" S_LL, "9:1: scope t is not reachable from main"},
      {TRY "t = {\n  u\n  ')' .end\n}\nu = 'u' .begin {\n  'u' .end\n}" S_LL, NULL},
      {TRY "t = {\n  ')' .end\n}\n[[ll]]\nmain = s t\ns = sorry\nt = sorry",
       "15:1: scope t is only tried, so it has no tokens for a rule"},
      // only a trial that reads something first may start itself
      {TRY "t = {\n  ')' &t .end\n  '' .end\n}" S_LL, NULL},
      {TRY "t = {\n  '' &t .end\n}" S_LL, "9:1: the trial of scope t starts itself again before it reads anything"},
      {TRY "t = {\n  '' &u .end\n}\nu = {\n  /x*/ !t .fail\n  ')' .end\n}" S_LL,
       "9:1: the trial of scope t starts itself again before it reads anything"},
      {TRY "t = {\n  '' &u .end\n}\nu = {\n  '' .end\n}" S_LL, NULL},
  };
  EXPECT_ALL(cases);

  for (int32_t size = 64; size <= 65; size++) {
    char src[4096];
    size_t at = (size_t)sprintf(src, MAIN "s = '(' &'x' .begin {\n  ')' .end\n  s\n");
    for (int32_t i = 1; i < size; i++) { // the call counts too
      at += (size_t)sprintf(src + at, i % 2 ? "  'a' !'b'\n  'c'\n" : "  'a' &.h\n  'd'\n");
    }
    sprintf(src + at, "}" S_LL);
    Case limit = {src, size == 64 ? NULL : "135:3: scope s has more than 64 lines with a lookahead"};
    _expect_all(&limit, 1);
  }
}

static void test_recursive_trials(void) {
  static const struct {
    const char* src;
    const char* recursive; // first letters of these scopes
  } cases[] = {
      {TRY "t = {\n  ')' .end\n}" S_LL, ""},
      {TRY "t = {\n  '(' &u\n  ')' .end\n}\nu = {\n  ')' .end\n}" S_LL, ""}, // two deep, not more
      {TRY "t = {\n  '(' &t\n  ')' .end\n}" S_LL, "t"},
      {TRY "t = {\n  s\n  ')' .end\n}" S_LL, "t"}, // by the leader of s
      {TRY "t = {\n  '(' !u\n  ')' .end\n}\nu = {\n  s\n  ')' .end\n}" S_LL, "tu"},
      {TRY "t = {\n  u\n  ')' .end\n}\nu = 'u' .begin {\n  u\n  ')' .end\n}" S_LL, ""}, // scopes may
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    ParseState ps;
    char* src = ustr_new(strlen(cases[i].src), cases[i].src);
    assert(parse_nest(&ps, src) && post_process(&ps));
    for (size_t j = 0; j < darray_size(ps.vpa.scopes); j++) {
      VpaScope* scope = &ps.vpa.scopes[j];
      bool expected = strchr(cases[i].recursive, scope->name[0]);
      if (pp_is_recursive_trial(&ps, scope) != expected) {
        printf("\n%s\nscope %s: expected %d\n", cases[i].src, scope->name, expected);
        exit(1);
      }
    }
    parse_state_free(&ps);
    ustr_del(src);
  }
}

// --- Scopes and rules ---

static void test_match_scopes(void) {
  static const Case cases[] = {
      // the example of the spec
      {"[[vpa]]\nmain = {\n  bar\n  EOF .end\n}\nfoo = '(' .begin {\n  'a' @a\n  ')' .end\n}\n"
       "bar = '[' .begin {\n  'b' @b\n  foo\n  ']' .end\n}\n"
       "[[ll]]\nmain = bar\nfoo = @a\nbaz = @c?\nbar = foo @b baz",
       "19:1: rule bar uses @c, but its scope never emits it"},
      {MAIN "s = '(' .begin {\n  'a' @a\n  ')' .end\n}\n[[ll]]\nmain = s\ns = @a", NULL},
      {MAIN "s = '(' .begin {\n  'a' @a\n  'b' @b\n  ')' .end\n}\n[[ll]]\nmain = s\ns = @a",
       "13:1: scope s emits @b, but its rule doesn't use it"},
      // through another rule that calls itself, and as a separator
      {MAIN
       "s = '(' .begin {\n  'a' @a\n  ',' @b\n  s\n  ')' .end\n}\n[[ll]]\nmain = s\ns = x*<@b>\nx = [\n  @a x\n  s\n]",
       NULL},
      // ignored
      {MAIN "%ignore @b\ns = '(' .begin {\n  'a' @a\n  'b' @b\n  ')' .end\n}\n[[ll]]\nmain = s\ns = @a", NULL},
      {MAIN "%ignore @a\ns = '(' .begin {\n  'a' @a\n  ')' .end\n}\n[[ll]]\nmain = s\ns = @a",
       "13:1: rule s uses @a, but its scope never emits it"},
      // around .begin and .end
      {MAIN "s = '(' @a .begin @b {\n  ')' @c .end @d\n}\n[[ll]]\nmain = @a s @d\ns = @b @c", NULL},
      {MAIN "s = '(' @a .begin @b {\n  ')' @c .end @d\n}\n[[ll]]\nmain = @a s\ns = @b @c",
       "10:1: scope main emits @d, but its rule doesn't use it"},
      {MAIN "s = '(' @a .begin @b {\n  ')' @c .end @d\n}\n[[ll]]\nmain = @a s @d\ns = @a? @b @c",
       "11:1: rule s uses @a, but its scope never emits it"},
      {MAIN "s = '(' .begin {\n  'x' .fail @a\n  ')' .end\n}\n[[ll]]\nmain = s\ns = sorry", NULL},
      {MAIN "s = '(' .begin {\n  'x' .fail @a\n  ')' .end\n}\n[[ll]]\nmain = s\ns = @a",
       "12:1: rule s uses @a, but its scope never emits it"},
      {MAIN "s = '(' .begin {\n  'x' .fail .end @a\n  ')' .end\n}\n[[ll]]\nmain = @a s\ns = sorry",
       "11:1: rule main uses @a, but its scope never emits it"},
      {MAIN "%effect .h = @a | .end\ns = '(' .begin {\n  'x' .fail .h\n  ')' .end\n}\n[[ll]]\nmain = s\ns = @a",
       "13:1: rule s uses @a, but its scope never emits it"},
      // a scope without a rule is part of the scope around it, also when they call each other
      {MAIN "s = '(' .begin {\n  t\n  ')' .end\n}\nt = '[' @a .begin @b {\n  'c' @c\n  t\n  s\n  ']' .end @d\n}\n"
            "[[ll]]\nmain = s\ns = @a? @b? @c? s? @d?",
       NULL},
      {MAIN "s = '(' .begin {\n  t\n  ')' .end\n}\nt = '[' @a .begin @b {\n  'c' @c\n  t\n  s\n  ']' .end @d\n}\n"
            "[[ll]]\nmain = s\ns = @a? @b? s? @d?",
       "18:1: scope s emits @c, but its rule doesn't use it"},
      {MAIN "s = '(' .begin {\n  ')' .end\n}\n[[ll]]\nmain = @a",
       "10:1: rule main uses @a, but its scope never emits it"},
      // effects: the hook may end the scope or not, so what follows goes to either
      {MAIN "%effect .h = @a | .end\ns = '(' .begin {\n  ')' .h @b\n}\n[[ll]]\nmain = s @b\ns = @a? @b?", NULL},
      {MAIN "%effect .h = @a | .end\ns = '(' .begin {\n  ')' .h @b\n}\n[[ll]]\nmain = s\ns = @a? @b?",
       "11:1: scope main emits @b, but its rule doesn't use it"},
      {MAIN "%effect .h = .end | @a\ns = '(' .begin {\n  ')' .h\n}\n[[ll]]\nmain = s @a\ns = @a", NULL},
      {MAIN "%effect .h = .end | @a\ns = '(' .begin {\n  ')' .h\n}\n[[ll]]\nmain = s\ns = @a",
       "11:1: scope main emits @a, but its rule doesn't use it"},
      // `sorry` drops all, but it is still one term outside
      {MAIN "s = '(' .begin {\n  'a' @a\n  ')' .end\n}" S_LL, NULL},
      {MAIN "s = '(' .begin {\n  'a' @a\n  ')' .end\n}\n[[ll]]\nmain = s @a\ns = sorry",
       "11:1: rule main uses @a, but its scope never emits it"},
      // literals
      {MAIN "s = '(' .begin {\n  *l\n  ')' .end\n}\n*l = @{\n  \"if\"\n}\n[[ll]]\nmain = s\ns = 'else'",
       "15:1: scope s emits \"if\", but its rule doesn't use it"},
      {MAIN "s = '(' .begin {\n  *l\n  ')' .end\n}\n*l = @{\n  \"if\"\n}\n[[ll]]\nmain = s\ns = 'i\\{66}'", NULL},
  };
  EXPECT_ALL(cases);

  ParseState ps;
  assert(_run(&ps, MAIN "s = '(' .begin {\n  t\n  ')' .end\n}\nt = '[' .begin {\n  ']' .end\n}" S_LL));
  assert(ps.vpa.scopes[0].has_parser && ps.vpa.scopes[1].has_parser && !ps.vpa.scopes[2].has_parser);
  parse_state_free(&ps);
}

#define HOOKS                                                                                                          \
  "[[vpa]]\n"                                                                                                          \
  "main = {\n  *words\n  EOF .end\n}\n"                                                                                \
  "*words = {\n  /a/ &.is_a @a\n  /b/ .pick\n  /c/ .note @c\n}\n"                                                      \
  "%effect .pick = @x | @y | .fail\n"

static void test_examples(void) {
  // lines from 12 on
#define SRC(examples) HOOKS examples "[[ll]]\nmain = item*\nitem = [\n  @a\n  @c\n  @x\n  @y\n]\n"
  static const Case cases[] = {
      {SRC("%example 'a' .is_a = true\n%example 'b' .pick = @y\n%example 'c' .pick = .fail | @x\n"), NULL},
      {SRC("%example 'a' .pick = true\n"), "12:14: hook .pick has an %effect, so name its effects instead of true"},
      {SRC("%example 'a' .note = true\n"), "12:14: true is for a hook behind & or !, .note is none"},
      {SRC("%example 'a' .is_aa = true\n"), "12:14: true is for a hook behind & or !, .is_aa is none"},
      {SRC("%example 'a' .pick = @y | @c\n"), "12:14: the %effect of .pick doesn't have all of these"},
      {SRC("%example 'a' .is_a = @a\n"), "12:14: the %effect of .is_a doesn't have all of these"},
      {SRC("%example 'a' .pick = @x\n%example 'b' .pick = @x\n%example 'a' .pick = @y\n"),
       "14:14: hook .pick already has an example for this text"},
      {SRC("%example 'a' .pick = @x\n%example 'a' .is_a = true\n%example 'ab' .pick = @x\n"), NULL}, // all differ
  };
  _expect_all(cases, sizeof(cases) / sizeof(cases[0]));
  Case leader = {
      "[[vpa]]\nmain = {\n  s\n  EOF .end\n}\ns = '(' &.h .begin {\n  ')' .end\n}\n%example '(' .h = true" S_LL, NULL};
  _expect_all(&leader, 1);

  static const struct {
    const char* src;
    const char* missing;
  } hooks[] = {
      {SRC(""), "is_a"},
      {SRC("%example 'a' .is_a = true\n"), "pick"},
      {SRC("%example 'a' .is_a = true\n%example 'b' .pick = .fail | @y\n"), NULL}, // the result of .note is ignored
  };
  for (size_t i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++) {
    ParseState ps;
    assert(_run(&ps, hooks[i].src));
    int32_t hook_id = pp_hook_without_example(&ps);
    assert(hooks[i].missing ? strcmp(symtab_get(&ps.vpa.hooks, hook_id), hooks[i].missing) == 0 : !hook_id);
    if (!hooks[i].missing) {
      assert(ps.examples[0].result == 1 && ps.examples[1].result == 6);
    }
    parse_state_free(&ps);
  }
}

int main(void) {
  printf("test_post_process:\n");
  RUN(test_inline_macros);
  RUN(test_macro_errors);
  RUN(test_tags);
  RUN(test_c_names);
  RUN(test_prefixes);
  RUN(test_random_prefixes);
  RUN(test_ll_rules);
  RUN(test_ll1);
  RUN(test_empty_leaders);
  RUN(test_scopes);
  RUN(test_recursive_trials);
  RUN(test_match_scopes);
  RUN(test_examples);
  printf("all ok\n");
  return 0;
}
