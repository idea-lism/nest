#include "../src/aut_gen.h"
#include "../src/darray.h"
#include "../src/parse.h"
#include "../src/re.h"
#include "../src/ustr.h"
#include "aut_gen_runtime.h"

#include <assert.h>
#include <mir-gen.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

static bool _parse(ParseState* ps, const char* src, size_t size) {
  char* s = ustr_new(size, src);
  bool ok = parse_nest(ps, s);
  ustr_del(s);
  return ok;
}

// --- Dump all of a ParseState ---

typedef struct {
  char text[8192];
  size_t size;
} Text;

__attribute__((format(printf, 2, 3))) static void _print(Text* t, const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  t->size += (size_t)vsnprintf(t->text + t->size, sizeof(t->text) - t->size, fmt, args);
  va_end(args);
  assert(t->size < sizeof(t->text));
}

static void _dump_re(Text* t, ReIr re) {
  static const char* ops[] = {
      [RE_IR_RANGE_BEGIN] = "[",      [RE_IR_RANGE_END] = "]",        [RE_IR_RANGE_NEG] = "^",
      [RE_IR_RANGE_IC] = "i",         [RE_IR_APPEND_GROUP_S] = "\\s", [RE_IR_APPEND_GROUP_W] = "\\w",
      [RE_IR_APPEND_GROUP_D] = "\\d", [RE_IR_APPEND_GROUP_H] = "\\h", [RE_IR_APPEND_GROUP_DOT] = ".",
      [RE_IR_LPAREN] = "(",           [RE_IR_RPAREN] = ")",           [RE_IR_FORK] = "|",
      [RE_IR_LOOP_BACK] = "+",
  };
  _print(t, " /");
  for (size_t i = 0; i < darray_size(re); i++) {
    ReIrOp op = re[i];
    if (op.kind == RE_IR_FRAG_REF) {
      _print(t, "{%d}", op.start);
    } else if (op.kind != RE_IR_APPEND_CH && op.kind != RE_IR_APPEND_CH_IC) {
      _print(t, "%s", ops[op.kind]);
    } else if (op.start == op.end) {
      _print(t, op.start > 32 && op.start < 127 ? "%c" : "<%x>", op.start);
    } else {
      _print(t, "%c-%c", op.start, op.end);
    }
    if (op.kind == RE_IR_APPEND_CH_IC) {
      _print(t, "~");
    }
  }
  _print(t, "/");
}

static void _dump_actions(Text* t, ParseState* ps, VpaActionUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    _print(t, units[i] > 0 ? " @%s" : " .%s",
           units[i] > 0 ? symtab_get(&ps->vpa.tokens, units[i]) : symtab_get(&ps->vpa.hooks, -units[i]));
  }
}

static void _dump_unit(Text* t, ParseState* ps, VpaUnit* unit) {
  _print(t, "%d:%d", unit->source_line, unit->source_col);
  if (unit->kind == VPA_CALL) {
    _print(t, " call %d", unit->call_scope_id);
  } else if (unit->kind == VPA_MACRO_REF) {
    _print(t, " %s", unit->macro_name);
  } else if (unit->kind == VPA_EOF) {
    _print(t, " EOF");
  } else {
    _dump_re(t, unit->re);
  }
  if (unit->lookahead.kind) {
    _print(t, unit->lookahead.kind == VPA_LOOKAHEAD_POSITIVE ? " &" : " !");
    if (unit->lookahead.scope_id) {
      _print(t, "%d", unit->lookahead.scope_id);
    } else if (unit->lookahead.hook_id) {
      _print(t, ".%s", symtab_get(&ps->vpa.hooks, unit->lookahead.hook_id));
    } else {
      _dump_re(t, unit->lookahead.re);
    }
  }
  _dump_actions(t, ps, unit->action_units);
  _print(t, "\n");
}

static void _dump_symbol(Text* t, ParseState* ps, LlSymbol symbol) {
  int32_t token_size = (int32_t)symtab_count(&ps->vpa.tokens);
  if (symbol < 0) {
    _print(t, "%s", ps->ll_rules[-symbol - 1].name);
  } else if (symbol > token_size) {
    _print(t, "scope%d", symbol);
  } else {
    _print(t, bitset_contains(ps->literals, (uint32_t)symbol) ? "'%s'" : "@%s", symtab_get(&ps->vpa.tokens, symbol));
  }
}

