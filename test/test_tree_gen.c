#include "../src/symtab.h"
#include "../src/tree_gen.h"
#include "cc.h"
#include "ll_sentence.h"

typedef struct {
  Symtab tokens; // a to z, by term id
  Symtab tags;
} Names;

static Names _new_names(void) {
  Names names;
  symtab_init(&names.tokens, 1);
  symtab_init(&names.tags, 1);
  for (char c = 'a'; c <= 'z'; c++) {
    symtab_intern_f(&names.tokens, "%c", c);
  }
  return names;
}

static void _del_names(Names* names) {
  symtab_free(&names->tokens);
  symtab_free(&names->tags);
}

static void _feed(Compiled* c, Derivation* d, Run* r) {
  *r = _start(&c->code);
  for (int32_t i = 0; i < d->event_size; i++) {
    _send(r->parser, d->events[i], d->spans[i]);
  }
  _finish(r);
  assert(darray_size(r->errors) == (size_t)d->failed_size);
}

static void _write_bytes(FILE* out, Tree* tree) {
  for (uint32_t i = 0; i < tree->bytes.size; i++) {
    fprintf(out, "%d,", tree->bytes.data[i]);
  }
}

static void _cc_and_run(const char* src, const char* other_src, const char* bin) {
  static char output[MAX_TEXT_SIZE];
  const char* cc[] = {_cc(), "-std=c23", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-I", ".",
                      "-o",  bin,        src,     other_src, NULL};
  assert(_run_process(cc, output, sizeof(output)) == 0);
  assert(_run_process((const char*[]){bin, NULL}, output, sizeof(output)) == 0);
}

// --- The example of specs/tree.md ---

static const char* CALC_USER = //
    "#include \"calc.h\"\n"
    "#include <assert.h>\n"
    "extern const CalcTree* calc_tree;\n"
    "extern const CalcVersion calc_good, calc_broken;\n"
    "static void _expect(CalcRef ref, int32_t start, int32_t end) {\n"
    "  assert(!ref.empty && calc_span(ref).start == start && calc_span(ref).end == end);\n"
    "}\n"
    "int main(void) { // [1,a=[],b=]\n"
    "  CalcRef root = calc_root(calc_tree, calc_broken);\n"
    "  _expect(root, 0, 3);\n"
    "  assert(calc_failed(root) && calc_main_get(root).list.empty);\n"
    "  root = calc_root(calc_tree, calc_good);\n"
    "  assert(!calc_failed(root) && calc_next(root).empty);\n"
    "  CalcRef ref = calc_main_get(root).list;\n"
    "  _expect(ref, 0, 11);\n"
    "  assert(!calc_failed(ref) && calc_next(ref).empty);\n"
    "  CalcRef r = calc_list_get(ref).item;\n"
    "  _expect(r, 1, 2);\n"
    "  CalcItem item = calc_item_get(r);\n"
    "  assert(item.is.number && !item.is.pair && !item.is.list);\n"
    "  _expect(item.number, 1, 2);\n"
    "  assert(item.name.empty && item.item.empty && item.list.empty);\n"
    "  r = calc_next(r);\n"
    "  _expect(r, 3, 7);\n"
    "  item = calc_item_get(r);\n"
    "  assert(!item.is.number && item.is.pair && !item.is.list);\n"
    "  _expect(item.name, 3, 4);\n"
    "  assert(calc_next(item.name).empty);\n"
    "  _expect(item.item, 5, 7);\n"
    "  assert(item.number.empty && item.list.empty);\n"
    "  item = calc_item_get(item.item);\n"
    "  assert(!item.is.number && !item.is.pair && item.is.list);\n"
    "  assert(calc_list_get(item.list).item.empty);\n"
    "  r = calc_next(r);\n"
    "  _expect(r, 8, 10);\n"
    "  item = calc_item_get(r);\n"
    "  assert(item.is.pair && item.item.empty);\n"
    "  assert(calc_next(r).empty);\n"
    "}\n";

static void _write_file(const char* path, const char* text) {
  FILE* out = fopen(path, "w");
  assert(out);
  fputs(text, out);
  fclose(out);
}

