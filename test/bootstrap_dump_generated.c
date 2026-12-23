#include "../src/darray.h"
#include "../src/ustr.h"
#include "boot.h"
#include "bootstrap_dump.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
  const char* text; // for boot_slice
  int32_t quote;
  // by codepoint, and one more for the end of the source
  int32_t* cps;
  Position* positions;
  Symtab ignored;
  Symtab frags;
  Dump* dumps;
} Reader;

// --- Hooks ---

static int32_t _first_cp(void* data, BootSpan span) { return ((Reader*)data)->cps[span.start]; }

uint32_t boot_hook_set_quote(void* data, BootSpan span) {
  ((Reader*)data)->quote = _first_cp(data, span);
  return 0;
}

uint32_t boot_hook_str_check_end(void* data, BootSpan span) {
  return _first_cp(data, span) == ((Reader*)data)->quote ? 2 : 1; // = @plain_char | .end
}

uint32_t boot_hook_set_re_mode(void*, BootSpan) { return 0; }

uint32_t boot_hook_set_cc_kind(void*, BootSpan) { return 0; }

// --- Tree to text ---

static void _dump_name(Reader* r, Dump* d, BootRef ref) {
  BootSlice name = boot_slice(r->text, boot_span(ref));
  dump(d, "%.*s", name.size, name.s);
}

static void _dump_position(Reader* r, Dump* d, BootRef ref) {
  Position position = r->positions[boot_span(ref).start];
  dump(d, "%d:%d ", position.line, position.col);
}

static int32_t _intern(Reader* r, Symtab* names, BootRef ref) {
  BootSlice name = boot_slice(r->text, boot_span(ref));
  return symtab_intern_f(names, "%.*s", name.size, name.s);
}

// Of a @plain_char, @codepoint, @c_escape or @plain_escape
static int32_t _cp(Reader* r, BootRef ref) {
  BootSpan span = boot_span(ref);
  const int32_t* cps = r->cps + span.start;
  if (cps[0] != '\\' || span.end - span.start == 1) {
    return cps[0];
  }
  if (cps[1] == '{' && span.end - span.start > 2) {
    return (int32_t)strtol(boot_slice(r->text, span).s + 2, NULL, 16);
  }
  const char* letters = "bfnrtv";
  const char* letter = cps[1] < 128 ? strchr(letters, cps[1]) : NULL;
  return letter ? "\b\f\n\r\t\v"[letter - letters] : cps[1];
}

static void _dump_text(Reader* r, Dump* d, BootRef str_chars) {
  for (BootRef c = str_chars; !c.empty; c = boot_next(c)) {
    char buf[4];
    int32_t size = ustr_encode_utf8(buf, _cp(r, c));
    dump(d, "%.*s", size, buf);
  }
}

static void _dump_str(Reader* r, Dump* d, BootRef str) {
  for (BootRef c = boot_re_str_get(str).str_char; !c.empty; c = boot_next(c)) {
    dump(d, "<%x-%x>", (uint32_t)_cp(r, c), (uint32_t)_cp(r, c));
  }
}

static void _dump_charclass(Reader* r, Dump* d, BootRef ref, bool ignore_case) {
  dump(d, "[");
  for (BootRef u = boot_charclass_get(ref).charclass_unit; !u.empty; u = boot_next(u)) {
    BootCharclassUnit unit = boot_charclass_unit_get(u);
    if (unit.is.charclass_char) {
      int32_t first = _cp(r, unit.charclass_char);
      bool is_range = !unit.charclass_range_end.empty;
      int32_t last = is_range ? _cp(r, boot_charclass_range_end_get(unit.charclass_range_end).charclass_char) : first;
      dump(d, "<%x-%x>", (uint32_t)first, (uint32_t)last);
    } else {
      dump(d, "%c", (char)r->cps[boot_span(u).start + 1]);
    }
  }
  dump(d, "%s%s]", ignore_case ? "i" : "", r->cps[boot_span(ref).start + 1] == '^' ? "^" : "");
}

static void _dump_union(Reader* r, Dump* d, BootRef ref, bool ignore_case);

