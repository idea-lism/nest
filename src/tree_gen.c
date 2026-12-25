#include "tree_gen.h"
#include "codegen.h"
#include "darray.h"
#include "ll_intern.h"

#include <string.h>

// In templates, `$` is the prefix and `@` the prefix in camel case.

static const char* DECLARATIONS = //
    "#include <stdbool.h>\n"
    "#include <stdint.h>\n"
    "\n"
    "typedef struct Tree @Tree;\n"
    "\n"
    "typedef struct {\n"
    "  int32_t start; // codepoint offsets\n"
    "  int32_t end;\n"
    "} @Span;\n"
    "\n"
    "typedef uint32_t @Version;\n"
    "\n"
    "typedef struct {\n"
    "  const @Tree* tree;\n"
    "  uint32_t at;    // in the tree's bytes\n"
    "  uint32_t limit; // where the repetition ends\n"
    "  int32_t pos;    // what the gap is relative to\n"
    "  uint8_t kind;\n"
    "  uint8_t other_kind; // in a repetition: what sits between two of these\n"
    "  bool empty;\n"
    "} @Ref;\n"
    "\n"
    "@Ref $_root(const @Tree* tree, @Version version);\n"
    "@Ref $_next(@Ref ref);\n"
    "@Span $_span(@Ref ref);\n"
    "bool $_failed(@Ref ref); // a scope with a parse error: it has a span, but no fields\n";