static void test_spec_example(void) {
  Compiled c;
  assert(_compile("M!=L;L=vI*<w>x;I=[n|ayI?|L]", &c)); // v [  w ,  x ]  y =
  c.rules[1].name = "list";
  c.rules[2].name = "item";
  Names names = _new_names();
  symtab_free(&names.tokens);
  symtab_init(&names.tokens, 1);
  for (char ch = 'a'; ch <= 'z'; ch++) {
    symtab_intern_f(&names.tokens, ch == 'n' ? "number" : ch == 'a' ? "name" : "lit.%c", ch);
  }
  const char* tags[] = {"number", "pair", "list"};
  for (int32_t i = 0; i < 3; i++) {
    c.rules[2].units[0].branches[i].tag_id = symtab_intern(&names.tags, tags[i]);
  }

  FILE* out = fopen(BUILD_DIR "/calc.h", "w");
  assert(out);
  fputs("#pragma once\n", out);
  Bitset* literals = _literals();
  tree_gen_declarations(c.rules, &names.tokens, &names.tags, literals, "calc", out);
  fputs("\n#ifdef CALC_IMPLEMENTATION\n\n", out);
  tree_gen_getters(c.rules, &names.tokens, &names.tags, literals, "calc", out);
  fputs("\n#endif\n", out);
  bitset_del(literals);
  fclose(out);

  Tree* tree = tree_new();
  const char* texts[] = {"vnwayvxwayx", "vnn"}; // the second one is an error
  uint32_t versions[2];
  for (int32_t i = 0; i < 2; i++) {
    LlParser* p = ll_new(&c.code, tree);
    ll_begin(p, 27 + 'M' - 'A', (Span){0, 0});
    int32_t at = 0;
    for (; texts[i][at]; at++) {
      ll_feed(p, texts[i][at] - 'a' + 1, (Span){at, at + 1});
    }
    ll_end(p, (Span){at, at});
    ll_del(p);
    versions[i] = tree->root;
    TreeErrors errors = tree_errors(tree, versions[i]);
    assert(darray_size(errors) == (size_t)i);
    darray_del(errors);
  }

  out = fopen(BUILD_DIR "/calc.c", "w");
  assert(out);
  fputs("#include \"src/tree.h\"\n#define CALC_IMPLEMENTATION\n#include \"calc.h\"\nstatic uint8_t bytes[] = {", out);
  _write_bytes(out, tree);
  fprintf(out,
          "};\nconst CalcTree* calc_tree = &(Tree){.bytes = {bytes, sizeof(bytes)}};\n"
          "const CalcVersion calc_good = %u, calc_broken = %u;\n",
          versions[0], versions[1]);
  fclose(out);
  _write_file(BUILD_DIR "/calc_user.c", CALC_USER); // sees the declarations only
  _cc_and_run(BUILD_DIR "/calc_user.c", BUILD_DIR "/calc.c", BUILD_DIR "/calc_user");
  tree_del(tree);
  _del_names(&names);
  _del_compiled(&c);
}

// --- Random grammars: write a program that walks each tree with the getters ---

typedef struct Path {
  LlUnits units;
  size_t at; // the unit being written
  struct Path* outer;
} Path;

// The most uses on any path through the first `unit_size` units.
static int32_t _uses(LlUnits units, size_t unit_size, LlSymbol symbol) {
  int32_t uses = 0;
  for (size_t i = 0; i < unit_size; i++) {
    int32_t most = (units[i].symbol == symbol) + (units[i].separator == symbol);
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      LlUnits branch = units[i].branches[j].units;
      int32_t branch_uses = _uses(branch, darray_size(branch), symbol);
      most = branch_uses > most ? branch_uses : most;
    }
    uses += most;
  }
  return uses;
}

static const char* _name(LlRules rules, LlSymbol symbol) {
  static char token[2];
  LlRule* rule = symbol < 0 ? &rules[-symbol - 1] : _scope_rule(rules, symbol);
  token[0] = (char)('a' + symbol - 1);
  return rule ? rule->name : token;
}

static void _field(FILE* out, LlRules rules, Path* path, LlSymbol symbol, bool is_separator) {
  int32_t index = 1 + (is_separator && path->units[path->at].symbol == symbol);
  Path* outermost = path;
  for (Path* p = path; p; p = p->outer) {
    index += _uses(p->units, p->at, symbol);
    outermost = p;
  }
  fprintf(out, "n.%s", _name(rules, symbol));
  if (_uses(outermost->units, darray_size(outermost->units), symbol) > 1) {
    fprintf(out, "$%d", index);
  }
}

static void _walk_symbol(FILE* out, LlRules rules, const char* prefix, LlSymbol symbol) {
  const char* name = _name(rules, symbol);
  if (symbol < 0 || _scope_rule(rules, symbol)) {
    fprintf(out, "%s_walk_%s(r);\n", prefix, name);
  } else {
    fprintf(out, "print(\"%s[%%d,%%d] \", %s_span(r).start, %s_span(r).end);\n", name, prefix, prefix);
  }
}

static LlBranches _nested_group(LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    if (units[i].branches) {
      return units[i].branches;
    }
  }
  return NULL;
}

