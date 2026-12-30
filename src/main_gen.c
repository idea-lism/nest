// specs/example_test.md, the generated program
#include "main_gen.h"
#include "codegen.h"
#include "darray.h"
#include "ll_intern.h"

// In templates, `$` is the prefix and `@` the prefix in camel case. A real @ is \x40.

static const char* TRACE = //
    "\n"
    "typedef struct {\n"
    "  int32_t token_id;\n"
    "  int32_t depth;\n"
    "  @Span span;\n"
    "} _@TokenEvent;\n"
    "\n"
    "static _@TokenEvent* _$_tokens; // darray\n"
    "\n"
    "static void _$_trace_feed(int64_t lexer, int64_t token_id) {\n"
    "  Lexer* l = (Lexer*)lexer;\n"
    "  _@TokenEvent event = {(int32_t)token_id, (int32_t)darray_size(l->scopes) - 1, {l->start, l->end.cp_index}};\n"
    "  if (!l->base) { // not in a trial run\n"
    "    darray_push(_$_tokens, event);\n"
    "  }\n"
    "  lex_feed(lexer, token_id);\n"
    "}\n"
    "\n"
    "#define lex_feed _$_trace_feed\n";

static const char* HELPERS = //
    "\n"
    "static void _$_print_escaped(const char* s, int32_t size) {\n"
    "  for (int32_t i = 0; i < size; i++) {\n"
    "    uint8_t byte = (uint8_t)s[i];\n"
    "    printf(byte < 0x20 || byte == 0x7f ? \"\\\\x%02x\" : \"%c\", byte);\n"
    "  }\n"
    "}\n"
    "\n"
    "static void _$_print_term(int32_t term_id) {\n"
    "  const char* name = $_tok_name(term_id);\n"
    "  if (term_id <= _$_token_size) {\n"
    "    putchar('\\x40');\n"
    "  }\n"
    "  _$_print_escaped(name, (int32_t)strlen(name));\n"
    "}\n"
    "\n"
    "static void _$_print_leaf(int32_t token_id, int32_t depth) {\n"
    "  printf(\"%*s\", depth * 2, \"\");\n"
    "  _$_print_term(token_id);\n"
    "  putchar('\\n');\n"
    "}\n"
    "\n"
    "static void _$_print_position(const char* text, int32_t cp_index) {\n"
    "  int32_t line = 1;\n"
    "  int32_t col = 1;\n"
    "  UstrIter it;\n"
    "  ustr_iter_init(&it, text, 0);\n"
    "  while (it.cp_index < cp_index) {\n"
    "    bool is_line_break = ustr_iter_next(&it) == '\\n';\n"
    "    line += is_line_break;\n"
    "    col = is_line_break ? 1 : col + 1;\n"
    "  }\n"
    "  printf(\"%d:%d\", line, col);\n"
    "}\n"
    "\n"
    "// As in the grammar\n"
    "static void _$_print_symbol(int32_t symbol) {\n"
    "  const char* name = _$_symbol_name(symbol);\n"
    "  if (symbol < 0) {\n"
    "    printf(\"%s\", name);\n"
    "  } else if (strncmp(name, \"lit.\", 4) == 0) {\n"
    "    putchar('\"');\n"
    "    _$_print_escaped(name + 4, (int32_t)strlen(name + 4));\n"
    "    putchar('\"');\n"
    "  } else {\n"
    "    _$_print_term(symbol);\n"
    "  }\n"
    "}\n"
    "\n"
    "static void _$_print_error(const char* text, TreeError error) {\n"
    "  const char* scope = $_tok_name(error.scope_id);\n"
    "  _$_print_position(text, error.span.start);\n"
    "  printf(\": \");\n"
    "  if (error.kind == TREE_SKIPPED) {\n"
    "    puts(\"token error\");\n"
    "    return;\n"
    "  }\n"
    "  if (error.kind == TREE_UNCLOSED) {\n"
    "    printf(\"unclosed %s\", scope);\n"
    "  } else {\n"
    "    printf(\"[%s\", scope);\n"
    "    if (error.rule_id) {\n"
    "      printf(\" > %s\", _$_rule_names[error.rule_id - 1]);\n"
    "    }\n"
    "    printf(error.term_id ? \"]: syntax error at \" : \"]: ends too early\");\n"
    "    if (error.term_id) {\n"
    "      _$_print_symbol(error.term_id);\n"
    "    }\n"
    "    if (error.expected) {\n"
    "      printf(\", expected \");\n"
    "      _$_print_symbol(error.expected);\n"
    "    }\n"
    "  }\n"
    "  if (strcmp(scope, \"main\") != 0) {\n"
    "    printf(error.kind == TREE_UNCLOSED ? \" (opened at \" : \" (%s opened at \", scope);\n"
    "    _$_print_position(text, error.scope_start);\n"
    "    putchar(')');\n"
    "  }\n"
    "  putchar('\\n');\n"
    "}\n";

