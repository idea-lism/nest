// The `nest` command: grammars in, a program that uses the generated headers out.
#include "sh.h"

#include <assert.h>
#include <stdint.h>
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

#define DIR BUILD_DIR "/nest_out"

static void _expect_error(const char* script, const char* message) {
  int exit_code = _sh(script);
  if (!exit_code || !strstr(output, message)) {
    printf("\n%s\nexpected %s\nactual (%d) %s\n", script, message, exit_code, output);
    exit(1);
  }
}

static void _write(const char* path, const char* text) {
  FILE* f = fopen(path, "wb");
  assert(f);
  fputs(text, f);
  fclose(f);
}

// --- A grammar with nested scopes, literals, tags and hooks with a state ---

static const char* LISP = "[[vpa]]\n"
                          "%ignore @space\n"
                          "%effect .check_type = @type | @name\n"
                          "%define ID /[a-z]\\w*/\n"
                          "main = {\n  *items\n  EOF .end\n}\n"
                          "*items = {\n"
                          "  *keywords\n"
                          "  list\n"
                          "  'type ' .declare_next\n"
                          "  ID .check_type\n"
                          "  /\\d+/ !/[a-z]/ @number\n"
                          "  /\\s+/ @space\n"
                          "}\n"
                          "*keywords = @{\n  \"=\"\n  \"\\\"\\\\\\n\"\n}\n"
                          "list = '(' .begin {\n  *items\n  ')' .end\n}\n"
                          "[[ll]]\n"
                          "main = item* '\"\\\\\\n'?\n"
                          "list = item* '\"\\\\\\n'?\n"
                          "item = [\n"
                          "  @name value? : pair\n"
                          "  @type\n"
                          "  @number\n"
                          "  list\n"
                          "]\n"
                          "value = '=' item\n";

// Another parser in the same program, without hooks
static const char* WORDS = "[[vpa]]\nmain = {\n  /[^ ]+/ @word\n  ' '\n  EOF .end\n}\n[[ll]]\nmain = @word+\n";

static const char* LISP_IMPL = "#define LISP_IMPLEMENTATION\n#include \"lisp.h\"\n";
static const char* WORDS_IMPL = "#define MY_WORDS_IMPLEMENTATION\n#include \"my_words.h\"\n";