// A branch without a tag is there if one of its own branches is.
static void _condition(FILE* out, Symtab* tags, LlBranch* branch) {
  if (branch->tag_id) {
    fprintf(out, "n.is.%s", symtab_get(tags, branch->tag_id));
    return;
  }
  LlBranches nested = _nested_group(branch->units);
  for (size_t i = 0; i < darray_size(nested); i++) {
    fputs(i ? " || " : "", out);
    _condition(out, tags, &nested[i]);
  }
}

static void _walk_units(FILE* out, LlRules rules, Symtab* tags, const char* prefix, LlUnits units, Path* outer) {
  Path path = {.units = units, .outer = outer};
  for (; path.at < darray_size(units); path.at++) {
    LlUnit* unit = &units[path.at];
    for (size_t i = 0; i < darray_size(unit->branches); i++) {
      LlBranch* branch = &unit->branches[i];
      fputs("if (", out);
      _condition(out, tags, branch);
      fprintf(out, ") {\nprint(\"#%zu \");\n", i);
      _walk_units(out, rules, tags, prefix, branch->units, &path);
      fputs("}\n", out);
    }
    bool has_separator = unit->separator && !IS_LITERAL(unit->separator);
    if (unit->branches || (IS_LITERAL(unit->symbol) && !has_separator)) {
      continue;
    }
    fputs("{\n", out);
    if (has_separator) {
      fputs("Ref s = ", out);
      _field(out, rules, &path, unit->separator, true);
      fputs(";\n", out);
    }
    if (IS_LITERAL(unit->symbol)) {
      fprintf(out, "for (Ref r = s; !r.empty; r = %s_next(r)) ", prefix);
      _walk_symbol(out, rules, prefix, unit->separator);
      fputs("}\n", out);
      continue;
    }
    fputs("Ref r = ", out);
    _field(out, rules, &path, unit->symbol, false);
    fputs(";\n", out);
    if (unit->multiplier == LL_MAYBE || unit->multiplier == LL_STAR) {
      fputs("print(\"?%d \", !r.empty);\nif (!r.empty) ", out);
    }
    if (unit->multiplier == LL_ONCE || unit->multiplier == LL_MAYBE) {
      _walk_symbol(out, rules, prefix, unit->symbol);
      fputs("}\n", out);
      continue;
    }
    fprintf(out, "{\nprint(\"{\");\nfor (; !r.empty; r = %s_next(r)) {\n", prefix);
    _walk_symbol(out, rules, prefix, unit->symbol);
    if (has_separator) {
      fputs("if (!s.empty) {\nRef e = r;\nr = s;\n", out);
      _walk_symbol(out, rules, prefix, unit->separator);
      fprintf(out, "s = %s_next(s);\nr = e;\n}\n", prefix);
    }
    fputs("}\nprint(\"} \");\n}\n}\n", out);
  }
}

static bool _has_getter(LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    bool has_separator = units[i].separator && !IS_LITERAL(units[i].separator);
    if (units[i].branches || !IS_LITERAL(units[i].symbol) || has_separator) {
      return true;
    }
  }
  return false;
}

static void _write_walker(FILE* out, LlRules rules, Symtab* tags, const char* prefix) {
  fprintf(out, "#define Ref G%sRef\n", prefix + 1);
  for (size_t i = 0; i < darray_size(rules); i++) {
    fprintf(out, "static void %s_walk_%s(Ref r);\n", prefix, rules[i].name);
  }
  for (size_t i = 0; i < darray_size(rules); i++) {
    const char* name = rules[i].name;
    fprintf(out, "static void %s_walk_%s(Ref ref) {\n", prefix, name);
    fprintf(out, "print(\"%s[%%d,%%d](\", %s_span(ref).start, %s_span(ref).end);\n", name, prefix, prefix);
    if (_has_getter(rules[i].units)) {
      fprintf(out, "G%s%c%s n = %s_%s_get(ref);\n", prefix + 1, i ? name[0] : 'M', name + 1, prefix, name);
      fprintf(out, "if (%s_failed(ref)) {\nprint(\") ! \");\nreturn;\n}\n", prefix);
      _walk_units(out, rules, tags, prefix, rules[i].units, NULL);
    }
    fprintf(out, "print(%s_failed(ref) ? \") ! \" : \") \");\n}\n", prefix);
  }
}

static void _tag_branches(LlUnits units, Symtab* tags, int32_t* tag_size) {
  for (size_t i = 0; i < darray_size(units); i++) {
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      LlUnits branch = units[i].branches[j].units;
      if (!_nested_group(branch)) { // like common prefixes
        units[i].branches[j].tag_id = symtab_intern_f(tags, "t%d", ++*tag_size);
      }
      _tag_branches(branch, tags, tag_size);
    }
  }
}

