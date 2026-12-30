// specs/cli.md, generated `<prefix>.h`
#include "header_gen.h"
#include "codegen.h"
#include "darray.h"
#include "main_gen.h"
#include "module_gen.h"
#include "tree_gen.h"

#include <ctype.h>
#include <string.h>

// In templates, `$` is the prefix and `@` the prefix in camel case.

static const char* DECLARATIONS = //
    "\n"
    "#include <stddef.h>\n"
    "\n"
    "// --- Text ---\n"
    "\n"
    "// Copies the text, and indexes its codepoints. NULL if it is not UTF-8.\n"
    "char* $_ustr_new(size_t bytesize, const char* text);\n"
    "void $_ustr_del(char* text);\n"
    "\n"
    "typedef struct {\n"
    "  const char* s;\n"
    "  int32_t size; // in bytes\n"
    "} @Slice;\n"
    "@Slice $_slice(const char* text, @Span span); // points into the text\n"
    "\n"
    "// --- Parse ---\n"
    "\n"
    "// Holds all versions, until it is deleted.\n"
    "@Tree* $_tree_new(void);\n"
    "void $_tree_del(@Tree* tree);\n"
    "\n"
    "// What hooks work with. {0} if there are none.\n"
    "typedef struct {\n"
    "  void* data; // the first argument of each hook\n"
    "  // For edits, if hooks keep a state in `data`. The same number means the same state.\n"
    "  int32_t (*save)(void* data);\n"
    "  void (*load)(void* data, int32_t state);\n"
    "} @User;\n"
    "\n"
    "// How the text of a version became the new one.\n"
    "typedef struct {\n"
    "  @Version version;\n"
    "  @Span replaced; // in the old text\n"
    "  int32_t inserted_size; // codepoints in the new text instead\n"
    "} @Edit;\n"
    "\n"
    "// `text` comes from $_ustr_new, and is not needed afterwards. Always adds a version, errors or not.\n"
    "@Version $_parse(@Tree* tree, const char* text, @User user);\n"
    "// The same, but reuses what the edit does not affect. `text` is the whole new text.\n"
    "@Version $_edit(@Tree* tree, const char* text, @Edit edit, @User user);\n"
    "\n"
    "// --- Errors ---\n"
    "\n"
    "typedef enum {\n"
    "  @Rejected, // the parser does not expect this token or scope\n"
    "  @Skipped,  // the lexer finds no token\n"
    "  @Unclosed, // the input ends inside a scope\n"
    "} @ErrorKind;\n"
    "\n"
    "typedef struct {\n"
    "  @ErrorKind kind;\n"
    "  int32_t scope_id;\n"
    "  int32_t scope_start;  // where the scope was opened\n"
    "  int32_t term_id;      // @Rejected: a token or scope, 0 = the scope ended too early\n"
    "  const char* rule;     // @Rejected: the innermost rule that is not complete, NULL = the one of the scope\n"
    "  const char* expected; // @Rejected: the name of a token, scope or rule, NULL = none\n"
    "  @Span span;\n"
    "} @Error;\n"
    "\n"
    "// All errors of a version, in source order. free() the result.\n"
    "@Error* $_errors(const @Tree* tree, @Version version, int32_t* size);\n"
    "const char* $_tok_name(int32_t term_id); // of a token or scope\n";