static const char* USER =
    "#include \"lisp.h\"\n"
    "#include \"my_words.h\"\n"
    "#include <assert.h>\n"
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include <string.h>\n"
    "\n"
    "typedef struct {\n"
    "  const char* text;\n"
    "  int32_t types; // bit per letter: a type name\n"
    "  int32_t calls;\n"
    "  bool declares;\n"
    "} State;\n"
    "\n"
    "uint32_t lisp_hook_declare_next(void* data, LispSpan span) {\n"
    "  (void)span;\n"
    "  ((State*)data)->declares = true;\n"
    "  return 0;\n"
    "}\n"
    "\n"
    "uint32_t lisp_hook_check_type(void* data, LispSpan span) {\n"
    "  State* s = data;\n"
    "  s->calls++;\n"
    "  int32_t bit = 1 << (*lisp_slice(s->text, span).s - 'a');\n"
    "  s->types |= s->declares ? bit : 0;\n"
    "  s->declares = false;\n"
    "  return s->types & bit ? 1 : 2;\n"
    "}\n"
    "\n"
    "static int32_t save(void* data) { return ((State*)data)->types; }\n"
    "static void load(void* data, int32_t types) { ((State*)data)->types = types; }\n"
    "\n"
    "static char dump[4096];\n"
    "\n"
    "static void print(const char* text, LispSpan span) {\n"
    "  LispSlice slice = lisp_slice(text, span);\n"
    "  snprintf(dump + strlen(dump), sizeof(dump) - strlen(dump), \"%.*s \", (int)slice.size, slice.s);\n"
    "}\n"
    "\n"
    "static void print_item(const char* text, LispRef ref) {\n"
    "  LispItem item = lisp_item_get(ref);\n"
    "  if (item.is.pair) {\n"
    "    strcat(dump, \"name:\");\n"
    "    print(text, lisp_span(item.name));\n"
    "    if (!item.value.empty) {\n"
    "      strcat(dump, \"= \");\n"
    "      print_item(text, lisp_value_get(item.value).item);\n"
    "    }\n"
    "  } else if (item.is.type) {\n"
    "    strcat(dump, \"type:\");\n"
    "    print(text, lisp_span(item.type));\n"
    "  } else if (item.is.number) {\n"
    "    print(text, lisp_span(item.number));\n"
    "  } else {\n"
    "    assert(item.is.list);\n"
    "    strcat(dump, lisp_failed(item.list) ? \"failed( \" : \"( \");\n"
    "    for (LispRef r = lisp_list_get(item.list).item; !r.empty; r = lisp_next(r)) {\n"
    "      print_item(text, r);\n"
    "    }\n"
    "    strcat(dump, \") \");\n"
    "  }\n"
    "}\n"
    "\n"
    "static void expect(LispTree* tree, LispVersion version, const char* text, const char* "
    "expected) {\n"
    "  dump[0] = 0;\n"
    "  for (LispRef r = lisp_main_get(lisp_root(tree, version)).item; !r.empty; r = "
    "lisp_next(r)) {\n"
    "    print_item(text, r);\n"
    "  }\n"
    "  int32_t size;\n"
    "  LispError* errors = lisp_errors(tree, version, &size);\n"
    "  for (int32_t i = 0; i < size; i++) {\n"
    "    LispError e = errors[i];\n"
    "    const char* kind = e.kind == LispRejected ? \"rejected\" : e.kind == LispSkipped ? "
    "\"skipped\" : \"unclosed\";\n"
    "    snprintf(dump + strlen(dump), sizeof(dump) - strlen(dump), \"| %s %s in %s@%d > %s for %s %d-%d \", kind, "
    "lisp_tok_name(e.term_id), lisp_tok_name(e.scope_id), e.scope_start, e.rule ? e.rule : \"-\",\n"
    "            e.expected ? e.expected : \"-\", e.span.start, e.span.end);\n"
    "  }\n"
    "  free(errors);\n"
    "  if (strcmp(dump, expected) != 0) {\n"
    "    printf(\"on %s\\nexpected %s\\nactual   %s\\n\", text, expected, dump);\n"
    "    exit(1);\n"
    "  }\n"
    "}\n"
    "\n"
    "int main(void) {\n"
    "  assert(!lisp_ustr_new(1, \"\\xff\"));\n"
    "  const char* src = \"a=1 (type b (b c=(2))) é b (3 =)\";\n"
    "  char* text = lisp_ustr_new(strlen(src), src);\n"
    "  State state = {.text = text};\n"
    "  LispUser user = {&state, save, load};\n"
    "  LispTree* tree = lisp_tree_new();\n"
    "  LispVersion first = lisp_parse(tree, text, user);\n"
    "  const char* first_dump = \"name:a = 1 ( type:b ( type:b name:c = ( 2 ) ) ) type:b failed( ) \"\n"
    "                           \"| skipped end in main@0 > - for - 23-24 | rejected lit.= in list@27 > - for - 30-31 "
    "\";\n"
    "  expect(tree, first, text, first_dump);\n"
    "  assert(state.calls == 5);\n"
    "\n"
    "  // `2` becomes `20`: `(type b ...)` is parsed again, the last list is not\n"
    "  const char* new_src = \"a=1 (type b (b c=(20))) é b (3 =)\";\n"
    "  char* new_text = lisp_ustr_new(strlen(new_src), new_src);\n"
    "  state = (State){.text = new_text};\n"
    "  LispEdit edit = {.version = first, .replaced = {19, 19}, .inserted_size = 1};\n"
    "  LispVersion second = lisp_edit(tree, new_text, edit, user);\n"
    "  expect(tree, second, new_text,\n"
    "         \"name:a = 1 ( type:b ( type:b name:c = ( 20 ) ) ) type:b failed( ) \"\n"
    "         \"| skipped end in main@0 > - for - 24-25 | rejected lit.= in list@28 > - for - 31-32 \");\n"
    "\n"
    "  // `a` becomes `d`: no list is parsed again, but `b` is still a type\n"
    "  const char* last_src = \"d=1 (type b (b c=(20))) é b (3 =)\";\n"
    "  char* last_text = lisp_ustr_new(strlen(last_src), last_src);\n"
    "  state = (State){.text = last_text};\n"
    "  edit = (LispEdit){.version = second, .replaced = {0, 1}, .inserted_size = 1};\n"
    "  LispVersion third = lisp_edit(tree, last_text, edit, user);\n"
    "  expect(tree, third, last_text,\n"
    "         \"name:d = 1 ( type:b ( type:b name:c = ( 20 ) ) ) type:b failed( ) \"\n"
    "         \"| skipped end in main@0 > - for - 24-25 | rejected lit.= in list@28 > - for - 31-32 \");\n"
    "  assert(state.calls == 2);\n"
    "\n"
    "  expect(tree, first, text, first_dump); // undo\n"
    "  lisp_ustr_del(text);\n"
    "  lisp_ustr_del(new_text);\n"
    "  lisp_ustr_del(last_text);\n"
    "  lisp_tree_del(tree);\n"
    "\n"
    "  // names of terms\n"
    "  assert(strcmp(lisp_tok_name(LISP_TOK_NUMBER), \"number\") == 0);\n"
    "  assert(strcmp(lisp_tok_name(LISP_SCOPE_LIST), \"list\") == 0);\n"
    "  int32_t escaped = 0;\n"
    "  for (int32_t id = 1; id < LISP_SCOPE_MAIN; id++) {\n"
    "    escaped += strcmp(lisp_tok_name(id), \"lit.\\\"\\\\\\n\") == 0;\n"
    "  }\n"
    "  assert(escaped == 1);\n"
    "\n"
    "  char* words = my_words_ustr_new(6, \"ab  cd\");\n"
    "  MyWordsTree* words_tree = my_words_tree_new();\n"
    "  MyWordsRef r = my_words_main_get(my_words_root(words_tree, my_words_parse(words_tree, words, "
    "(MyWordsUser){0}))).word;\n"
    "  assert(my_words_span(r).end == 2 && my_words_span(my_words_next(r)).start == 4);\n"
    "  assert(my_words_slice(words, (MyWordsSpan){6, 6}).size == 0);\n"
    "  my_words_tree_del(words_tree);\n"
    "  my_words_ustr_del(words);\n"
    "}\n";