static const char* PRINT = //
    "#include \"src/tree.h\"\n"
    "#include \"tree_walk.h\"\n"
    "#include <stdarg.h>\n"
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include <string.h>\n"
    "static char text[65536];\n"
    "static size_t text_size;\n"
    "static void print(const char* format, ...) {\n"
    "  va_list args;\n"
    "  va_start(args, format);\n"
    "  text_size += (size_t)vsnprintf(text + text_size, sizeof(text) - text_size, format, args);\n"
    "  va_end(args);\n"
    "}\n"
    "static void expect(const char* grammar, const char* expected) {\n"
    "  if (strcmp(text, expected) != 0) {\n"
    "    printf(\"%s\\nexpected %s\\nactual   %s\\n\", grammar, expected, text);\n"
    "    exit(1);\n"
    "  }\n"
    "  text_size = 0;\n"
    "}\n";

static void test_random_grammars(void) {
  static Derivation d = {.only_getters = true};
  const char* fixed[] = {
      "M!=[a|b]a[aa|b]b?",                              // $n goes on after the branch with the most uses
      "M!=a+<b>cb*<a>",                                 // stored separators, uses in both roles
      "M!=A+<S>;A=a?b?c?f?g?h*n?[i?j|e|l|k*<d>]m;S!=~", // the branch number crosses a byte
      "M!=d+<b>e*<A>cS;A=a?f;S!=d*e",                   // repeated literals: stored, but no field
      "M!=[d]",                                         // no choice bits and no fields
      "M!=a+<a>",                                       // the same token in both roles
      "M!=[a[b?[a|g]|cd?|f]|b]a",                       // branches without a tag
      "M!=[a[b|c]]",
  };
  const int32_t fixed_size = sizeof(fixed) / sizeof(fixed[0]);
  FILE* out = fopen(BUILD_DIR "/tree_walk.c", "w");
  assert(out);
  fputs(PRINT, out);
  FILE* header = fopen(BUILD_DIR "/tree_walk.h", "w");
  assert(header);
  Bitset* literals = _literals();
  uint32_t seed = 11;
  int32_t accepted = 0;
  int32_t tree_size = 0;
  for (int32_t round = 0; accepted < 200; round++) {
    char src[512];
    _random_grammar(&seed, src);
    const char* grammar = round < fixed_size ? fixed[round] : src;
    Compiled c;
    if (!_compile(grammar, &c)) {
      assert(round >= fixed_size);
      continue;
    }
    Names names = _new_names();
    for (size_t i = 0; i < darray_size(c.rules); i++) {
      _tag_branches(c.rules[i].units, &names.tags, &(int32_t){0});
    }
    char prefix[16];
    sprintf(prefix, "g%d", accepted++);
    tree_gen_declarations(c.rules, &names.tokens, &names.tags, literals, prefix, header);
    tree_gen_getters(c.rules, &names.tokens, &names.tags, literals, prefix, header);
    _write_walker(out, c.rules, &names.tags, prefix);
    fprintf(out, "static void %s_test(void) {\n", prefix);
    for (int32_t i = 0; i < 10; i++) {
      d.with_errors = i % 2;
      if (!_derive_main(&d, c.rules, &seed) || d.event_size > 60) {
        continue;
      }
      Run r;
      _feed(&c, &d, &r);
      fputs("{\nstatic uint8_t bytes[] = {", out);
      _write_bytes(out, r.tree);
      fprintf(out, "};\n%s_walk_main(%s_root(&(Tree){.bytes = {bytes, sizeof(bytes)}}, %u));\n", prefix, prefix,
              r.tree->root);
      fprintf(out, "expect(\"%s\", \"%s\");\n}\n", grammar, d.text.text);
      _stop(&r);
      tree_size++;
    }
    fputs("}\n#undef Ref\n", out);
    _del_names(&names);
    _del_compiled(&c);
  }
  fputs("int main(void) {\n", out);
  for (int32_t i = 0; i < accepted; i++) {
    fprintf(out, "g%d_test();\n", i);
  }
  fputs("}\n", out);
  fclose(out);
  fclose(header);
  bitset_del(literals);
  printf("(%d grammars, %d trees) ", accepted, tree_size);
  assert(tree_size > 1000);
  _cc_and_run(BUILD_DIR "/tree_walk.c", NULL, BUILD_DIR "/tree_walk");
}

int main(void) {
  printf("test_tree_gen:\n");
  RUN(test_spec_example);
  RUN(test_random_grammars);
  printf("all ok\n");
  return 0;
}