static void _dump_units(Text* t, ParseState* ps, LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    _print(t, " ");
    if (unit->branches) {
      _print(t, "[");
      for (size_t j = 0; j < darray_size(unit->branches); j++) {
        _dump_units(t, ps, unit->branches[j].units);
        int32_t tag_id = unit->branches[j].tag_id;
        _print(t, " :%s;", tag_id ? symtab_get(&ps->tags, tag_id) : "");
      }
      _print(t, "]");
    } else {
      _dump_symbol(t, ps, unit->symbol);
    }
    _print(t, "%s", (const char*[]){"", "?", "*", "+"}[unit->multiplier]);
    if (unit->separator) {
      _print(t, "<");
      _dump_symbol(t, ps, unit->separator);
      _print(t, ">");
    }
  }
}

static const char* _dump(ParseState* ps) {
  static Text t;
  t.size = 0;
  for (size_t i = 0; i < symtab_count(&ps->vpa.ignore_names); i++) {
    _print(&t, "ignore %s\n", symtab_get(&ps->vpa.ignore_names, (int32_t)i));
  }
  for (size_t i = 0; i < darray_size(ps->vpa.effect_decls); i++) {
    _print(&t, "effect .%s =", symtab_get(&ps->vpa.hooks, ps->vpa.effect_decls[i].hook_id));
    _dump_actions(&t, ps, ps->vpa.effect_decls[i].effects);
    _print(&t, "\n");
  }
  for (size_t i = 0; i < darray_size(ps->examples); i++) {
    HookExample* e = &ps->examples[i];
    _print(&t, "example %d:%d '%.*s' .%s =", e->source_line, e->source_col, (int)darray_size(e->text), e->text,
           symtab_get(&ps->vpa.hooks, e->hook_id));
    if (e->effects) {
      _dump_actions(&t, ps, e->effects);
    } else {
      _print(&t, " true");
    }
    _print(&t, "\n");
  }
  for (size_t i = 0; i < darray_size(ps->vpa.re_frags); i++) {
    _print(&t, "define %d", (int32_t)i);
    _dump_re(&t, ps->vpa.re_frags[i]);
    _print(&t, "\n");
  }
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaScope* scope = &ps->vpa.scopes[i];
    _print(&t, "%d:%d %s %d ", scope->source_line, scope->source_col, scope->name, scope->scope_id);
    _dump_unit(&t, ps, &scope->leader);
    for (size_t j = 0; j < darray_size(scope->children); j++) {
      _print(&t, "  ");
      _dump_unit(&t, ps, &scope->children[j]);
    }
  }
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    LlRule* rule = &ps->ll_rules[i];
    _print(&t, "%d:%d %s %d =", rule->source_line, rule->source_col, rule->name, rule->scope_id);
    _dump_units(&t, ps, rule->units);
    _print(&t, rule->is_sorry ? " sorry\n" : "\n");
  }
  return t.text;
}

static void _expect_dump(const char* src, const char* expected) {
  ParseState ps;
  if (!_parse(&ps, src, strlen(src))) {
    printf("\n%s\n%s\n", src, ps.error);
    exit(1);
  }
  const char* actual = _dump(&ps);
  if (strcmp(actual, expected) != 0) {
    printf("\n%s\nexpected\n%s\nactual\n%s\n", src, expected, actual);
    exit(1);
  }
  parse_state_free(&ps);
}

// The same with \r\n
static void _expect(const char* src, const char* expected) {
  _expect_dump(src, expected);
  char crlf[4096];
  size_t size = 0;
  for (const char* c = src; *c; c++) {
    assert(size + 3 < sizeof(crlf));
    if (*c == '\n') {
      crlf[size++] = '\r';
    }
    crlf[size++] = *c;
  }
  crlf[size] = '\0';
  _expect_dump(crlf, expected);
}