#define CC "${CC:-cc} -Wall -Wextra -Werror -Wpedantic -fsanitize=address,undefined "

static void test_headers(void) {
  _write(DIR "/lisp.nest", LISP);
  _write(DIR "/words.nest", WORDS);
  _write(DIR "/lisp.c", LISP_IMPL);
  _write(DIR "/words.c", WORDS_IMPL);
  _write(DIR "/user.c", USER);
  _expect_ok("cd " DIR " && ../nest c lisp.nest -p lisp && ../nest c --prefix=my_words words.nest && "
             "" CC "-std=c23 lisp.c words.c user.c -o user && ./user");
  _expect_ok("cd " DIR " && " CC "-std=c11 -O2 lisp.c words.c user.c -o user11 && ./user11");
  // only the functions of the API are visible
  _expect_ok("cd " DIR
             " && ${CC:-cc} -std=c23 -c lisp.c -o lisp.o && nm -g lisp.o | grep ' [TDSBC] ' | grep -v ' _*lisp_' "
             "> visible.txt; test ! -s visible.txt || { cat visible.txt; exit 1; }");
}

static void test_bootstrap(void) {
  // its hooks by the %example lines. test_bootstrap runs it as C.
  _expect_ok("cd " DIR
             " && ../nest p ../../../specs/bootstrap.nest < ../../../specs/bootstrap.nest | grep -c '^ *ll_rule$'");
  assert(strcmp(output, "45\n") == 0);
}

// --- nest p ---

static void _expect_output(const char* script, const char* expected) {
  _sh(script);
  if (strcmp(output, expected) != 0) {
    printf("\n%s\nexpected %s\nactual %s\n", script, expected, output);
    exit(1);
  }
}

#define HOOK_GRAMMAR(examples)                                                                                         \
  "[[vpa]]\n"                                                                                                          \
  "main = {\n"                                                                                                         \
  "  /[\\w\\{e9}]+/ &.is_type @type\n"                                                                                 \
  "  /\\w+/ !.is_known .note @other\n"                                                                                 \
  "  /\\w+/ @name\n"                                                                                                   \
  "  /[\\-=>]+/ .split\n"                                                                                              \
  "  ' '\n"                                                                                                            \
  "  EOF .end\n"                                                                                                       \
  "}\n"                                                                                                                \
  "%effect .split = @minus | @more | .fail\n" examples "[[ll]]\n"                                                      \
  "main = item*\n"                                                                                                     \
  "item = [\n  @type\n  @other\n  @name\n  @minus\n  @more\n]\n"