static void _dump_re_unit(Reader* r, Dump* d, BootRef ref, bool ignore_case) {
  BootReUnit unit = boot_re_unit_get(ref);
  if (unit.is.group) {
    _dump_union(r, d, unit.re_union, ignore_case);
  } else if (unit.is.charclass) {
    _dump_charclass(r, d, unit.charclass, ignore_case);
  } else if (unit.is.re_dot) {
    dump(d, "[.]");
  } else if (unit.is.re_ref) {
    dump(d, "{%d}", _intern(r, &r->frags, boot_re_ref_get(unit.re_ref).frag_ref));
  } else if (unit.is.re_space_class || unit.is.re_word_class || unit.is.re_digit_class || unit.is.re_hex_class) {
    dump(d, "[%c]", (char)r->cps[boot_span(ref).start + 1]);
  } else if (ignore_case) {
    dump(d, "<%x>i", (uint32_t)_cp(r, ref));
  } else {
    dump(d, "<%x-%x>", (uint32_t)_cp(r, ref), (uint32_t)_cp(r, ref));
  }
}

static void _dump_union(Reader* r, Dump* d, BootRef ref, bool ignore_case) {
  const char* separator = "(";
  for (BootRef seq = boot_re_union_get(ref).re_seq; !seq.empty; seq = boot_next(seq)) {
    dump(d, "%s", separator);
    separator = "|";
    for (BootRef q = boot_re_seq_get(seq).re_quantified; !q.empty; q = boot_next(q)) {
      BootReQuantified quantified = boot_re_quantified_get(q);
      dump(d, quantified.is.unquantified ? "" : "(");
      _dump_re_unit(r, d, quantified.re_unit, ignore_case);
      dump(d, quantified.is.maybe ? "|)" : quantified.is.plus ? "+)" : quantified.is.star ? "+|)" : "");
    }
  }
  dump(d, ")");
}

static void _dump_re(Reader* r, Dump* d, BootRef re) {
  _dump_union(r, d, boot_re_get(re).re_union, r->cps[boot_span(re).start] == 'i');
}

static void _dump_names(Reader* r, Dump* d, BootRef refs) {
  for (BootRef ref = refs; !ref.empty; ref = boot_next(ref)) {
    dump(d, " ");
    _dump_name(r, d, ref);
  }
  dump(d, "\n");
}

static void _dump_lookahead(Reader* r, Dump* d, BootRef ref) {
  if (ref.empty) {
    return;
  }
  BootReLookahead lookahead = boot_re_lookahead_get(ref);
  dump(d, " ");
  _dump_name(r, d, lookahead.re_lookahead_start);
  if (lookahead.is.re) {
    _dump_re(r, d, lookahead.re);
  } else if (lookahead.is.re_str) {
    _dump_str(r, d, lookahead.re_str);
  } else if (lookahead.is.re_frag_id) {
    dump(d, "{%d}", _intern(r, &r->frags, lookahead.re_frag_id));
  } else {
    _dump_name(r, d, lookahead.is.user_hook_id ? lookahead.user_hook_id : lookahead.vpa_id);
  }
}

static void _dump_scope_line(Reader* r, Dump* d, BootRef ref) {
  if (ref.empty) {
    return;
  }
  BootScopeLine line = boot_scope_line_get(ref);
  dump(d, "  ");
  _dump_position(r, d, ref);
  if (line.is.re) {
    _dump_re(r, d, line.re);
  } else if (line.is.re_str) {
    _dump_str(r, d, line.re_str);
  } else if (line.is.re_frag_id) {
    dump(d, "{%d}", _intern(r, &r->frags, line.re_frag_id));
  } else {
    _dump_name(r, d, line.is.pseudo_frag_eof ? line.pseudo_frag_eof : line.is.vpa_id ? line.vpa_id : line.module_id);
  }
  _dump_lookahead(r, d, line.re_lookahead);
  _dump_names(r, d, line.action);
}

static void _dump_scope(Reader* r, Dump* d, BootRef ref) {
  if (ref.empty) {
    return;
  }
  BootScope scope = boot_scope_get(ref);
  _dump_scope_line(r, d, scope.scope_line);
  for (BootRef next = scope.scope_next_line; !next.empty; next = boot_next(next)) {
    _dump_scope_line(r, d, boot_scope_next_line_get(next).scope_line);
  }
}

static void _dump_lit_line(Reader* r, Dump* d, BootRef str) {
  if (str.empty) {
    return;
  }
  dump(d, "  ");
  _dump_position(r, d, str);
  _dump_str(r, d, str);
  dump(d, " @lit.");
  _dump_text(r, d, boot_re_str_get(str).str_char);
  dump(d, "\n");
}