static const char* HELPERS = //
    "#include <string.h>\n"
    "\n"
    "enum { _@Nothing, _@Token, _@Node, _@Scope };\n"
    "\n"
    "typedef struct {\n"
    "  @Span span;\n"
    "  uint32_t children;\n"
    "  uint32_t children_end; // not for scopes\n"
    "  uint32_t next;\n"
    "  bool failed;\n"
    "} _@Content;\n"
    "\n"
    "static inline uint32_t _$_varint(const @Tree* tree, uint32_t* at) {\n"
    "  uint32_t value = 0;\n"
    "  for (int32_t shift = 0;; shift += 7) {\n"
    "    uint8_t byte = tree->bytes.data[(*at)++];\n"
    "    value |= (uint32_t)(byte & 127) << shift;\n"
    "    if (byte < 128) {\n"
    "      return value;\n"
    "    }\n"
    "  }\n"
    "}\n"
    "\n"
    "static inline uint32_t _$_backward_varint(const @Tree* tree, uint32_t* at) {\n"
    "  uint32_t value = 0;\n"
    "  for (int32_t shift = 0;; shift += 7) {\n"
    "    uint8_t byte = tree->bytes.data[--*at];\n"
    "    value |= (uint32_t)(byte & 127) << shift;\n"
    "    if (byte < 128) {\n"
    "      return value;\n"
    "    }\n"
    "  }\n"
    "}\n"
    "\n"
    "static inline _@Content _$_read(@Ref ref) {\n"
    "  _@Content content = {0};\n"
    "  uint32_t at = ref.at;\n"
    "  content.span.start = (int32_t)((uint32_t)ref.pos + _$_varint(ref.tree, &at));\n"
    "  if (ref.kind == _@Token) {\n"
    "    content.span.end = content.span.start + (int32_t)_$_varint(ref.tree, &at);\n"
    "    content.next = at;\n"
    "    return content;\n"
    "  }\n"
    "  uint32_t size; // or where the scope's piece is\n"
    "  memcpy(&size, ref.tree->bytes.data + at, sizeof(size));\n"
    "  content.children = at + (uint32_t)sizeof(size);\n"
    "  if (ref.kind == _@Scope) {\n"
    "    content.next = content.children;\n"
    "    content.children = size;\n"
    "    uint32_t length = _$_varint(ref.tree, &content.children);\n"
    "    content.span.end = content.span.start + (int32_t)(length >> 1);\n"
    "    content.failed = length & 1;\n"
    "    return content;\n"
    "  }\n"
    "  content.next = content.children + size;\n"
    "  content.children_end = content.next;\n"
    "  content.span.end = content.span.start + (int32_t)_$_backward_varint(ref.tree, &content.children_end);\n"
    "  return content;\n"
    "}\n"
    "\n"
    "static inline @Ref _$_children(@Ref ref) {\n"
    "  _@Content content = _$_read(ref);\n"
    "  return (@Ref){.tree = ref.tree, .at = content.children, .limit = content.children_end, .pos = "
    "content.span.start};\n"
    "}\n"
    "\n"
    "static inline uint32_t _$_choices(@Ref* at, uint32_t bytesize) {\n"
    "  uint32_t choices = 0;\n"
    "  for (uint32_t i = 0; i < bytesize; i++) {\n"
    "    choices |= (uint32_t)at->tree->bytes.data[at->at++] << 8 * i;\n"
    "  }\n"
    "  return choices;\n"
    "}\n"
    "\n"
    "// The child at `at`, which moves on to the next one.\n"
    "static inline @Ref _$_take(@Ref* at, uint8_t kind) {\n"
    "  @Ref ref = *at;\n"
    "  ref.kind = kind;\n"
    "  _@Content content = _$_read(ref);\n"
    "  at->at = ref.limit = content.next;\n"
    "  at->pos = content.span.end;\n"
    "  return ref;\n"
    "}\n"
    "\n"
    "static inline @Ref _$_elements(@Ref* at, uint8_t kind, uint8_t other_kind) {\n"
    "  @Ref ref = _$_children(_$_take(at, _@Node));\n"
    "  ref.kind = kind;\n"
    "  ref.other_kind = other_kind;\n"
    "  return ref;\n"
    "}\n"
    "\n"
    "static inline @Ref _$_skip(@Ref ref) {\n"
    "  _@Content content = _$_read(ref);\n"
    "  if (content.next == ref.limit) {\n"
    "    return (@Ref){.empty = true};\n"
    "  }\n"
    "  ref.at = content.next;\n"
    "  ref.pos = content.span.end;\n"
    "  return ref;\n"
    "}\n"
    "\n"
    "// From one kind to the other one, right behind it.\n"
    "static inline @Ref _$_other(@Ref ref) {\n"
    "  @Ref other = _$_skip(ref);\n"
    "  other.kind = ref.other_kind;\n"
    "  other.other_kind = ref.kind;\n"
    "  return other;\n"
    "}\n"
    "\n"
    "@Ref $_root(const @Tree* tree, @Version version) {\n"
    "  @Ref ref = {.tree = tree, .at = version, .kind = _@Scope};\n"
    "  ref.limit = _$_read(ref).next;\n"
    "  return ref;\n"
    "}\n"
    "\n"
    "@Ref $_next(@Ref ref) {\n"
    "  if (ref.other_kind == _@Nothing) {\n"
    "    return _$_skip(ref);\n"
    "  }\n"
    "  @Ref other = _$_other(ref);\n"
    "  return other.empty ? other : _$_other(other);\n"
    "}\n"
    "\n"
    "@Span $_span(@Ref ref) { return _$_read(ref).span; }\n"
    "\n"
    "bool $_failed(@Ref ref) { return ref.kind == _@Scope && _$_read(ref).failed; }\n";

// A symbol stored in the tree.
typedef struct {
  int32_t name_id;  // -1 for a repeated literal: no field
  int32_t index;    // from 1, counts the uses of the name on the path
  int32_t field_id; // in Gen.fields
  LlSymbol symbol;
  bool is_list;
  bool is_optional; // or in a group
} Slot;
typedef Slot* Slots;

typedef int32_t* Numbers;

typedef struct {
  LlRules rules;
  Symtab* tokens;
  Symtab* tags;
  Bitset* literals;
  const char* prefix;
  FILE* out;

  // Of the current rule
  Symtab names;
  Numbers used;    // by name id: uses on the path so far
  Slots slots;     // in source order
  Symtab fields;   // names in the struct
  Numbers tag_ids; // in source order
  int32_t choice_bitsize;
  int32_t group_depth; // of what is laid out

  // While writing its getter
  int32_t slot_at;
  int32_t choice_at;
} Gen;

static void _template(Gen* g, const char* text) { codegen_template(g->out, g->prefix, text); }

static void _struct_name(Gen* g, LlRule* rule) {
  codegen_camel(g->out, g->prefix);
  codegen_camel(g->out, rule->name);
}