static const char* DEFINITIONS = //
    "\n"
    "char* $_ustr_new(size_t bytesize, const char* text) { return ustr_new(bytesize, text); }\n"
    "\n"
    "void $_ustr_del(char* text) { ustr_del(text); }\n"
    "\n"
    "@Slice $_slice(const char* text, @Span span) {\n"
    "  UstrByteSlice slice = ustr_slice_bytes(text, span.start, span.end);\n"
    "  return (@Slice){slice.s, slice.size};\n"
    "}\n"
    "\n"
    "@Tree* $_tree_new(void) { return tree_new(); }\n"
    "\n"
    "void $_tree_del(@Tree* tree) { tree_del(tree); }\n"
    "\n"
    "@Version $_parse(@Tree* tree, const char* text, @User user) {\n"
    "  LexUser lex_user = {user.data, user.save, user.load};\n"
    "  return lex_run(&_$_lex_code, &_$_ll_code, tree, text, NULL, lex_user);\n"
    "}\n"
    "\n"
    "@Version $_edit(@Tree* tree, const char* text, @Edit edit, @User user) {\n"
    "  LexUser lex_user = {user.data, user.save, user.load};\n"
    "  LexEdit lex_edit = {edit.version, {edit.replaced.start, edit.replaced.end}, edit.inserted_size};\n"
    "  return lex_run(&_$_lex_code, &_$_ll_code, tree, text, &lex_edit, lex_user);\n"
    "}\n"
    "\n"
    "@Error* $_errors(const @Tree* tree, @Version version, int32_t* size) {\n"
    "  TreeErrors errors = tree_errors(tree, version);\n"
    "  *size = (int32_t)darray_size(errors);\n"
    "  @Error* copy = xcalloc((size_t)*size + 1, sizeof(@Error), __func__, __LINE__); // not traced: the user calls "
    "free()\n"
    "  for (int32_t i = 0; i < *size; i++) {\n"
    "    TreeError e = errors[i];\n"
    "    copy[i] = (@Error){\n"
    "        .kind = (@ErrorKind)e.kind,\n"
    "        .scope_id = e.scope_id,\n"
    "        .scope_start = e.scope_start,\n"
    "        .term_id = e.term_id,\n"
    "        .rule = e.rule_id ? _$_rule_names[e.rule_id - 1] : NULL,\n"
    "        .expected = e.expected ? _$_symbol_name(e.expected) : NULL,\n"
    "        .span = {e.span.start, e.span.end},\n"
    "    };\n"
    "  }\n"
    "  darray_del(errors);\n"
    "  return copy;\n"
    "}\n";

typedef struct {
  ParseState* ps;
  const char* prefix;
  FILE* out;
} Gen;

static void _template(Gen* g, const char* text) { codegen_template(g->out, g->prefix, text); }

static void _upper(FILE* out, const char* name) {
  for (; *name; name++) {
    fputc(toupper((uint8_t)*name), out);
  }
}

static size_t _token_size(Gen* g) { return symtab_count(&g->ps->vpa.tokens); }

static size_t _hook_size(Gen* g) { return symtab_count(&g->ps->vpa.hooks); }

static void _term(Gen* g, const char* kind, const char* name, int32_t term_id) {
  fputs("  ", g->out);
  _upper(g->out, g->prefix);
  fputs(kind, g->out);
  _upper(g->out, name);
  fprintf(g->out, " = %d,\n", term_id);
}

static void _terms(Gen* g) {
  fputs("\nenum {\n", g->out);
  for (int32_t token_id = 1; token_id <= (int32_t)_token_size(g); token_id++) {
    if (!bitset_contains(g->ps->literals, (uint32_t)token_id)) { // may be no identifier
      _term(g, "_TOK_", symtab_get(&g->ps->vpa.tokens, token_id), token_id);
    }
  }
  for (size_t i = 0; i < darray_size(g->ps->vpa.scopes); i++) {
    _term(g, "_SCOPE_", g->ps->vpa.scopes[i].name, g->ps->vpa.scopes[i].scope_id);
  }
  fputs("};\n", g->out);
}

static void _hook_declarations(Gen* g) {
  if (_hook_size(g) < HOOK_ID_FIRST_USER) {
    return;
  }
  _template(g, "\n// --- Hooks: define these. `span` is the match ---\n\n");
  for (int32_t hook_id = HOOK_ID_FIRST_USER; hook_id <= (int32_t)_hook_size(g); hook_id++) {
    _template(g, "uint32_t $_hook_");
    fputs(symtab_get(&g->ps->vpa.hooks, hook_id), g->out);
    _template(g, "(void* data, @Span span);\n");
  }
}

static void _hook_dispatch(Gen* g) {
  _template(g, "\nstatic uint32_t _$_hook(void* data, int32_t hook_id, Span match) {\n"
               "  @Span span = {match.start, match.end};\n"
               "  switch (hook_id) {\n");
  for (int32_t hook_id = HOOK_ID_FIRST_USER; hook_id <= (int32_t)_hook_size(g); hook_id++) {
    fprintf(g->out, "  case %d:\n    return ", hook_id);
    _template(g, "$_hook_");
    fprintf(g->out, "%s(data, span);\n", symtab_get(&g->ps->vpa.hooks, hook_id));
  }
  fputs("  }\n  return 0;\n}\n", g->out);
}