static void test_vpa(void) {
  _expect("# comment\n"
          "\n"
          "  [[vpa]]\n"
          "%ignore @comment @space\n"
          "%effect .check = @char | .end\n"
          "%define ID /[a-z_]\\w*/ # used before and after\n"
          "\n"
          "main = {\n"
          "  s\n"
          "  *noise\n"
          "  EOF .end\n"
          "}\n"
          "*noise = {\n"
          "  /#[^\\n]*/ @comment\n"
          "\n"
          "  # nothing here\n"
          "  \" \" @space\n"
          "}\n"
          "*ops = @{\n"
          "  \"+\"\n"
          "  '\"\\n\\{4e2d}é'\n"
          "}\n"
          "s = ID .count .begin {\n"
          "  \"\" &/x/ .fail\n"
          "  /a/ !\"b\" @a .check\n"
          "  ID &.check @id @a\n"
          "  ID !ID\n"
          "  *ops\n"
          "  s\n"
          "  '}' .end\n"
          "}\n"
          "bare = '\\'' &main .begin\n"
          "%example 'a\\{e9}\\\"' .check = .end | @char # escapes\n"
          "%example \"\" .is_type = true\n"
          "[[ll]]\n"
          "main = s\n"
          "s = @a*\n",
          "ignore comment\nignore space\n"
          "effect .check = @char .end\n"
          "example 33:21 'aé\"' .check = .end @char\n"
          "example 34:13 '' .is_type = true\n"
          "define 0 /([a-z_]([\\w]+|))/\n"
          // 7 tokens, so scopes begin at 8. Macros have none.
          "8:1 main 8 8:8 //\n"
          "  9:3 call 9\n"
          "  10:3 *noise\n"
          "  11:3 EOF .end\n"
          "13:1 *noise 0 0:0 //\n"
          "  14:3 /(#([<a>^]+|))/ @comment\n"
          "  17:3 /<20>/ @space\n"
          "19:1 *ops 0 0:0 //\n"
          "  20:3 /+/ @lit.+\n"
          "  21:3 /\"<a><4e2d><e9>/ @lit.\"\n中é\n"
          "23:1 s 9 23:5 /{0}/ .count .begin\n"
          "  24:3 // & /(x)/ .fail\n"
          "  25:3 /(a)/ ! /b/ @a .check\n"
          "  26:3 /{0}/ &.check @id @a\n"
          "  27:3 /{0}/ ! /{0}/\n"
          "  28:3 *ops\n"
          "  29:3 call 9\n"
          "  30:3 /}/ .end\n"
          "32:1 bare 10 32:8 /'/ &8 .begin\n"
          "36:1 main 8 = scope9\n"
          "37:1 s 9 = @a*\n");
}

static void test_ll(void) {
  _expect("[[vpa]]\n"
          "main = {\n"
          "  s\n"
          "}\n"
          "s = /x/ .begin {\n"
          "  /y/ @y .end\n"
          "}\n"
          "[[ll]]\n"
          "\n"
          "main = a s? [ # comment\n"
          "\n"
          "  @y+<\",\"> a : first\n"
          "  @z*<a>\n"
          "\n"
          "  : last\n"
          "] @y [\n"
          "  sorry_too\n"
          "] a+ # more\n"
          "\n"
          "s = sorry\n"
          "a = @z '\\{,}'\n"
          "sorry_too = @y?",
          "2:1 main 5 2:8 //\n"
          "  3:3 call 6\n"
          "5:1 s 6 5:5 /(x)/ .begin\n"
          "  6:3 /(y)/ @y .end\n"
          "10:1 main 5 = a scope6? [ @y+<'lit.,'> a :first; @z*<a> :; :last;] @y [ sorry_too :;] a+\n"
          "20:1 s 6 = sorry\n"
          "21:1 a 0 = @z 'lit.{,}'\n"
          "22:1 sorry_too 0 = @y?\n");
}

// The same as line breaks, everywhere but in regexps, strings and comments.
static void test_commas(void) {
  _expect("[[vpa]]\n"
          "%ignore @s, main = {, /[,]/ @a, \",\" @b,,EOF .end }, *m = @{ \"x\", \"y\" } # a, b\n"
          "[[ll]]\n"
          "main = c [@a, @b : t, 'x' : u] [,@a,] , c = @a+",
          "ignore s\n"
          "2:13 main 5 2:20 //\n"
          "  2:23 /([,])/ @a\n"
          "  2:33 /,/ @b\n"
          "  2:41 EOF .end\n"
          "2:53 *m 0 0:0 //\n"
          "  2:61 /x/ @lit.x\n"
          "  2:66 /y/ @lit.y\n"
          "4:1 main 5 = c [ @a :; @b :t; 'lit.x' :u;] [ @a :;]\n"
          "4:41 c 0 = @a+\n");
}