static void test_examples_for_hooks(void) {
  _write(DIR "/hooks.nest", HOOK_GRAMMAR("%example 'int' .is_type = true\n"
                                         "%example 'caf\\{e9}' .is_type = true\n"
                                         "%example 'x' .is_known = true\n"
                                         "%example '->' .split = @more | @minus\n"
                                         "%example '=' .split = .fail\n"));
#define RUN_HOOKS(text) "printf -- '" text "' | " DIR "/../nest p " DIR "/hooks.nest"
  _expect_output(RUN_HOOKS("int x"), "main\n  item\n    @type\n  item\n    @name\n");
  _expect_output(RUN_HOOKS("in ints"), "main\n  item\n    @other\n  item\n    @other\n");
  _expect_output(RUN_HOOKS("caf\\303\\251"), "main\n  item\n    @type\n");
  _expect_output(RUN_HOOKS("->"), "main\n  item\n    @minus\n  item\n    @more\n");    // in the order of %effect
  _expect_output(RUN_HOOKS("x -- x"), "main\n  item\n    @name\n  item\n    @name\n"); // no example: nothing happens
  _expect_error(RUN_HOOKS("x\\n ="), "2:2: token error\n");
  assert(!strstr(output, "main"));

  _write(DIR "/hooks.nest", HOOK_GRAMMAR("%example 'int' .is_type = true\n%example 'x' .is_known = true\n"));
  _expect_error(RUN_HOOKS("x"), "hook .split needs C code");
  _expect_error("printf '\\377' | " DIR "/../nest p " DIR "/words.nest", "stdin: invalid UTF-8 at byte 0");
}

// 32 effects, a hook can choose each of them: in `nest p` and in C
static void test_all_effects(void) {
  char src[4096] = "[[vpa]]\nmain = {\n  /\\w/ .pick\n  EOF .end\n}\n%effect .pick = @t0";
  char* p = src + strlen(src);
  for (int32_t i = 1; i < 32; i++) {
    p += sprintf(p, " | @t%d", i);
  }
  p += sprintf(p, "\n%%example 'a' .pick = @t0\n%%example 'b' .pick = @t30\n%%example 'c' .pick = @t31 | @t1\n"
                  "[[ll]]\nmain = item*\nitem = [\n");
  for (int32_t i = 0; i < 32; i++) {
    p += sprintf(p, "  @t%d\n", i);
  }
  sprintf(p, "]\n");
  _write(DIR "/effects.nest", src);
#define TREE_OF_ABC "main\n  item\n    @t0\n  item\n    @t30\n  item\n    @t1\n  item\n    @t31\n"
  _expect_output("printf abc | " DIR "/../nest p " DIR "/effects.nest", TREE_OF_ABC);

  _write(DIR "/effects.c", "#define FX_IMPLEMENTATION\n#define FX_MAIN\n#include \"fx.h\"\n"
                           "uint32_t fx_hook_pick(void* data, FxSpan span) {\n"
                           "  (void)data;\n"
                           "  return (uint32_t[]){UINT32_C(1), UINT32_C(1) << 30, UINT32_C(1) << 31 | 2}[span.start];\n"
                           "}\n");
  _expect_ok("cd " DIR " && ../nest c effects.nest -p fx && " CC "-std=c23 effects.c -o effects");
  _expect_output("cd " DIR " && printf abc > abc.txt && ./effects abc.txt",
                 "------\n@t0 \"a\"\n@t30 \"b\"\n@t1 \"c\"\n@t31 \"c\"\n------\n" TREE_OF_ABC);

  // the errors of <PREFIX>_MAIN
  _expect_error("cd " DIR " && ./effects", " <file>");
  _expect_error("cd " DIR " && ./effects abc.txt >&-", "stdout: ");
  _expect_error("cd " DIR " && ./effects none.txt", "none.txt: No such file");
  _expect_error("cd " DIR " && printf '\\377' > bad.txt && ./effects bad.txt", "invalid UTF-8 at byte 0");
  assert(!strstr(output, "usage"));
}

static void test_warnings(void) {
  _write(DIR "/trial.nest", "[[vpa]]\nmain = {\n  /a/ &t @a\n  /./ @b\n  EOF .end\n}\n"
                            "t = {\n  /a/ &t\n  /b/ .end\n}\n[[ll]]\nmain = item*\nitem = [\n  @a\n  @b\n]\n");
#define WARNING                                                                                                        \
  "/trial.nest:7:1: warning: the trial of scope t can start itself again, nested ones may take exponential time\n"
  _expect_ok(DIR "/../nest v " DIR "/trial.nest");
  assert(strcmp(output, DIR WARNING) == 0);
  _expect_ok("cd " DIR " && ../nest c trial.nest -p trial");
  assert(strcmp(output, &WARNING[1]) == 0);
  _expect_output("printf ab | " DIR "/../nest p " DIR "/trial.nest",
                 DIR WARNING "main\n  item\n    @a\n  item\n    @b\n");
}