// --- Lay out a rule ---

static bool _is_literal(Gen* g, LlSymbol symbol) {
  return symbol > 0 && bitset_contains(g->literals, (uint32_t)symbol);
}

static void _add_slot(Gen* g, LlUnit* unit, LlSymbol symbol) {
  Slot slot = {
      .name_id = -1,
      .symbol = symbol,
      .is_list = ll_is_repetition(unit),
      .is_optional = ll_is_optional(unit) || g->group_depth,
  };
  if (!_is_literal(g, symbol)) {
    LlRule* rule = ll_definition(g->rules, symbol);
    slot.name_id = symtab_intern(&g->names, rule ? rule->name : symtab_get(g->tokens, symbol));
    slot.index = ++g->used[slot.name_id];
  }
  darray_push(g->slots, slot);
}

static Numbers _copy(Numbers a) { return darray_concat(darray_new(sizeof(int32_t), 0), a); }

static void _add_units(Gen* g, LlUnits units);

// Every branch starts from the same uses, the highest ones go on.
static void _add_group(Gen* g, LlUnit* unit) {
  Numbers before = _copy(g->used);
  Numbers after = _copy(g->used);
  size_t name_size = darray_size(g->used);
  g->choice_bitsize += ll_group_bitsize(unit);
  g->group_depth++;
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    memcpy(g->used, before, name_size * sizeof(int32_t));
    if (unit->branches[i].tag_id) {
      darray_push(g->tag_ids, unit->branches[i].tag_id);
    }
    _add_units(g, unit->branches[i].units);
    for (size_t j = 0; j < name_size; j++) {
      after[j] = g->used[j] > after[j] ? g->used[j] : after[j];
    }
  }
  g->group_depth--;
  darray_del(before);
  darray_del(g->used);
  g->used = after;
}

static void _add_units(Gen* g, LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (unit->branches) {
      _add_group(g, unit);
      continue;
    }
    g->choice_bitsize += ll_is_optional(unit);
    if (ll_is_repetition(unit) || !_is_literal(g, unit->symbol)) {
      _add_slot(g, unit, unit->symbol);
    }
    if (unit->separator && !_is_literal(g, unit->separator)) {
      _add_slot(g, unit, unit->separator);
    }
  }
}

static void _open_rule(Gen* g, LlRule* rule) {
  symtab_init(&g->names, 0);
  symtab_init(&g->fields, 0);
  size_t name_size = darray_size(g->rules) + symtab_count(g->tokens);
  g->used = darray_new(sizeof(int32_t), name_size);
  g->slots = darray_new(sizeof(Slot), 0);
  g->tag_ids = darray_new(sizeof(int32_t), 0);
  g->choice_bitsize = 0;
  g->slot_at = 0;
  g->choice_at = 0;
  _add_units(g, rule->units);
  for (size_t i = 0; i < darray_size(g->slots); i++) {
    Slot* slot = &g->slots[i];
    if (slot->name_id < 0) {
      continue;
    }
    const char* name = symtab_get(&g->names, slot->name_id);
    slot->field_id = g->used[slot->name_id] == 1 ? symtab_intern(&g->fields, name)
                                                 : symtab_intern_f(&g->fields, "%s$%d", name, slot->index);
  }
}

static void _close_rule(Gen* g) {
  symtab_free(&g->names);
  symtab_free(&g->fields);
  darray_del(g->used);
  darray_del(g->slots);
  darray_del(g->tag_ids);
}

// Only literals, or `sorry`: nothing to get, and C has no empty structs.
static bool _has_struct(Gen* g) { return symtab_count(&g->fields) || darray_size(g->tag_ids); }

// --- Write it ---