static const char* MAIN = //
    "\n"
    "#ifdef _WIN32\n"
    "#include <fcntl.h>\n"
    "#include <io.h>\n"
    "#endif\n"
    "\n"
    "int main(int argc, char** argv) {\n"
    "#ifdef _WIN32\n"
    "  _setmode(_fileno(stdout), _O_BINARY);\n"
    "#endif\n"
    "  if (argc != 2) {\n"
    "    fprintf(stderr, \"usage: %s <file>\\n\", argv[0]);\n"
    "    return 2;\n"
    "  }\n"
    "  FILE* file = fopen(argv[1], \"rb\");\n"
    "  if (!file) {\n"
    "    perror(argv[1]);\n"
    "    return 2;\n"
    "  }\n"
    "  char* text = ustr_from_file(file); // reports its own errors\n"
    "  fclose(file);\n"
    "  if (!text) {\n"
    "    return 2;\n"
    "  }\n"
    "  _$_tokens = darray_new(sizeof(_@TokenEvent), 0);\n"
    "  @Tree* tree = $_tree_new();\n"
    "  @Version version = $_parse(tree, text, (@User){0});\n"
    "  TreeErrors errors = tree_errors(tree, version);\n"
    "  size_t error_size = darray_size(errors);\n"
    "  for (size_t i = 0; i < error_size; i++) {\n"
    "    _$_print_error(text, errors[i]);\n"
    "  }\n"
    "  puts(\"------\");\n"
    "  for (size_t i = 0; i < darray_size(_$_tokens); i++) {\n"
    "    _@TokenEvent token = _$_tokens[i];\n"
    "    printf(\"%*s\", token.depth * 2, \"\");\n"
    "    _$_print_term(token.token_id);\n"
    "    @Slice slice = $_slice(text, token.span);\n"
    "    printf(\" \\\"\");\n"
    "    _$_print_escaped(slice.s, slice.size);\n"
    "    puts(\"\\\"\");\n"
    "  }\n"
    "  puts(\"------\");\n"
    "  if (!error_size) {\n"
    "    _$_print_rule_main($_root(tree, version), 0);\n"
    "  }\n"
    "  darray_del(errors);\n"
    "  darray_del(_$_tokens);\n"
    "  $_tree_del(tree);\n"
    "  ustr_del(text);\n"
    "  bool has_failed = ferror(stdout);\n"
    "  has_failed |= fclose(stdout) != 0;\n"
    "  if (has_failed) {\n"
    "    perror(\"stdout\");\n"
    "    return 2;\n"
    "  }\n"
    "  return error_size > 0;\n"
    "}\n";

typedef struct {
  ParseState* ps;
  const char* prefix;
  FILE* out;
  int32_t choice_at; // in the current rule
} Gen;

static void _template(Gen* g, const char* text) { codegen_template(g->out, g->prefix, text); }