// Used in one order, defined in the other one
static void test_fragment_order(void) {
  _expect("[[vpa]]\nmain = {\n  ID @a\n  WS @b\n}\n%define WS /w/\n%define ID /i/\n[[ll]]\nmain = @a @b\n",
          "define 0 /(i)/\ndefine 1 /(w)/\n"
          "2:1 main 3 2:8 //\n  3:3 /{0}/ @a\n  4:3 /{1}/ @b\n"
          "9:1 main 3 = @a @b\n");
}

// --- Regexps: what they match ---

// Size of the longest match in codepoints, -1 = none
static int32_t _match(const char* matcher, const char* text) {
  Text src = {0};
  _print(&src, "[[vpa]]\n%%define ID /[a-z_]\\w*/\n%%define TWO /x|yy/\nmain = {\n%s\n}\n[[ll]]\nmain = @a\n", matcher);
  ParseState ps;
  if (!_parse(&ps, src.text, src.size)) {
    printf("\n%s: %s\n", matcher, ps.error);
    exit(1);
  }
  Aut* aut = aut_new();
  Re* re = re_new(aut);
  re_ir_exec(re, ps.vpa.scopes[0].children[0].re, ps.vpa.re_frags);
  re_action(re, 1);
  aut_optimize(aut);
  MIR_context_t ctx = MIR_init();
  MIR_gen_init(ctx);
  MIR_module_t module = MIR_new_module(ctx, "m");
  MIR_item_t scan = aut_gen(ctx, &(AutInput){.aut = aut}, 1, "scan");
  MIR_finish_module(ctx);
  MIR_load_module(ctx, module);
  MIR_load_external(ctx, "lex_next", (void*)lex_next);
  MIR_load_external(ctx, "lex_accept", (void*)lex_accept);
  MIR_load_external(ctx, "lex_holds", (void*)lex_holds);
  MIR_load_external(ctx, "lex_retreat", (void*)lex_retreat);
  MIR_link(ctx, MIR_set_gen_interface, NULL);

  int32_t input[32];
  char* s = ustr_new(strlen(text), text);
  RtLexer lexer = {.input = input, .size = ustr_size(s)};
  for (int32_t i = 0; i < lexer.size; i++) {
    input[i] = ustr_cp_at(s, i);
  }
  int64_t action_id = ((int64_t (*)(int64_t, int64_t))MIR_gen(ctx, scan))((int64_t)&lexer, 0);

  ustr_del(s);
  MIR_gen_finish(ctx);
  MIR_finish(ctx);
  re_del(re);
  aut_del(aut);
  parse_state_free(&ps);
  return action_id ? lexer.end : -1;
}