static void _struct(Gen* g, LlRule* rule) {
  fputs("\ntypedef struct {\n", g->out);
  if (darray_size(g->tag_ids)) {
    fputs("  struct {\n", g->out);
    for (size_t i = 0; i < darray_size(g->tag_ids); i++) {
      fprintf(g->out, "    bool %s : 1;\n", symtab_get(g->tags, g->tag_ids[i]));
    }
    fputs("  } is;\n", g->out);
  }
  for (int32_t i = 0; i < (int32_t)symtab_count(&g->fields); i++) {
    _template(g, "  @Ref ");
    fprintf(g->out, "%s;\n", symtab_get(&g->fields, i));
  }
  fputs("} ", g->out);
  _struct_name(g, rule);
  fputs(";\n\n", g->out);
  _struct_name(g, rule);
  _template(g, " $_");
  fprintf(g->out, "%s", rule->name);
  _template(g, "_get(@Ref ref);\n");
}

static void _indent(Gen* g, int32_t depth) { fprintf(g->out, "%*s", depth * 2, ""); }

static const char* _kind(Gen* g, LlSymbol symbol) {
  return symbol < 0 ? "_@Node" : ll_definition(g->rules, symbol) ? "_@Scope" : "_@Token";
}

// `node.field = `, or nothing for a repeated literal. Returns the slot.
static Slot* _assign(Gen* g) {
  Slot* slot = &g->slots[g->slot_at++];
  if (slot->name_id >= 0) {
    fprintf(g->out, "node.%s = ", symtab_get(&g->fields, slot->field_id));
  }
  return slot;
}

static void _load_symbol(Gen* g, LlSymbol symbol) {
  _assign(g);
  _template(g, "_$_take(&at, ");
  _template(g, _kind(g, symbol));
  fputs(");\n", g->out);
}

static void _load_repetition(Gen* g, LlUnit* unit, int32_t depth) {
  bool has_separator = unit->separator && !_is_literal(g, unit->separator);
  if (has_separator) {
    _template(g, "@Ref first = ");
  } else {
    _assign(g);
  }
  _template(g, "_$_elements(&at, ");
  _template(g, _kind(g, unit->symbol));
  fputs(", ", g->out);
  _template(g, has_separator ? _kind(g, unit->separator) : "_@Nothing");
  fputs(");\n", g->out);
  if (!has_separator) {
    return;
  }
  _indent(g, depth);
  if (_assign(g)->name_id >= 0) {
    fputs("first;\n", g->out);
    _indent(g, depth);
  }
  _assign(g);
  _template(g, "_$_other(first);\n");
}

static void _load_units(Gen* g, LlUnits units, int32_t depth);

static void _load_group(Gen* g, LlUnit* unit, int32_t depth) {
  int32_t bitsize = ll_group_bitsize(unit);
  if (bitsize) {
    _indent(g, depth);
    fprintf(g->out, "switch (choices >> %d & %u) {\n", g->choice_at, (1u << bitsize) - 1);
  }
  g->choice_at += bitsize;
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    LlBranch* branch = &unit->branches[i];
    if (bitsize) {
      _indent(g, depth);
      fprintf(g->out, "case %zu:\n", i);
    }
    if (branch->tag_id) {
      _indent(g, depth + 1);
      fprintf(g->out, "node.is.%s = true;\n", symtab_get(g->tags, branch->tag_id));
    }
    _load_units(g, branch->units, depth + 1);
    if (bitsize) {
      _indent(g, depth + 1);
      fputs("break;\n", g->out);
    }
  }
  if (bitsize) {
    _indent(g, depth);
    fputs("}\n", g->out);
  }
}

static void _load_units(Gen* g, LlUnits units, int32_t depth) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (unit->branches) {
      _load_group(g, unit, depth);
      continue;
    }
    int32_t choice_at = g->choice_at;
    g->choice_at += ll_is_optional(unit);
    if (!ll_is_repetition(unit) && _is_literal(g, unit->symbol)) {
      continue; // not stored
    }
    bool has_block = ll_is_optional(unit) || ll_is_repetition(unit);
    if (has_block) {
      _indent(g, depth);
    }
    if (ll_is_optional(unit)) {
      fprintf(g->out, "if (choices >> %d & 1) ", choice_at);
    }
    if (has_block) {
      fputs("{\n", g->out);
    }
    _indent(g, depth + has_block);
    if (ll_is_repetition(unit)) {
      _load_repetition(g, unit, depth + has_block);
    } else {
      _load_symbol(g, unit->symbol);
    }
    if (has_block) {
      _indent(g, depth);
      fputs("}\n", g->out);
    }
  }
}