static void _dump_vpa_rule(Reader* r, Dump* d, BootVpaRule rule) {
  _dump_position(r, d, rule.vpa_id);
  _dump_name(r, d, rule.vpa_id);
  dump(d, "\n  ");
  _dump_position(r, d, rule.is.bare ? rule.scope : rule.vpa_leader);
  if (rule.is.with_leader) {
    BootVpaLeader leader = boot_vpa_leader_get(rule.vpa_leader);
    if (leader.is.re) {
      _dump_re(r, d, leader.re);
    } else if (leader.is.re_str) {
      _dump_str(r, d, leader.re_str);
    } else if (leader.is.re_frag_id) {
      dump(d, "{%d}", _intern(r, &r->frags, leader.re_frag_id));
    } else {
      dump(d, "EOF");
    }
    _dump_lookahead(r, d, rule.re_lookahead);
  }
  _dump_names(r, d, rule.action);
  _dump_scope(r, d, rule.scope);
}

static void _dump_module_rule(Reader* r, Dump* d, BootVpaModuleRule rule) {
  _dump_position(r, d, rule.module_id);
  _dump_name(r, d, rule.module_id);
  dump(d, "\n");
  _dump_scope(r, d, rule.scope);
  if (rule.is.lit_scope) {
    BootLitScope scope = boot_lit_scope_get(rule.lit_scope);
    _dump_lit_line(r, d, scope.re_str);
    for (BootRef next = scope.lit_scope_next_line; !next.empty; next = boot_next(next)) {
      _dump_lit_line(r, d, boot_lit_scope_next_line_get(next).re_str);
    }
  }
}

static void _dump_vpa_line(Reader* r, BootRef ref) {
  if (ref.empty) {
    return;
  }
  BootVpaLine line = boot_vpa_line_get(ref);
  if (line.is.ignore_toks) {
    for (BootRef tok = boot_ignore_toks_get(line.ignore_toks).tok_id; !tok.empty; tok = boot_next(tok)) {
      size_t known_size = symtab_count(&r->ignored);
      if ((size_t)_intern(r, &r->ignored, tok) == known_size) {
        _dump_name(r, &r->dumps[DUMP_IGNORED], tok);
        dump(&r->dumps[DUMP_IGNORED], "\n");
      }
    }
  } else if (line.is.effect_spec) {
    BootEffectSpec spec = boot_effect_spec_get(line.effect_spec);
    _dump_name(r, &r->dumps[DUMP_EFFECTS], spec.user_hook_id);
    dump(&r->dumps[DUMP_EFFECTS], " =");
    _dump_names(r, &r->dumps[DUMP_EFFECTS], spec.effect);
  } else if (line.is.define_frag) {
    BootDefineFrag frag = boot_define_frag_get(line.define_frag);
    dump(&r->dumps[DUMP_FRAGS], "%d = ", _intern(r, &r->frags, frag.re_frag_id));
    _dump_re(r, &r->dumps[DUMP_FRAGS], frag.re);
    dump(&r->dumps[DUMP_FRAGS], "\n");
  } else if (line.is.example) {
    Dump* d = &r->dumps[DUMP_EXAMPLES];
    BootExample example = boot_example_get(line.example);
    _dump_position(r, d, example.user_hook_id);
    _dump_text(r, d, boot_re_str_get(example.re_str).str_char);
    dump(d, " ");
    _dump_name(r, d, example.user_hook_id);
    dump(d, example.is.holds ? " = true" : " =");
    _dump_names(r, d, example.effect);
  } else if (line.is.vpa_rule) {
    _dump_vpa_rule(r, &r->dumps[DUMP_SCOPES], boot_vpa_rule_get(line.vpa_rule));
  } else {
    _dump_module_rule(r, &r->dumps[DUMP_SCOPES], boot_vpa_module_rule_get(line.vpa_module_rule));
  }
}

// A name, or if there is none the literal `str`
static void _dump_symbol(Reader* r, Dump* d, BootRef name, BootRef tok, BootRef str) {
  if (str.empty) {
    _dump_name(r, d, name.empty ? tok : name);
  } else {
    dump(d, "@lit.");
    _dump_text(r, d, boot_ll_str_get(str).str_char);
  }
}

static void _dump_multiplier(Reader* r, Dump* d, BootRef ref) {
  if (!ref.empty) {
    BootMultiplier multiplier = boot_multiplier_get(ref);
    dump(d, multiplier.is.maybe ? "?" : multiplier.is.plus ? "+" : "*");
    if (!multiplier.interlace.empty) {
      BootInterlaceRhs rhs = boot_interlace_rhs_get(boot_interlace_get(multiplier.interlace).interlace_rhs);
      dump(d, "<");
      _dump_symbol(r, d, rhs.ll_id, rhs.ll_tok_id, rhs.ll_str);
      dump(d, ">");
    }
  }
  dump(d, "\n");
}