// The `@b?` of the first branch has its bit in front of the one of `@d?`, chosen or not.
static void test_choices_of_other_branches(void) {
  _write(DIR "/choices.nest", "[[vpa]]\nmain = {\n  'a' @a\n  'b' @b\n  'c' @c\n  'd' @d\n  EOF .end\n}\n"
                              "[[ll]]\nmain = [\n  @a @b?\n  @c\n] @d?\n");
#define RUN_CHOICES(text) "printf " text " | " DIR "/../nest p " DIR "/choices.nest"
  _expect_output(RUN_CHOICES("cd"), "main\n  @c\n  @d\n");
  _expect_output(RUN_CHOICES("ab"), "main\n  @a\n  @b\n");
  _expect_output(RUN_CHOICES("c"), "main\n  @c\n");
}

// Scopes and rules may stand in any order.
static void test_main_is_last(void) {
  _write(DIR "/last.nest", "[[vpa]]\nlist = '(' .begin {\n  'a' @a\n  ')' .end\n}\n"
                           "main = {\n  list\n  'b' @b\n  EOF .end\n}\n[[ll]]\nlist = @a*\nmain = @b list\n");
  _write(DIR "/last.c", "#define LAST_IMPLEMENTATION\n#define LAST_MAIN\n#include \"last.h\"\n");
#define LAST_TREE "main\n  @b\n  list\n    @a\n"
  _expect_output("printf 'b(a)' | " DIR "/../nest p " DIR "/last.nest", LAST_TREE);
  _expect_ok("cd " DIR " && ../nest c last.nest -p last && " CC "-std=c23 last.c -o last");
  _expect_output("cd " DIR " && printf 'b(a)' > last.txt && ./last last.txt",
                 "------\n@b \"b\"\n  @a \"a\"\n------\n" LAST_TREE);
  _expect_error("printf '(a)' | " DIR "/../nest p " DIR "/last.nest",
                "1:1: [main]: syntax error at list, expected @b\n");
}

// The same messages from `nest p` and from <PREFIX>_MAIN: rules, literals, scopes, and lines of both positions
static void test_messages(void) {
  _write(DIR "/messages.nest",
         "[[vpa]]\n%ignore @space\n*common = {\n  /\\w/ @name\n  /\\s+/ @space\n  *ops\n  block\n  note\n}\nnote = '(' "
         ".begin {\n  /[^)]/\n  ')' .end\n}\n"
         "*ops = @{\n  '='\n  ';'\n  '\\n!\"'\n}\n"
         "main = {\n  *common\n  EOF .end\n}\nblock = '{' .begin {\n  *common\n  '}' .end\n}\n"
         "[[ll]]\nmain = stmt*\nblock = stmt*\n"
         "stmt = [\n  @name '=' value '\\n!\"'? ';'\n  block ';'\n]\nvalue = [\n  @name\n  block\n]\n");
  _write(DIR "/messages.c", "#define MSG_IMPLEMENTATION\n#define MSG_MAIN\n#include \"msg.h\"\n");
  _expect_ok("cd " DIR " && ../nest c messages.nest -p msg && " CC "-std=c23 messages.c -o messages");
  static const char* cases[][2] = {
      {"a = b c;", "1:7: [main > stmt]: syntax error at @name, expected \";\"\n"},
      {"a = ;", "1:5: [main > stmt]: syntax error at \";\", expected value\n"},
      {"a {}", "1:3: [main > stmt]: syntax error at block, expected \"=\"\n"},
      {";", "1:1: [main]: syntax error at \";\"\n"},
      {"a = b", "1:6: [main > stmt]: ends too early, expected \";\"\n"},
      {"a =\\n  {\\n x = ? };",
       "3:6: token error\n3:8: [block > stmt]: ends too early, expected value (block opened at 2:3)\n"},
      {"a =\\n!\";", "1:4: [main > stmt]: syntax error at \"\\x0a!\"\", expected value\n"},
      {"\\n{ {", "2:4: unclosed block (opened at 2:3)\n2:4: unclosed block (opened at 2:1)\n"
                 "2:4: [main > stmt]: ends too early, expected \";\"\n"},
      // a note has no rule
      {"{ (a", "1:5: unclosed note (opened at 1:3)\n1:5: unclosed block (opened at 1:1)\n"
               "1:5: [main > stmt]: ends too early, expected \";\"\n"},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char script[256];
    snprintf(script, sizeof(script), "cd " DIR " && printf '%s' > in.txt && ../nest p messages.nest < in.txt",
             cases[i][0]);
    _expect_output(script, cases[i][1]);
    _expect_output("cd " DIR " && ./messages in.txt | sed '/^------$/,$d'", cases[i][1]);
  }
}