static void _getter(Gen* g, LlRule* rule) {
  fputc('\n', g->out);
  _struct_name(g, rule);
  _template(g, " $_");
  fputs(rule->name, g->out);
  _template(g, "_get(@Ref ref) {\n  ");
  _struct_name(g, rule);
  fputs(" node = {", g->out);
  int32_t field_size = (int32_t)symtab_count(&g->fields);
  for (int32_t i = 0; i < field_size; i++) {
    fprintf(g->out, "%s.%s.empty = true", i ? ", " : "", symtab_get(&g->fields, i));
  }
  fputs(field_size ? "};\n" : "0};\n", g->out);
  if (rule->scope_id) {
    _template(g, "  if ($_failed(ref)) {\n    return node;\n  }\n");
  }
  _template(g, "  @Ref at = _$_children(ref);\n  (void)at; // literals may leave it unused\n");
  if (g->choice_bitsize) {
    _template(g, "  uint32_t choices = _$_choices(&at, ");
    fprintf(g->out, "%d);\n  (void)choices;\n", (g->choice_bitsize + 7) / 8);
  }
  _load_units(g, rule->units, 1);
  fputs("  return node;\n}\n", g->out);
}

static void _each_rule(Gen* g, void (*write)(Gen* g, LlRule* rule)) {
  for (size_t i = 0; i < darray_size(g->rules); i++) {
    _open_rule(g, &g->rules[i]);
    if (_has_struct(g)) {
      write(g, &g->rules[i]);
    }
    _close_rule(g);
  }
}

void tree_gen_declarations(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, const char* prefix,
                           FILE* out) {
  Gen g = {.rules = rules, .tokens = tokens, .tags = tags, .literals = literals, .prefix = prefix, .out = out};
  codegen_template(out, prefix, DECLARATIONS);
  _each_rule(&g, _struct);
}

void tree_gen_getters(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, const char* prefix, FILE* out) {
  Gen g = {.rules = rules, .tokens = tokens, .tags = tags, .literals = literals, .prefix = prefix, .out = out};
  codegen_template(out, prefix, HELPERS);
  _each_rule(&g, _getter);
}

// --- For JS: src/wasm/loader.js reads the layouts ---

// All uses of a name in a rule
typedef struct {
  bool is_list;     // in one of them
  bool is_optional; // in all of them
  bool is_token;
  LlRule* rule;
} Field;

static Field _field(Gen* g, int32_t field_id) {
  Field field = {.is_optional = true};
  for (size_t i = 0; i < darray_size(g->slots); i++) {
    Slot* slot = &g->slots[i];
    if (slot->name_id < 0 || slot->field_id != field_id) {
      continue;
    }
    LlRule* rule = ll_definition(g->rules, slot->symbol);
    field.is_list |= slot->is_list;
    field.is_optional &= slot->is_optional;
    field.is_token |= !rule;
    field.rule = rule ? rule : field.rule;
  }
  return field;
}

// What the next slot holds
static void _layout_slot(Gen* g, const char* key) {
  Slot* slot = &g->slots[g->slot_at++];
  LlRule* rule = ll_definition(g->rules, slot->symbol);
  fprintf(g->out, "\"%s\":{\"rule\":%d", key, rule ? (int32_t)(rule - g->rules) : -1);
  if (slot->name_id >= 0) {
    fprintf(g->out, ",\"field\":\"%s\"", symtab_get(&g->fields, slot->field_id));
  }
  fputc('}', g->out);
}

static void _layout_units(Gen* g, LlUnits units);

static void _layout_group(Gen* g, LlUnit* unit) {
  int32_t bitsize = ll_group_bitsize(unit);
  fprintf(g->out, "\"bit\":%d,\"bitsize\":%d,\"branches\":[", g->choice_at, bitsize);
  g->choice_at += bitsize;
  for (size_t i = 0; i < darray_size(unit->branches); i++) {
    fputs(i ? ",{" : "{", g->out);
    if (unit->branches[i].tag_id) {
      fprintf(g->out, "\"tag\":\"%s\",", symtab_get(g->tags, unit->branches[i].tag_id));
    }
    fputs("\"units\":", g->out);
    _layout_units(g, unit->branches[i].units);
    fputc('}', g->out);
  }
  fputc(']', g->out);
}