static void test_regexps(void) {
  static const struct {
    const char* matcher;
    const char* text;
    int32_t size;
  } cases[] = {
      {"/ab|c/", "abc", 2},
      {"/ab|c/", "c", 1},
      {"/ab|c/", "ac", -1},
      {"/a+b?c*/", "aabccd", 5},
      {"/a+b?c*/", "b", -1},
      {"/a*b*/", "aabba", 4},
      {"/(ab|c)+d/", "abcabd", 6},
      {"/(ab|c)+d/", "d", -1},
      {"/a+|b/", "ab", 1}, // the loop does not reach the other branch
      {"/x(a*|b)y/", "xaay", 4},
      {"/x(a*|b)y/", "xaby", -1},
      {"/((a?b)*c)?/", "abbc", 4},
      {"/a./", "a\n", -1},
      {"/a./", "aé", 2},
      {"/\\w+/", "aZ_0-", 4},
      {"/\\s+/", " \t\n\ra", 4},
      {"/\\d+/", "019a", 3},
      {"/\\h+/", "09afAFg", 6},
      {"/[a-cx]+/", "abcxd", 4},
      {"/[^a-c]+/", "xé\nb", 3},
      {"/[^\\s{}]+/", "aé ", 2},
      {"/[\\d\\-a-b]+/", "0-b9c", 4},
      {"/[\\w\\h]+/", "z_\\", 2},
      {"/[^\\n]+/", "ab\nc", 2},
      {"/[\\]\\-\\/\\\\]+/", "]-/\\a", 4},
      {"/[.*+?()|{}\"]+/", ".*+?()|{}\"", 10},
      {"/[\\{41}-\\{43}\\n]+/", "ABC\nD", 4},
      {"/\\{e9}\\{4E2D}/", "é中", 2},
      {"/\\n\\t\\/\\.\\\\/", "\n\t/.\\", 5},
      {"/{\"}/", "{\"}", 3},
      {"/a/", "A", -1},
      {"i/aé[b-c]Z/", "AéCz", 4},
      {"i/[^a]+/", "bcA", 2},
      {"i/[acx-z]+/", "aCAcYb", 5},
      {"i/[^ac]+/", "bBC", 2},
      {"/a|[^\\{0}-\\{10FFFF}]/", "a", 1},
      {"/[^\\{0}-\\{10FFFF}]/", "a", -1}, // matches nothing
      {"/\\{ID}-/", "a1-", 3},
      {"/\\{TWO}z/", "yyz", 3}, // the union stays inside
      {"/\\{TWO}z/", "x", -1},
      {"/(\\{TWO})+/", "xyyx", 4},
      {"TWO", "yy", 2},
      {"'a|b.\\n\\''", "a|b.\n'", 6},
      {"\"[\\{61}']\"", "[a']", 4},
      {"'\\{61'", "{61", 3}, // only an escaped brace
      {"\"\"", "a", 0},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    int32_t size = _match(cases[i].matcher, cases[i].text);
    if (size != cases[i].size) {
      printf("\n%s on %s: expected %d, got %d\n", cases[i].matcher, cases[i].text, cases[i].size, size);
      exit(1);
    }
  }
}

// --- Errors ---

#define LL "\n[[ll]]\nmain = @a"
#define VPA "[[vpa]]\nmain = {\n  EOF .end\n}\n[[ll]]\n"

#define A4 "@a | @a | @a | @a | "
#define A16 A4 A4 A4 A4