// --- -o and - ---

static void test_output(void) {
  _write(DIR "/words.nest", WORDS);
  _write(DIR "/bad.nest", "[[vpa]]\nmain = {\n  /a/ @a @\n}\n");
  _expect_ok(
      "cd " DIR " && ../nest c words.nest -p my_words && ../nest c words.nest -p my_words -o short.h && "
      "../nest c - --output=long.h -p my_words < words.nest && ../nest c -o - -p my_words - < words.nest > stdout.h && "
      "cmp my_words.h short.h && cmp my_words.h long.h && cmp my_words.h stdout.h");
  _expect_ok(DIR "/../nest v - < " DIR "/words.nest");
  assert(strcmp(output, "") == 0);
  _expect_error(DIR "/../nest v - < " DIR "/bad.nest", "stdin:3:10: ");
  _expect_error("cd " DIR " && ../nest c bad.nest -p my_words -o short.h", "bad.nest:3:10: ");
  _expect_ok("cd " DIR " && cmp my_words.h short.h"); // it was left alone
  _expect_error("cd " DIR " && ../nest c words.nest -p my_words -o none/x.h", "none/x.h: No such file");
  _expect_error("cd " DIR " && ../nest c words.nest -p my_words -o - >&-", "-: "); // stdout is closed
  _expect_error("cd " DIR " && printf ab | ../nest p words.nest >&-", "-: ");
  _expect_error("cd " DIR " && printf a > a.txt && printf a | ../nest l a.txt >&-", "-: ");
  _expect_error("cd " DIR " && ../nest p - < words.nest", "usage:");
  _expect_error("cd " DIR " && ../nest v words.nest -o x", "usage:");
}

// scripts/test_wasm runs the output
static void test_wasm(void) {
  _write(DIR "/words.nest", WORDS);
  _write(DIR "/hook.nest", "[[vpa]]\nmain = {\n  /a/ &.b @a\n  EOF .end\n}\n[[ll]]\nmain = @a*\n");
  _expect_ok(
      "cd " DIR " && rm -f words.mjs words.d.mts words.js words.d.ts && "
      "../nest w words.nest -o words.mjs && ../nest w words.nest -o ./words.js && "
      "../nest w - --output=- < words.nest | cmp - words.mjs && cmp words.mjs words.js && cmp words.d.mts words.d.ts");
  _expect_output("cd " DIR " && head -n 1 words.mjs", "// Generated by nest, do not edit.\n");
  _expect_output("cd " DIR " && grep -c 'export interface Rules' words.d.mts", "1\n");
  _expect_error("cd " DIR " && ../nest w bad.nest -o words.mjs", "bad.nest:3:10: ");
  _expect_ok("cd " DIR " && ../nest w words.nest -o - | cmp - words.mjs"); // it was left alone
  _expect_ok("cd " DIR " && ../nest w - -o hook.mjs < hook.nest");         // its user brings the hook
  _expect_error("cd " DIR " && ../nest w words.nest -o words.wasm", "words.wasm: the output is a JS module");
  _expect_error("cd " DIR " && ../nest w words.nest -o mjs", "mjs: the output is a JS module");
  _expect_error("cd " DIR " && ../nest w words.nest -o none/x.mjs", "none/x.mjs: No such file");
  _expect_error("cd " DIR " && ../nest w words.nest -o - >&-", "-: ");
  _expect_error("cd " DIR " && mkdir -p dir.d.mts && ../nest w words.nest -o dir.mjs", "dir.d.mts: ");
  _expect_error("cd " DIR " && ../nest w words.nest", "usage:");
  _expect_error("cd " DIR " && ../nest w words.nest -o x -p words", "usage:");
}

// --- nest l ---

static void _expect_tokens(const char* defs, const char* option, const char* text, const char* expected) {
  _write(DIR "/defs.txt", defs);
  char script[512];
  snprintf(script, sizeof(script), "printf '%s' | " DIR "/../nest l %s " DIR "/defs.txt", text, option);
  _expect_output(script, expected);
}

