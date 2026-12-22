// The `nest` command: grammars in, a program that uses the generated headers out.
#include "../build/subprocess.h"

#include <assert.h>
#include <stdarg.h>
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

static char output[65536]; // of the last command

// In DIR. Returns the exit code.
static int _sh(const char* script) {
  const char* command[] = {"/bin/sh", "-c", script, NULL};
  struct subprocess_s proc;
  assert(subprocess_create(command,
                           subprocess_option_inherit_environment | subprocess_option_search_user_path |
                               subprocess_option_combined_stdout_stderr,
                           &proc) == 0);
  size_t size = fread(output, 1, sizeof(output) - 1, subprocess_stdout(&proc));
  output[size] = '\0';
  int exit_code;
  assert(subprocess_join(&proc, &exit_code) == 0);
  subprocess_destroy(&proc);
  return exit_code;
}

static void _expect_ok(const char* script) {
  if (_sh(script)) {
    printf("\n%s\n%s\n", script, output);
    exit(1);
  }
}

static void _expect_error(const char* script, const char* message) {
  int exit_code = _sh(script);
  if (!exit_code || !strstr(output, message)) {
    printf("\n%s\nexpected %s\nactual (%d) %s\n", script, message, exit_code, output);
    exit(1);
  }
}

static void _write(const char* path, const char* text) {
  FILE* f = fopen(path, "w");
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
static const char* WORDS_IMPL = "#define WORDS_IMPLEMENTATION\n#include \"words.h\"\n";

static const char* USER =
    "#include \"lisp.h\"\n"
    "#include \"words.h\"\n"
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
    "int32_t lisp_hook_declare_next(void* data, LispSpan span) {\n"
    "  (void)span;\n"
    "  ((State*)data)->declares = true;\n"
    "  return 0;\n"
    "}\n"
    "\n"
    "int32_t lisp_hook_check_type(void* data, LispSpan span) {\n"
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
    "    snprintf(dump + strlen(dump), sizeof(dump) - strlen(dump), \"| %s %s in %s %d-%d \", kind, "
    "lisp_tok_name(e.term_id),\n"
    "            lisp_tok_name(e.scope_id), e.span.start, e.span.end);\n"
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
    "                           \"| skipped end in main 23-24 | rejected lit.= in list 30-31 \";\n"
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
    "         \"| skipped end in main 24-25 | rejected lit.= in list 31-32 \");\n"
    "\n"
    "  // `a` becomes `d`: no list is parsed again, but `b` is still a type\n"
    "  const char* last_src = \"d=1 (type b (b c=(20))) é b (3 =)\";\n"
    "  char* last_text = lisp_ustr_new(strlen(last_src), last_src);\n"
    "  state = (State){.text = last_text};\n"
    "  edit = (LispEdit){.version = second, .replaced = {0, 1}, .inserted_size = 1};\n"
    "  LispVersion third = lisp_edit(tree, last_text, edit, user);\n"
    "  expect(tree, third, last_text,\n"
    "         \"name:d = 1 ( type:b ( type:b name:c = ( 20 ) ) ) type:b failed( ) \"\n"
    "         \"| skipped end in main 24-25 | rejected lit.= in list 31-32 \");\n"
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
    "  char* words = words_ustr_new(6, \"ab  cd\");\n"
    "  WordsTree* words_tree = words_tree_new();\n"
    "  WordsRef r = words_main_get(words_root(words_tree, words_parse(words_tree, words, "
    "(WordsUser){0}))).word;\n"
    "  assert(words_span(r).end == 2 && words_span(words_next(r)).start == 4);\n"
    "  assert(words_slice(words, (WordsSpan){6, 6}).size == 0);\n"
    "  words_tree_del(words_tree);\n"
    "  words_ustr_del(words);\n"
    "}\n";

#define CC "cc -Wall -Wextra -Werror -Wpedantic -fsanitize=address,undefined "

static void test_headers(void) {
  _write(DIR "/lisp.nest", LISP);
  _write(DIR "/words.nest", WORDS);
  _write(DIR "/lisp.c", LISP_IMPL);
  _write(DIR "/words.c", WORDS_IMPL);
  _write(DIR "/user.c", USER);
  _expect_ok("cd " DIR " && ../nest c lisp.nest -p lisp && ../nest c --prefix=words words.nest && "
             "" CC "-std=c23 lisp.c words.c user.c -o user && ./user");
  _expect_ok("cd " DIR " && " CC "-std=c11 -O2 lisp.c words.c user.c -o user11 && ./user11");
  // only the functions of the API are visible
  _expect_ok("cd " DIR " && cc -std=c23 -c lisp.c -o lisp.o && nm -g lisp.o | grep ' [TDSBC] ' | grep -v ' _*lisp_' "
             "> visible.txt; test ! -s visible.txt || { cat visible.txt; exit 1; }");
}

static void test_bootstrap(void) {
  _write(DIR "/boot.c",
         "#define BOOT_IMPLEMENTATION\n#include \"boot.h\"\n#include <string.h>\n#include <stdio.h>\n"
         "static const char* text;\n"
         "static int32_t quote;\n"
         "static char at(BootSpan span) { return *boot_slice(text, span).s; }\n"
         "int32_t boot_hook_set_quote(void* d, BootSpan s) { (void)d; quote = at(s); return 0; }\n"
         "int32_t boot_hook_str_check_end(void* d, BootSpan s) { (void)d; return at(s) == quote ? 2 : 1; }\n"
         "int32_t boot_hook_set_re_mode(void* d, BootSpan s) { (void)d; (void)s; return 0; }\n"
         "int32_t boot_hook_set_cc_kind(void* d, BootSpan s) { (void)d; (void)s; return 0; }\n"
         "int main(int argc, char** argv) {\n"
         "  static char buf[1 << 20];\n"
         "  size_t size = fread(buf, 1, sizeof(buf), fopen(argv[argc - 1], \"r\"));\n"
         "  char* s = boot_ustr_new(size, buf);\n"
         "  text = s;\n"
         "  BootTree* tree = boot_tree_new();\n"
         "  int32_t error_size;\n"
         "  BootVersion version = boot_parse(tree, s, (BootUser){0});\n"
         "  free(boot_errors(tree, version, &error_size));\n"
         "  int32_t rules = 0;\n"
         "  BootLl ll = boot_ll_get(boot_main_get(boot_root(tree, version)).ll);\n"
         "  for (BootRef r = ll.ll_next_line; !r.empty; r = boot_next(r)) {\n"
         "    rules += !boot_ll_next_line_get(r).ll_rule.empty;\n"
         "  }\n"
         "  printf(\"%d errors, %d rules\\n\", error_size, rules + 1);\n"
         "}\n");
  _expect_ok("cd " DIR " && ../nest c ../../../specs/bootstrap.nest -p boot && " CC
             "-std=c23 boot.c -o boot && ./boot ../../../specs/bootstrap.nest");
  assert(strcmp(output, "0 errors, 42 rules\n") == 0);
}

static void test_errors(void) {
  _write(DIR "/bad.nest", "[[vpa]]\nmain = {\n  /a/ @a\n  EOF .end\n}\n[[ll]]\nmain = @b\n");
  _expect_error("cd " DIR " && ../nest v bad.nest", "bad.nest:7:1: scope main emits @a, but its rule doesn't use it\n");
  _expect_error("cd " DIR " && ../nest c bad.nest -p bad", "bad.nest:7:1: ");
  _expect_ok("cd " DIR " && test ! -e bad.h");
  _expect_ok("cd " DIR " && ../nest v lisp.nest");
  assert(!output[0]);
  _expect_error("cd " DIR " && ../nest v none.nest", "none.nest: No such file");
  _expect_error("cd " DIR " && ../nest c lisp.nest", "usage:");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p", "usage:");
  _expect_error("cd " DIR " && ../nest x lisp.nest", "usage:");
  _expect_error("cd " DIR " && ../nest", "usage:");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p 1a", "prefix must be");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p a-b", "prefix must be");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p ''", "prefix must be");
  _expect_error("cd " DIR " && ../nest c lisp.nest -p tree", "prefix name preserved");
}

int main(void) {
  printf("test_nest:\n");
  _expect_ok("rm -rf " DIR " && mkdir -p " DIR);
  RUN(test_headers);
  RUN(test_bootstrap);
  RUN(test_errors);
  printf("all ok\n");
  return 0;
}