static void test_errors(void) {
  static const struct {
    const char* src;
    const char* error;
  } cases[] = {
      // sections
      {"", "1:1: expected a [[vpa]] line"},
      {"hello", "1:1: unexpected 'h'"},
      {"\n [[ll]]\nmain = @a", "2:2: expected a [[vpa]] line"},
      {"[[vpa]] main = {", "1:1: unexpected '['"},
      {"[[vpa]]\n", "2:1: unexpected end of input"},
      {"[[vpa]]\n[[ll]]\nmain = @a", "2:1: expected a rule, *macro, %ignore, %effect, %define or %example"},
      {"[[vpa]]\na = /x/", "2:8: unexpected end of input"},
      {"[[vpa]]\na = /x/\n[[ll]] x", "3:1: unexpected '['"},
      {"[[vpa]]\na = /x/\n[[ll]]\n", "4:1: expected a rule name"},
      // regexps
      {"[[vpa]]\na = /[a-]/" LL, "2:9: expected the end of the range, a plain - is written \\-"},
      {"[[vpa]]\na = /[-a]/" LL, "2:7: expected a character, a plain - is written \\-"},
      {"[[vpa]]\na = /[a-\\w]/" LL, "2:9: expected the end of the range, a plain - is written \\-"},
      {"[[vpa]]\na = /[\\w-z]/" LL, "2:9: expected a character, a plain - is written \\-"},
      {"[[vpa]]\na = /[c-a]/" LL, "2:9: the range ends before it starts"},
      {"[[vpa]]\na = /[]/" LL, "2:7: expected a character, a plain - is written \\-"},
      {"[[vpa]]\na = /[a/" LL, "2:8: expected ']', a slash is written \\/"},
      {"[[vpa]]\na = //" LL, "2:6: expected a character, class or group"},
      {"[[vpa]]\na = /é(中|)/" LL, "2:10: expected a character, class or group"},
      {"[[vpa]]\na = /(a/" LL, "2:8: expected ')'"},
      {"[[vpa]]\na = /a)/" LL, "2:7: expected '/'"},
      {"[[vpa]]\na = /a**/" LL, "2:8: expected '/'"},
      {"[[vpa]]\na = /a" LL, "2:7: unexpected line break"},
      {"[[vpa]]\na = /[a\n]/" LL, "2:8: unexpected line break"},
      {"[[vpa]]\na = /a\\\n/" LL, "2:8: unexpected line break"},
      {"[[vpa]]\na = 'a" LL, "2:7: unexpected line break"},
      {"[[vpa]]\na = 'a", "2:7: unexpected end of input"},
      {"[[vpa]]\na = /a\\", "2:8: unexpected end of input"},
      {"[[vpa]]\na = /\\{}/" LL, "2:6: expected a fragment name or a codepoint in \\{...}"},
      {"[[vpa]]\na = /\\{41/" LL, "2:6: expected a fragment name or a codepoint in \\{...}"},
      {"[[vpa]]\na = /\\{Id x}/" LL, "2:6: expected a fragment name or a codepoint in \\{...}"},
      {"[[vpa]]\na = /\\{110000}/" LL, "2:6: codepoint \\{110000} is above \\{10FFFF}"},
      {"[[vpa]]\na = /\\{100000041}/" LL, "2:6: codepoint \\{100000041} is above \\{10FFFF}"},
      {"[[vpa]]\na = b/x/" LL, "2:5: binary regexps are not supported yet"},
      {"[[vpa]]\n%define ID ib/x/" LL, "2:12: binary regexps are not supported yet"},
      {"[[vpa]]\na = bb/x/" LL, "2:5: expected a regexp, string, fragment, EOF or scope"},
      // lines
      {"[[vpa]]\nmain = {}" LL, "2:9: expected a regexp, string, fragment, EOF, scope or *macro"},
      {"[[vpa]]\nmain = {\n  /a/ @a", "3:9: unexpected end of input"},
      {"[[vpa]]\nmain = {\n  /a/ @a /b/\n}" LL, "3:10: expected a line break or ','"},
      {"[[vpa]]\nmain = {\n  *a @a\n}" LL, "3:6: expected a line break or ','"},
      {"[[vpa]]\nmain = {\n  a &/x/\n}" LL, "3:5: expected a line break or ','"},
      {"[[vpa]]\nmain = {\n  /a/ &.end\n}" LL, "3:8: expected a user hook"},
      {"[[vpa]]\nmain = {\n  /a/ &x\n}" LL, "3:3: undefined scope x"},
      {"[[vpa]]\nmain = /a/ !x .begin" LL, "2:8: undefined scope x"},
      {"[[vpa]]\nmain = {\n  /a/ ! @a\n}" LL, "3:9: expected a user hook"},
      {"[[vpa]]\n*a = @{\n  /x/\n}" LL, "3:3: expected a string"},
      {"[[vpa]]\n*a = @{\n  \"x\" @a\n}" LL, "3:7: expected a line break or ','"},
      {"[[vpa]]\n*a = @{\n  \"x\\{0}\"\n}" LL, "3:5: a literal can't contain \\{0}"},
      {"[[vpa]]\n*a = /x/" LL, "2:6: expected '{' or '@{'"},
      {"[[vpa]]\nmain = {\n  /a/ @a\n[[ll]]\nmain = @a", "4:1: unexpected '['"},
      {"[[vpa]]\na /x/" LL, "2:3: expected '='"},
      {"[[vpa]]\na = @a" LL, "2:5: expected a regexp, string, fragment, EOF or scope"},
      {"[[vpa]]\na = /x/\n}" LL, "3:1: unexpected '}'"},
      {"[[vpa]]\n%ignore a" LL, "2:9: expected a @token"},
      {"[[vpa]]\n%effect .end = @a" LL, "2:9: expected a user hook"},
      {"[[vpa]]\n%effect .a = .b(" LL, "2:14: expected a @token, .begin, .end or .fail"},
      {"[[vpa]]\n%effect .a = @a | .b" LL, "2:19: expected a @token, .begin, .end or .fail"},
      {"[[vpa]]\n%effect .a = @a |" LL, "2:18: expected a @token, .begin, .end or .fail"},
      {"[[vpa]]\n%effect .a = @a\n%effect .a = @b" LL, "3:9: the effects of .a are already defined"},
      {"[[vpa]]\n%effect .a = " A16 A16 "@a" LL, "2:9: hook .a has 33 effects, at most 32 are allowed"},
      // names in C: TOK_FOOBAR
      {"[[vpa]]\nmain = {\n  /a/ @fooBar\n  /b/ @foobar\n}" LL,
       "4:7: @foobar and @fooBar have the same name in C, rename one"},
      {"[[vpa]]\n%effect .h = @xy | @xY" LL, "2:20: @xY and @xy have the same name in C, rename one"},
      {"[[vpa]]\nmain = {\n  /a/ @ab\n}\n[[ll]]\nmain = @aB", "6:8: @aB and @ab have the same name in C, rename one"},
      {"[[vpa]]\nmain = {\n  true\n}" LL, "3:3: undefined scope true"},
      {"[[vpa]]\n%example .a = true" LL, "2:10: expected a string"},
      {"[[vpa]]\n%example /a/ .a = true" LL, "2:10: expected a string"},
      {"[[vpa]]\n%example 'a' .end = true" LL, "2:14: expected a user hook"},
      {"[[vpa]]\n%example 'a' .a true" LL, "2:17: expected '='"},
      {"[[vpa]]\n%example 'a' .a = false" LL, "2:19: expected true, a @token, .begin, .end or .fail"},
      {"[[vpa]]\n%example 'a' .a = truex" LL, "2:19: expected true, a @token, .begin, .end or .fail"},
      {"[[vpa]]\n%example 'a' .a = @a | true" LL, "2:24: expected true, a @token, .begin, .end or .fail"},
      {"[[vpa]]\n%example 'a' .a = true | @a" LL, "2:24: expected a line break or ','"},
      {"[[vpa]]\n%define ADD /x/" LL, "2:9: \\{ADD} is a codepoint, take another name"},
      {"[[vpa]]\n%define EOF /x/" LL, "2:9: expected a fragment name"},
      {"[[vpa]]\n%define ID 'x'" LL, "2:12: expected a regexp"},
      {"[[vpa]]\n%define ID /x/\n%define ID /y/" LL, "3:9: fragment ID is already defined"},
      // rules
      {VPA "main", "6:5: expected '='"},
      {VPA "main =", "6:7: expected a rule, @token or string"},
      {VPA "main = @a )", "6:11: unexpected ')'"},
      {VPA "main = @a ]", "6:11: unexpected ']'"},
      {VPA "main = @a*?", "6:11: expected a line break or ','"},
      {VPA "main = @a?<@b>", "6:11: expected a line break or ','"},
      {VPA "main = @a+<@b*>", "6:14: expected '>'"},
      {VPA "main = @a sorry", "6:11: expected a line break or ','"},
      {VPA "main = [\n@a", "7:3: unexpected end of input"},
      {VPA "main = []", "6:9: expected a rule, @token or string"},
      {VPA "main = [\n[\n@a\n]\n]", "7:1: expected a rule, @token or string"},
      {VPA "main = [\n@a :\nb\n]", "7:4: expected a tag name behind ':'"},
      {VPA "main = [\n@a : b c\n]", "7:8: expected a line break or ','"},
      {VPA "main = [\n@a : b : c\n]", "7:8: expected a line break or ','"},
      {VPA "main = [\n@a\n]?", "8:2: expected a line break or ','"},
      // names
      {"[[vpa]]\nmain = {\n  /a/ @a\n  b\n}\n*b = {\n  EOF\n}" LL, "4:3: undefined scope b"},
      {"[[vpa]]\nmain = {\n  /a\\{ID}/ @a\n}" LL, "3:5: undefined fragment ID"},
      {"[[vpa]]\nmain = {\n  /a/ & ID\n}" LL, "3:9: undefined fragment ID"},
      {VPA "main = [\n  sorry\n]", "7:3: undefined rule sorry"},
      {"[[vpa]]\na = EOFX" LL, "2:5: undefined fragment EOFX"},
      {"[[vpa]]\na = ID" LL, "2:5: undefined fragment ID"},
      {"[[vpa]]\n%define ID /\\{Y}/\n%define Y /a\\{ID}/" LL, "2:13: recursive fragment Y"},
      {VPA "main = @a a", "6:11: undefined rule a"},
      {VPA "main = @a+<a>", "6:8: undefined rule a"},
      {VPA "main = [\n  @a b\n]", "7:6: undefined rule b"},
      {"[[vpa]]\na = /x/\n[[ll]]\nmain = a", "4:8: undefined rule a"}, // a scope without a rule is no term
  };
  int32_t failed = 0;
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    ParseState ps;
    bool ok = _parse(&ps, cases[i].src, strlen(cases[i].src));
    if (ok || strcmp(ps.error, cases[i].error) != 0) {
      printf("\n%s\nexpected %s\nactual   %s\n", cases[i].src, cases[i].error, ps.error);
      failed++;
    }
    parse_state_free(&ps);
  }
  assert(!failed);
}