static void test_lex(void) {
  _expect_tokens("if\n[a-z]+\n\n\\s+", "", "if iffy\\n", "1 \"if\"\n3 \" \"\n2 \"iffy\"\n3 \"\\x0a\"\n");
  _expect_tokens("a|b*c\n(xy)+\nz?w", "", "bbcaxyxyzww", "1 \"bbc\"\n1 \"a\"\n2 \"xyxy\"\n3 \"zw\"\n3 \"w\"\n");
  _expect_tokens("xa?\nyb+", "", "xaaybby", "1:3: token error\n1:7: token error\n1 \"xa\"\n2 \"ybb\"\n");
  _expect_tokens("x*y*\nz", "", "xyxz", "1 \"xy\"\n1 \"x\"\n2 \"z\"\n"); // x can't follow y
  _expect_tokens("a*\nb", "", "\\303\\251\\303\\251b\\n#", "1:1: token error\n1:4: token error\n2 \"b\"\n");
  _expect_tokens("a\n\\n", "", "a\\na#", "2:2: token error\n1 \"a\"\n2 \"\\x0a\"\n1 \"a\"\n");
  _expect_tokens("a", "-m i", "aA", "1 \"a\"\n1 \"A\"\n");
  _expect_tokens("[^a]b", "--mode=i", "cBAb", "1:3: token error\n1 \"cB\"\n");
  _expect_tokens(".", "", "\\303\\251", "1 \"\303\251\"\n");
  _expect_tokens(".", "", "\\177", "1 \"\\x7f\"\n");
  _expect_error("echo b | " DIR "/../nest l " DIR "/defs.txt", "1:2: token error"); // the exit code
  _expect_tokens("a+\r\n\r\nb", "", "aab", "1 \"aa\"\n2 \"b\"\n");                  // CRLF
  _expect_tokens("a\r\n(", "", "a", DIR "/defs.txt:2:2: expected a character, class or group\n");
  _expect_tokens("\\{41}\\/[\\/\\-]", "", "A/-", "1 \"A/-\"\n"); // the syntax of grammars
  _expect_tokens("a\n\n (a", "", "a", DIR "/defs.txt:3:4: expected ')'\n");
  _expect_tokens("a)b", "", "a", DIR "/defs.txt:1:2: expected the end of the line\n");
  _expect_tokens("a/b", "", "a", DIR "/defs.txt:1:2: a slash is written \\/\n");
  _expect_tokens("\n[a", "", "a", DIR "/defs.txt:2:3: unexpected end of input\n");
  _expect_tokens("a|", "", "a", DIR "/defs.txt:1:3: expected a character, class or group\n");
  _expect_tokens("\\{ID}", "", "a", DIR "/defs.txt:1:1: undefined fragment ID\n");
  _expect_tokens("a", "", "\\377", "stdin: invalid UTF-8 at byte 0\n");
}

// --- nest h: the documents ---

static void test_docs(void) {
  _expect_ok("(cat doc/nest_syntax.md; printf '\\n## The complete grammar of .nest files\\n\\n```nest\\n'; "
             "cat specs/bootstrap.nest; echo '```') > " DIR "/doc.md");
  _expect_ok(DIR "/../nest h syntax | cmp - " DIR "/doc.md");
  _expect_ok(DIR "/../nest h skill | cmp - doc/skill.md");
  _expect_ok(DIR "/../nest h usage | cmp - doc/usage.md");
  _expect_error(DIR "/../nest h skill >&-", "-: ");
  _expect_error(DIR "/../nest h", "usage:");
  // the grammar of the syntax works
  _expect_ok("awk '/^```nest$/ {n = 1; next} /^```/ {n = 0} n' doc/nest_syntax.md > " DIR "/doc.nest");
  _expect_output("printf 'let x = (1 + 2) * y;\\nprint \"hi\\134n\";\\n' | " DIR "/../nest p " DIR
                 "/doc.nest | grep -c @",
                 "15\n");
  // the program of the usage prints what is written there
#define BLOCK(language, path) "awk '/^```" language "$/ {n = 1; next} /^```/ {n = 0} n' doc/usage.md > " DIR path
  _expect_ok(BLOCK("nest", "/conf.nest") " && " BLOCK("c", "/conf.c"));
  _expect_ok("awk '/^```/ {n = 0} n; /^\\$ nest c/ {n = 1}' doc/usage.md > " DIR "/conf.expected");
  _expect_ok("cd " DIR " && ../nest c conf.nest -p conf && " CC
             "-std=c11 conf.c -o conf && ./conf > conf.actual && tr -d '\\r' < conf.actual | diff conf.expected -");
  _expect_ok("cd " DIR " && printf 'a = 1;' > conf.txt && "
             "${CC:-cc} -std=c11 -DCONF_IMPLEMENTATION -DCONF_MAIN -x c conf.h -o conf_main && ./conf_main conf.txt");
}