// Take the next node at the cursor `from`, and print it. A literal in a sequence is not stored.
static void _print_symbol(Gen* g, LlSymbol symbol, const char* from, bool is_stored) {
  LlRule* rule = ll_definition(g->ps->ll_rules, symbol);
  if (rule) {
    _template(g, "_$_print_rule_");
    fprintf(g->out, "%s(", rule->name);
    _template(g, "_$_take(&");
    fputs(from, g->out);
    _template(g, symbol < 0 ? ", _@Node), depth + 1);\n" : ", _@Scope), depth + 1);\n");
    return;
  }
  if (is_stored) {
    _template(g, "_$_take(&");
    fputs(from, g->out);
    _template(g, ", _@Token);\n");
  }
  _template(g, "_$_print_leaf(");
  fprintf(g->out, "%d, depth + 1);\n", symbol);
}

static bool _is_literal(Gen* g, LlSymbol symbol) {
  return symbol > 0 && bitset_contains(g->ps->literals, (uint32_t)symbol);
}

static void _print_repetition(Gen* g, LlUnit* unit) {
  _template(g, "@Ref items = _$_children(_$_take(&at, _@Node));\nwhile (items.at != items.limit) {\n");
  _print_symbol(g, unit->symbol, "items", true);
  if (unit->separator) {
    fputs("if (items.at != items.limit) {\n", g->out);
    _print_symbol(g, unit->separator, "items", !_is_literal(g, unit->separator));
    fputs("}\n", g->out);
  }
  fputs("}\n", g->out);
}

static void _print_units(Gen* g, LlUnits units);

static void _print_group(Gen* g, LlUnit* unit) {
  int32_t bitsize = ll_group_bitsize(unit);
  fprintf(g->out, "switch (choices >> %d & %u) {\n", g->choice_at, (1u << bitsize) - 1);
  g->choice_at += bitsize;
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    fprintf(g->out, "case %zu: {\n", i);
    _print_units(g, unit->branches[i].units);
    fputs("break;\n}\n", g->out);
  }
  fputs("}\n", g->out);
}

static void _print_units(Gen* g, LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (unit->branches) {
      _print_group(g, unit);
      continue;
    }
    if (ll_is_optional(unit)) {
      fprintf(g->out, "if (choices >> %d & 1) ", g->choice_at++);
    }
    fputs("{\n", g->out);
    if (ll_is_repetition(unit)) {
      _print_repetition(g, unit);
    } else {
      _print_symbol(g, unit->symbol, "at", !_is_literal(g, unit->symbol));
    }
    fputs("}\n", g->out);
  }
}

static void _signature(Gen* g, LlRule* rule, const char* end) {
  _template(g, "static void _$_print_rule_");
  fputs(rule->name, g->out);
  _template(g, "(@Ref ref, int32_t depth)");
  fputs(end, g->out);
}

static void _print_rule(Gen* g, LlRule* rule) {
  fputc('\n', g->out);
  _signature(g, rule, " {\n");
  fprintf(g->out, "printf(\"%%*s%s\\n\", depth * 2, \"\");\n", rule->name);
  _template(g, "@Ref at = _$_children(ref);\nuint64_t choices = _$_choices(&at, ");
  fprintf(g->out, "%d);\n", (ll_choice_bitsize(rule->units) + 7) / 8);
  g->choice_at = 0;
  _print_units(g, rule->units);
  fputs("}\n", g->out);
}

void main_gen_trace(const char* prefix, FILE* out) { codegen_template(out, prefix, TRACE); }

void main_gen(ParseState* ps, const char* prefix, FILE* out) {
  Gen g = {.ps = ps, .prefix = prefix, .out = out};
  _template(&g, "\nenum { _$_token_size = ");
  fprintf(out, "%zu };\n", symtab_count(&ps->vpa.tokens));
  _template(&g, HELPERS);
  fputc('\n', out);
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    _signature(&g, &ps->ll_rules[i], ";\n");
  }
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    _print_rule(&g, &ps->ll_rules[i]);
  }
  _template(&g, MAIN);
}