// Calls mean the first one, post_process reports it.
static void test_repeated_names(void) {
  const char* src = "[[vpa]]\nmain = {\n  a\n}\na = /x/\na = /y/\n[[ll]]\nmain = b\nb = @x\nb = @y\n";
  ParseState ps;
  assert(_parse(&ps, src, strlen(src)));
  VpaScope* scopes = ps.vpa.scopes;
  assert(darray_size(scopes) == 3 && scopes[1].scope_id != scopes[2].scope_id);
  assert(scopes[0].children[0].call_scope_id == scopes[1].scope_id);
  assert(darray_size(ps.ll_rules) == 3 && ps.ll_rules[0].units[0].symbol == -2);
  parse_state_free(&ps);
}

// --- specs/bootstrap.nest ---

static char* _read_bootstrap(size_t* size) {
  FILE* f = fopen("specs/bootstrap.nest", "r");
  assert(f);
  char* text = malloc(1 << 20);
  *size = fread(text, 1, 1 << 20, f);
  fclose(f);
  return text;
}

static void test_bootstrap(void) {
  size_t size;
  char* text = _read_bootstrap(&size);
  ParseState ps;
  if (!_parse(&ps, text, size)) {
    printf("\n%s\n", ps.error);
    exit(1);
  }
  LlError error;
  LlTable* table = ll_compile(ps.ll_rules, &error);
  if (!table) {
    printf("\n%d:%d: grammar error %d in rule %s\n", error.source_line, error.source_col, error.kind,
           ps.ll_rules[error.rule_id - 1].name);
    exit(1);
  }
  int32_t macro_size = 0;
  int32_t scope_size = 0; // with a rule
  for (size_t i = 0; i < darray_size(ps.vpa.scopes); i++) {
    macro_size += ps.vpa.scopes[i].is_macro;
  }
  for (size_t i = 0; i < darray_size(ps.ll_rules); i++) {
    scope_size += ps.ll_rules[i].scope_id != 0;
  }
  printf("(%d scopes, %d macros, %d rules, %d of them scopes) ", (int)darray_size(ps.vpa.scopes) - macro_size,
         macro_size, (int)darray_size(ps.ll_rules), scope_size);
  ll_table_del(table);
  parse_state_free(&ps);
  free(text);
}