static void _dump_branch(Reader* r, Dump* d, BootRef ref) {
  if (ref.empty) {
    return;
  }
  BootBranchLine line = boot_branch_line_get(ref);
  _dump_position(r, d, ref);
  dump(d, ":");
  if (!line.ll_tag.empty) {
    _dump_name(r, d, boot_ll_tag_get(line.ll_tag).tag_id);
  }
  dump(d, "\n");
  for (BootRef u = line.ll_simple_unit; !u.empty; u = boot_next(u)) {
    BootLlSimpleUnit unit = boot_ll_simple_unit_get(u);
    dump(d, "  ");
    _dump_position(r, d, u);
    _dump_symbol(r, d, unit.ll_id, unit.ll_tok_id, unit.ll_str);
    _dump_multiplier(r, d, unit.multiplier);
  }
}

static void _dump_ll_rule(Reader* r, BootRef ref) {
  if (ref.empty) {
    return;
  }
  Dump* d = &r->dumps[DUMP_RULES];
  BootLlRule rule = boot_ll_rule_get(ref);
  _dump_position(r, d, rule.ll_id);
  _dump_name(r, d, rule.ll_id);
  dump(d, rule.is.ll_sorry ? " sorry\n" : "\n");
  if (rule.is.ll_sorry) {
    return;
  }
  for (BootRef u = boot_seq_get(rule.seq).ll_unit; !u.empty; u = boot_next(u)) {
    BootLlUnit unit = boot_ll_unit_get(u);
    dump(d, "  ");
    _dump_position(r, d, u);
    if (!unit.is.branches) {
      _dump_symbol(r, d, unit.ll_id, unit.ll_tok_id, unit.ll_str);
      _dump_multiplier(r, d, unit.multiplier);
      continue;
    }
    BootBranches branches = boot_branches_get(unit.branches);
    dump(d, "[\n");
    _dump_branch(r, d, branches.branch_line);
    for (BootRef next = branches.branch_next_line; !next.empty; next = boot_next(next)) {
      _dump_branch(r, d, boot_branch_next_line_get(next).branch_line);
    }
    dump(d, "]\n");
  }
}

static void _dump_tree(Reader* r, BootRef root) {
  BootMain main = boot_main_get(root);
  BootVpa vpa = boot_vpa_get(main.vpa);
  _dump_vpa_line(r, vpa.vpa_line);
  for (BootRef next = vpa.vpa_next_line; !next.empty; next = boot_next(next)) {
    _dump_vpa_line(r, boot_vpa_next_line_get(next).vpa_line);
  }

  BootLl ll = boot_ll_get(main.ll);
  _dump_ll_rule(r, ll.ll_rule);
  for (BootRef next = ll.ll_next_line; !next.empty; next = boot_next(next)) {
    _dump_ll_rule(r, boot_ll_next_line_get(next).ll_rule);
  }
}

// --- Parse ---

static void _index(Reader* r, const char* src, size_t size) {
  char* s = ustr_new(size, src);
  UstrIter it;
  ustr_iter_init(&it, s, 0);
  Position position = {1, 1};
  for (int32_t i = 0; i < ustr_size(s); i++) {
    int32_t cp = ustr_iter_next(&it);
    darray_push(r->cps, cp);
    darray_push(r->positions, position);
    position = cp == '\n' ? (Position){position.line + 1, 1} : (Position){position.line, position.col + 1};
  }
  darray_push(r->positions, position);
  ustr_del(s);
}

bool dump_generated(Dump dumps[DUMP_SIZE], const char* src, size_t size, Position* error) {
  char* text = boot_ustr_new(size, src);
  Reader r = {.text = text,
              .cps = darray_new(sizeof(int32_t), 0),
              .positions = darray_new(sizeof(Position), 0),
              .dumps = dumps};
  symtab_init(&r.ignored, 0);
  symtab_init(&r.frags, 0);
  _index(&r, src, size);
  for (int32_t i = 0; i < DUMP_SIZE; i++) {
    dumps[i].size = 0;
  }
  BootTree* tree = boot_tree_new();
  BootVersion version = boot_parse(tree, text, (BootUser){.data = &r});
  int32_t error_size;
  BootError* errors = boot_errors(tree, version, &error_size);
  if (error_size) {
    *error = r.positions[errors[0].span.start];
  } else {
    _dump_tree(&r, boot_root(tree, version));
  }
  free(errors);
  boot_tree_del(tree);
  boot_ustr_del(text);
  symtab_free(&r.ignored);
  symtab_free(&r.frags);
  darray_del(r.cps);
  darray_del(r.positions);
  return !error_size;
}