static void _c_string(FILE* out, const char* s) {
  fputc('"', out);
  for (; *s; s++) {
    bool is_plain = isalnum((uint8_t)*s) || strchr("_. +-*/%=<>()[]{}!&|^~,;:#@$'", *s);
    fprintf(out, is_plain ? "%c" : "\\%03o", (uint8_t)*s);
  }
  fputc('"', out);
}

static void _tok_name(Gen* g) {
  _template(g, "\nconst char* $_tok_name(int32_t term_id) {\n  static const char* const names[] = {\n      \"end\",\n");
  for (int32_t token_id = 1; token_id <= (int32_t)_token_size(g); token_id++) {
    fputs("      ", g->out);
    _c_string(g->out, symtab_get(&g->ps->vpa.tokens, token_id));
    fputs(",\n", g->out);
  }
  for (size_t i = 0; i < darray_size(g->ps->vpa.scopes); i++) {
    fprintf(g->out, "      \"%s\",\n", g->ps->vpa.scopes[i].name);
  }
  fputs("  };\n  return names[term_id];\n}\n", g->out);
}

static void _code(Gen* g) {
  MIR_context_t ctx = MIR_init();
  codegen_write_c(ctx, module_gen(ctx, g->ps).module, g->out);
  MIR_finish(ctx);
}

static void _rule_names(Gen* g) {
  _template(g, "\nstatic const char* const _$_rule_names[] = {\n");
  for (size_t i = 0; i < darray_size(g->ps->ll_rules); i++) {
    fprintf(g->out, "    \"%s\",\n", g->ps->ll_rules[i].name);
  }
  _template(g, "};\n\nstatic const char* _$_symbol_name(int32_t symbol) {\n"
               "  return symbol < 0 ? _$_rule_names[-symbol - 1] : $_tok_name(symbol);\n}\n");
}

static void _if_defined(Gen* g, const char* suffix) {
  fputs("\n#ifdef ", g->out);
  _upper(g->out, g->prefix);
  fprintf(g->out, "%s\n", suffix);
}

void header_gen(ParseState* ps, const char* prefix, const char* runtime, FILE* out) {
  Gen g = {.ps = ps, .prefix = prefix, .out = out};
  fputs("// Generated by nest, do not edit. In one .c file, define ", out);
  _upper(out, prefix);
  fputs("_IMPLEMENTATION before including it.\n#pragma once\n\n", out);
  tree_gen_declarations(ps->ll_rules, &ps->vpa.tokens, &ps->tags, ps->literals, prefix, out);
  _template(&g, DECLARATIONS);
  _terms(&g);
  _hook_declarations(&g);

  _if_defined(&g, "_IMPLEMENTATION");
  fputs("#ifdef __GNUC__\n#pragma GCC system_header // no warnings from here on\n#endif\n\n", out);
  fputs(runtime, out);
  _if_defined(&g, "_MAIN");
  main_gen_trace(prefix, out);
  fputs("#endif\n\n", out);
  _code(&g);
  _hook_dispatch(&g);
  _template(&g, "\nstatic const LexCode _$_lex_code = {lex_scan, lex_look, lex_act, lex_eof, _$_hook, ");
  fprintf(out, "%d};\n", vpa_main_scope_id(&ps->vpa));
  _template(&g, "static const LlCode _$_ll_code = {ll_expand, ");
  fprintf(out, "%zu};\n", darray_size(ps->ll_rules));
  _rule_names(&g);
  _template(&g, DEFINITIONS);
  _tok_name(&g);
  fputc('\n', out);
  tree_gen_getters(ps->ll_rules, &ps->vpa.tokens, &ps->tags, ps->literals, prefix, out);
  _if_defined(&g, "_MAIN");
  main_gen(ps, prefix, out);
  fputs("#endif\n\n#endif\n", out);
}