static void _layout_units(Gen* g, LlUnits units) {
  const char* comma = "";
  fputc('[', g->out);
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    bool is_list = ll_is_repetition(unit);
    if (!unit->branches && !is_list && _is_literal(g, unit->symbol)) {
      g->choice_at += ll_is_optional(unit);
      continue; // not stored
    }
    fprintf(g->out, "%s{", comma);
    comma = ",";
    if (unit->branches) {
      _layout_group(g, unit);
    } else {
      if (ll_is_optional(unit)) {
        fprintf(g->out, "\"bit\":%d,", g->choice_at++);
      }
      _layout_slot(g, is_list ? "elements" : "child");
      if (unit->separator && !_is_literal(g, unit->separator)) {
        fputc(',', g->out);
        _layout_slot(g, "separators");
      }
    }
    fputc('}', g->out);
  }
  fputc(']', g->out);
}

static void _layout(Gen* g, LlRule* rule) {
  fprintf(g->out, "%s{\"name\":\"%s\",\"isScope\":%s,\"choiceBytesize\":%d,\"fields\":[", rule == g->rules ? "" : ",\n",
          rule->name, rule->scope_id ? "true" : "false", (g->choice_bitsize + 7) / 8);
  for (int32_t i = 0; i < (int32_t)symtab_count(&g->fields); i++) {
    fprintf(g->out, "%s{\"name\":\"%s\",\"isList\":%s}", i ? "," : "", symtab_get(&g->fields, i),
            _field(g, i).is_list ? "true" : "false");
  }
  fputs("],\"tags\":[", g->out);
  for (size_t i = 0; i < darray_size(g->tag_ids); i++) {
    fprintf(g->out, "%s\"%s\"", i ? "," : "", symtab_get(g->tags, g->tag_ids[i]));
  }
  fputs("],\"units\":", g->out);
  _layout_units(g, rule->units);
  fputc('}', g->out);
}

static void _type(Gen* g, LlRule* rule) {
  fprintf(g->out, "  \"%s\": Node", rule->name);
  if (!_has_struct(g)) {
    fputs(";\n", g->out);
    return;
  }
  fputs(" & {\n", g->out);
  if (darray_size(g->tag_ids)) {
    fputs("    readonly $is: {\n", g->out);
    for (size_t i = 0; i < darray_size(g->tag_ids); i++) {
      fprintf(g->out, "      readonly \"%s\": boolean;\n", symtab_get(g->tags, g->tag_ids[i]));
    }
    fputs("    };\n", g->out);
  }
  for (int32_t i = 0; i < (int32_t)symtab_count(&g->fields); i++) {
    Field field = _field(g, i);
    fprintf(g->out, "    readonly \"%s\": %s%s", symtab_get(&g->fields, i), field.is_list ? "Iterable<" : "",
            field.is_token ? "Node" : "");
    if (field.rule) {
      fprintf(g->out, "%sRules[\"%s\"]", field.is_token ? " | " : "", field.rule->name);
    }
    // a scope with an error has no fields
    fputs(field.is_list ? ">;\n" : field.is_optional || rule->scope_id ? " | null;\n" : ";\n", g->out);
  }
  fputs("  };\n", g->out);
}

static void _every_rule(Gen* g, void (*write)(Gen* g, LlRule* rule)) {
  for (size_t i = 0; i < darray_size(g->rules); i++) {
    _open_rule(g, &g->rules[i]);
    write(g, &g->rules[i]);
    _close_rule(g);
  }
}

void tree_gen_layouts(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, FILE* out) {
  Gen g = {.rules = rules, .tokens = tokens, .tags = tags, .literals = literals, .out = out};
  fputc('[', out);
  _every_rule(&g, _layout);
  fputc(']', out);
}

void tree_gen_types(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, FILE* out) {
  Gen g = {.rules = rules, .tokens = tokens, .tags = tags, .literals = literals, .out = out};
  fputs("export interface Rules {\n", out);
  _every_rule(&g, _type);
  fputs("}\n", out);
}