// Cut off anywhere, or one character changed: it ends, and errors are at a place in the source.
static void test_damaged(void) {
  size_t size;
  char* text = _read_bootstrap(&size);
  int32_t line_size = 1;
  for (size_t i = 0; i < size; i++) {
    line_size += text[i] == '\n';
  }
  int32_t failed = 0;
  int32_t count = 0;
  for (size_t at = 0; at < size; at += 3) {
    const char replacement = "\n/[]{}\"\\-@.:=x"[at / 3 % 14];
    char original = text[at];
    for (int32_t is_cut = 0; is_cut < 2; is_cut++) {
      text[at] = is_cut ? original : replacement;
      ParseState ps;
      bool ok = _parse(&ps, text, is_cut ? at : size);
      int32_t line = 1;
      int32_t col = 1;
      assert(ok == !ps.error[0] && (ok || sscanf(ps.error, "%d:%d: ", &line, &col) == 2));
      assert(line >= 1 && line <= line_size + 1 && col >= 1 && col <= 200);
      failed += !ok;
      count++;
      parse_state_free(&ps);
    }
  }
  printf("(%d of %d rejected) ", failed, count);
  assert(failed > count / 2 && failed < count);
  free(text);
}

int main(void) {
  printf("test_parse:\n");
  RUN(test_vpa);
  RUN(test_ll);
  RUN(test_fragment_order);
  RUN(test_commas);
  RUN(test_regexps);
  RUN(test_errors);
  RUN(test_repeated_names);
  RUN(test_bootstrap);
  RUN(test_damaged);
  printf("all ok\n");
  return 0;
}