// --- examples/simple_nest ---

static void test_simple_nest(void) {
  _expect_ok("CFLAGS='-std=c23 -Wall -Wextra -Werror -fsanitize=address,undefined' NEST=$PWD/" DIR
             "/../nest examples/simple_nest/build.sh");
#define RUN_PROGRAM(text) "printf '" text "' | examples/simple_nest/main"
  _expect_output(RUN_PROGRAM("n = 5; f = 1; while (n > 1) { f = f * n; n = n - 1; }"), "n = 1\nf = 120\n");
  _expect_output(RUN_PROGRAM("a = 10 - 4 - 3; b = 2 + 3 * -(1 - 5) / 2; c = 7 %% 4 * 2;"), "a = 3\nb = 8\nc = 6\n");
  _expect_output(RUN_PROGRAM("if (1 >= 2) { a = 1; } else { b = 2; } if (3 != 2) { c = b == 2; }"), "b = 2\nc = 1\n");
  _expect_error(RUN_PROGRAM("a = 1;\\nif (a) { b = ; }\\n"), "line 2: error in block\n");
  _expect_error(RUN_PROGRAM("a = 1 / 0;"), "division by zero");
}

static void test_errors(void) {
  _write(DIR "/bad.nest", "[[vpa]]\nmain = {\n  /a/ @a\n  EOF .end\n}\n[[ll]]\nmain = @b\n");
  _expect_error("cd " DIR " && ../nest v bad.nest", "bad.nest:7:1: scope main emits @a, but its rule doesn't use it\n");
  _expect_error("cd " DIR " && ../nest c bad.nest -p bad", "bad.nest:7:1: ");
  _expect_ok("cd " DIR " && test ! -e bad.h");
  _expect_ok("cd " DIR " && ../nest v lisp.nest");
  assert(!output[0]);
  _expect_error("cd " DIR " && ../nest v none.nest", "none.nest: No such file");
  _expect_error("cd " DIR " && printf '\\377' > bad.nest && ../nest v bad.nest", "bad.nest: invalid UTF-8 at byte 0");
#ifndef _WIN32
  _expect_ok("cd " DIR " && cat lisp.nest | ../nest v /dev/stdin"); // a pipe
  _expect_error("cd " DIR " && ../nest v .", ".: Is a directory");
#endif
  _expect_error("cd " DIR " && ../nest c lisp.nest", "usage:");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p", "usage:");
  _expect_error("cd " DIR " && ../nest x lisp.nest", "usage:");
  _expect_error("cd " DIR " && ../nest", "usage:");
  _expect_error("cd " DIR " && ../nest p lisp.nest -p lisp", "usage:");
  _expect_error("cd " DIR " && ../nest v lisp.nest -m i", "usage:");
  _expect_error("cd " DIR " && ../nest l defs.txt -m b", "usage:");
  _expect_error("cd " DIR " && ../nest h x", "usage:");
  _expect_error("cd " DIR " && ../nest l none.txt", "none.txt: No such file");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p 1a", "prefix must be");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p a-b", "prefix must be");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p ''", "prefix must be");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p tree", "prefix name reserved");
#define P16 "abcdefghijklmnop"
  _expect_ok("cd " DIR " && ../nest c words.nest -p " P16 P16 P16 P16);
  _expect_error("cd " DIR " && ../nest c words.nest -p " P16 P16 P16 P16 "q", "prefix must be");
}

int main(void) {
  printf("test_nest:\n");
  _expect_ok("rm -rf " DIR " && mkdir -p " DIR);
  RUN(test_headers);
  RUN(test_bootstrap);
  RUN(test_examples_for_hooks);
  RUN(test_all_effects);
  RUN(test_warnings);
  RUN(test_choices_of_other_branches);
  RUN(test_main_is_last);
  RUN(test_messages);
  RUN(test_output);
  RUN(test_wasm);
  RUN(test_lex);
  RUN(test_docs);
  RUN(test_simple_nest);
  RUN(test_errors);
  printf("all ok\n");
  return 0;
}
