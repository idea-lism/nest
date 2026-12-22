// specs/cli.md, generated `<prefix>.h`
#include "header_gen.h"
#include "codegen.h"
#include "darray.h"
#include "ll_gen.h"
#include "main_gen.h"
#include "tree_gen.h"
#include "vpa_gen.h"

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
    "  int32_t term_id; // @Rejected: a token or scope, 0 = the scope ended too early\n"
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
    "  @Error* copy = XCALLOC((size_t)*size + 1, sizeof(@Error));\n"
    "  for (int32_t i = 0; i < *size; i++) {\n"
    "    TreeError e = errors[i];\n"
    "    copy[i] = (@Error){(@ErrorKind)e.kind, e.scope_id, e.term_id, {e.span.start, e.span.end}};\n"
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
  if (_hook_size(g) < HOOK_ID_BUILTIN_COUNT) {
    return;
  }
  _template(g, "\n// --- Hooks: define these. `span` is the match ---\n\n");
  for (int32_t hook_id = HOOK_ID_BUILTIN_COUNT; hook_id <= (int32_t)_hook_size(g); hook_id++) {
    _template(g, "int32_t $_hook_");
    fputs(symtab_get(&g->ps->vpa.hooks, hook_id), g->out);
    _template(g, "(void* data, @Span span);\n");
  }
}

static void _hook_dispatch(Gen* g) {
  _template(g, "\nstatic int32_t _$_hook(void* data, int32_t hook_id, Span match) {\n"
               "  @Span span = {match.start, match.end};\n"
               "  switch (hook_id) {\n");
  for (int32_t hook_id = HOOK_ID_BUILTIN_COUNT; hook_id <= (int32_t)_hook_size(g); hook_id++) {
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

static int32_t _main_scope_id(Gen* g) {
  VpaScope* scope = g->ps->vpa.scopes;
  while (strcmp(scope->name, "main") != 0) {
    scope++;
  }
  return scope->scope_id;
}

static void _code(Gen* g) {
  MIR_context_t ctx = MIR_init();
  MIR_module_t module = MIR_new_module(ctx, "nest");
  vpa_gen(ctx, &g->ps->vpa);
  LlError error;
  LlTable* table = ll_compile(g->ps->ll_rules, &error); // post_process has checked it
  ll_gen(ctx, table, g->ps->literals);
  ll_table_del(table);
  MIR_finish_module(ctx);
  codegen_write_c(ctx, module, g->out);
  MIR_finish(ctx);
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
  fprintf(out, "%d};\n", _main_scope_id(&g));
  _template(&g, "static const LlCode _$_ll_code = {ll_expand, ");
  fprintf(out, "%zu};\n", _token_size(&g) + darray_size(ps->vpa.scopes) + 1);
  _template(&g, DEFINITIONS);
  _tok_name(&g);
  fputc('\n', out);
  tree_gen_getters(ps->ll_rules, &ps->vpa.tokens, &ps->tags, ps->literals, prefix, out);
  _if_defined(&g, "_MAIN");
  main_gen(ps, prefix, out);
  fputs("#endif\n\n#endif\n", out);
}
