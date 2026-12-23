// Scopes for tests: read from strings, compiled with the JIT.
#pragma once

#include "../src/darray.h"
#include "../src/lexer.h"
#include "../src/vpa_gen.h"
#include "rand.h"
#include <assert.h>
#include <mir-gen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// "%.w=a|.end\n%ignore x\nM! - ; a+[b-c]? &b a .v ; >S ; EOF .end\nS! ( .begin ; ) .end"
//
// One scope per line: name, `!` = has a parser, leader (`-` = none), lines. `>S` calls a scope, `""` is empty.
// Then maybe a lookahead, `&>X` tries scope X, then actions: a-z are tokens. The ids are those of ll_grammar.h.
// In patterns, E is a 2-byte codepoint, C a 3-byte one, `ab|c` an alternative (not for the reference lexer).

typedef struct {
  int32_t first;
  int32_t last;
  char multiplier; // ?, *, + or 0
} Item;

typedef struct {
  Item items[16];
  int32_t size;
} Pattern;

typedef struct {
  char kind; // r = regexp, > = call, $ = EOF
  Pattern pattern;
  char lookahead; // &, ! or 0
  int32_t lookahead_hook;
  int32_t lookahead_scope_id;
  Pattern lookahead_pattern;
  int32_t call_scope_id;
  int32_t units[8];
  int32_t unit_size;
} Line;

typedef struct {
  int32_t id;
  bool has_parser;
  Line leader;
  Line lines[12];
  int32_t line_size;
} Scope;

typedef struct {
  Scope scopes[6];
  int32_t scope_size;
  int32_t effects[26][4]; // by hook letter
  int32_t effect_size[26];
  int32_t ignored; // token id
} Grammar;

static int32_t _pattern_char(const char** p) {
  char c = *(*p)++;
  return c == 'E' ? 0xe9 : c == 'C' ? 0x4e2d : c;
}

static Pattern _pattern(const char* p) {
  Pattern pattern = {0};
  if (strcmp(p, "\"\"") == 0) {
    return pattern;
  }
  while (*p) {
    Item item = {0};
    if (*p == '[') {
      p++;
      item.first = _pattern_char(&p);
      p++;
      item.last = _pattern_char(&p);
      p++;
    } else {
      item.first = item.last = _pattern_char(&p);
    }
    if (*p && strchr("?*+", *p)) {
      item.multiplier = *p++;
    }
    pattern.items[pattern.size++] = item;
  }
  return pattern;
}

static int32_t _read_unit_id(const char* p) {
  if (*p != '.') {
    return *p - 'a' + 1;
  }
  return strcmp(p, ".begin") == 0  ? -HOOK_ID_BEGIN
         : strcmp(p, ".end") == 0  ? -HOOK_ID_END
         : strcmp(p, ".fail") == 0 ? -HOOK_ID_FAIL
                                   : -(HOOK_ID_BUILTIN_COUNT + p[1] - 'a');
}

static Line _read_line(char* src) {
  Line line = {0};
  char* rest;
  char* word = strtok_r(src, " ", &rest);
  line.kind = *word == '>' ? '>' : strcmp(word, "EOF") == 0 ? '$' : 'r';
  if (line.kind == '>') {
    line.call_scope_id = word[1] - 'A' + 27;
  } else if (line.kind == 'r') {
    line.pattern = _pattern(word);
  }
  while ((word = strtok_r(NULL, " ", &rest))) {
    if (*word != '&' && *word != '!') {
      line.units[line.unit_size++] = _read_unit_id(word);
      continue;
    }
    line.lookahead = *word++;
    if (*word == '.') {
      line.lookahead_hook = -_read_unit_id(word);
    } else if (*word == '>') {
      line.lookahead_scope_id = word[1] - 'A' + 27;
    } else {
      line.lookahead_pattern = _pattern(word);
    }
  }
  return line;
}

static Grammar _read_grammar(const char* src) {
  static char copy[4096];
  Grammar g = {0};
  strcpy(copy, src);
  char* rest;
  for (char* s = strtok_r(copy, "\n", &rest); s; s = strtok_r(NULL, "\n", &rest)) {
    char* inner;
    if (strncmp(s, "%ignore ", 8) == 0) {
      g.ignored = s[8] - 'a' + 1;
      continue;
    }
    if (*s == '%') {
      int32_t letter = s[2] - 'a';
      for (char* e = strtok_r(s + 4, "|", &inner); e; e = strtok_r(NULL, "|", &inner)) {
        g.effects[letter][g.effect_size[letter]++] = _read_unit_id(e);
      }
      continue;
    }
    Scope* scope = &g.scopes[g.scope_size++];
    scope->id = *s - 'A' + 27;
    scope->has_parser = s[1] == '!';
    char* leader = strtok_r(s + 2, ";", &inner);
    scope->leader = strcmp(leader, " - ") == 0 ? (Line){0} : _read_line(leader);
    for (char* line = strtok_r(NULL, ";", &inner); line; line = strtok_r(NULL, ";", &inner)) {
      scope->lines[scope->line_size++] = _read_line(line);
    }
  }
  return g;
}

// --- As input of vpa_gen ---

static ReIr _pattern_ir(Pattern* pattern) {
  ReIr ir = re_ir_emit(re_ir_new(), RE_IR_LPAREN, 0, 0, 0, 0);
  for (int32_t i = 0; i < pattern->size; i++) {
    Item item = pattern->items[i];
    if (item.first == '|') {
      ir = re_ir_emit(ir, RE_IR_FORK, 0, 0, 0, 0);
      continue;
    }
    ReIrKind kinds[8] = {RE_IR_LPAREN, RE_IR_RANGE_BEGIN, RE_IR_APPEND_CH, RE_IR_RANGE_END};
    int32_t size = 4;
    if (item.multiplier == '+' || item.multiplier == '*') {
      kinds[size++] = RE_IR_LOOP_BACK;
    }
    if (item.multiplier == '?' || item.multiplier == '*') {
      kinds[size++] = RE_IR_FORK;
    }
    kinds[size++] = RE_IR_RPAREN;
    for (int32_t j = 0; j < size; j++) {
      ir = re_ir_emit(ir, kinds[j], item.first, item.last, 0, 0);
    }
  }
  return re_ir_emit(ir, RE_IR_RPAREN, 0, 0, 0, 0);
}

static VpaActionUnits _units(const int32_t* units, int32_t size) {
  VpaActionUnits copy = darray_new(sizeof(int32_t), (size_t)size);
  memcpy(copy, units, (size_t)size * sizeof(int32_t));
  return copy;
}

static VpaUnit _vpa_unit(Line* line) {
  VpaUnit unit = {
      .kind = line->kind == '>'   ? VPA_CALL
              : line->kind == '$' ? VPA_EOF
                                  : VPA_RE,
      .re = line->kind == 'r' ? _pattern_ir(&line->pattern) : NULL,
      .call_scope_id = line->call_scope_id,
      .action_units = _units(line->units, line->unit_size),
  };
  if (line->lookahead) {
    unit.lookahead.kind = line->lookahead == '&' ? VPA_LOOKAHEAD_POSITIVE : VPA_LOOKAHEAD_NEGATIVE;
    unit.lookahead.hook_id = line->lookahead_hook;
    unit.lookahead.scope_id = line->lookahead_scope_id;
    bool is_re = !line->lookahead_hook && !line->lookahead_scope_id;
    unit.lookahead.re = is_re ? _pattern_ir(&line->lookahead_pattern) : NULL;
  }
  return unit;
}

static VpaGenInput _vpa_input(Grammar* g) {
  VpaGenInput input = {.scopes = darray_new(sizeof(VpaScope), 0), .effect_decls = darray_new(sizeof(EffectDecl), 0)};
  symtab_init(&input.tokens, 1);
  symtab_init(&input.ignore_names, 0);
  for (char c = 'a'; c <= 'z'; c++) {
    symtab_intern_f(&input.tokens, "%c", c);
  }
  if (g->ignored) {
    symtab_intern_f(&input.ignore_names, "%c", 'a' + g->ignored - 1);
  }
  for (int32_t i = 0; i < 26; i++) {
    if (g->effect_size[i]) {
      EffectDecl decl = {HOOK_ID_BUILTIN_COUNT + i, _units(g->effects[i], g->effect_size[i])};
      darray_push(input.effect_decls, decl);
    }
  }
  for (int32_t i = 0; i < g->scope_size; i++) {
    Scope* s = &g->scopes[i];
    VpaScope scope = {
        .scope_id = s->id,
        .has_parser = s->has_parser,
        .leader = _vpa_unit(&s->leader),
        .children = darray_new(sizeof(VpaUnit), 0),
    };
    for (int32_t j = 0; j < s->line_size; j++) {
      VpaUnit unit = _vpa_unit(&s->lines[j]);
      darray_push(scope.children, unit);
    }
    darray_push(input.scopes, scope);
  }
  return input;
}

static void _del_unit(VpaUnit* unit) {
  re_ir_free(unit->re);
  re_ir_free(unit->lookahead.re);
  darray_del(unit->action_units);
}

static void _del_input(VpaGenInput* input) {
  for (size_t i = 0; i < darray_size(input->scopes); i++) {
    _del_unit(&input->scopes[i].leader);
    for (size_t j = 0; j < darray_size(input->scopes[i].children); j++) {
      _del_unit(&input->scopes[i].children[j]);
    }
    darray_del(input->scopes[i].children);
  }
  for (size_t i = 0; i < darray_size(input->effect_decls); i++) {
    darray_del(input->effect_decls[i].effects);
  }
  darray_del(input->scopes);
  darray_del(input->effect_decls);
  symtab_free(&input->tokens);
  symtab_free(&input->ignore_names);
}

// --- With the JIT ---

#define MAIN_SCOPE_ID (27 + 'M' - 'A')

static LexCode _jit(MIR_context_t ctx, VpaGenInput* input) {
  MIR_gen_init(ctx);
  MIR_module_t module = MIR_new_module(ctx, "m");
  VpaFuncs funcs = vpa_gen(ctx, input);
  MIR_finish_module(ctx);
  MIR_load_module(ctx, module);
  MIR_load_external(ctx, "lex_next", (void*)lex_next);
  MIR_load_external(ctx, "lex_accept", (void*)lex_accept);
  MIR_load_external(ctx, "lex_holds", (void*)lex_holds);
  MIR_load_external(ctx, "lex_retreat", (void*)lex_retreat);
  MIR_load_external(ctx, "lex_try", (void*)lex_try);
  MIR_load_external(ctx, "lex_feed", (void*)lex_feed);
  MIR_load_external(ctx, "lex_begin", (void*)lex_begin);
  MIR_load_external(ctx, "lex_end", (void*)lex_end);
  MIR_load_external(ctx, "lex_fail", (void*)lex_fail);
  MIR_load_external(ctx, "lex_hook", (void*)lex_hook);
  MIR_load_external(ctx, "lex_undeclared", (void*)lex_undeclared);
  MIR_link(ctx, MIR_set_gen_interface, NULL);
  return (LexCode){
      .scan = (int64_t (*)(int64_t, int64_t))funcs.scan->addr,
      .look = (int64_t (*)(int64_t, int64_t))funcs.look->addr,
      .act = (void (*)(int64_t, int64_t))funcs.act->addr,
      .eof = (int64_t (*)(int64_t, int64_t))funcs.eof->addr,
      .main_scope_id = MAIN_SCOPE_ID,
  };
}

// --- Random scopes ---

static char* _random_item(uint32_t* seed, char* p) {
  const char* items[] = {"a", "b", "c", "E", "C", "[a-b]", "[b-c]", "[c-C]"};
  return p + sprintf(p, "%s", items[_rand(seed, 8)]);
}

static char* _random_pattern(uint32_t* seed, char* p) {
  p = _random_item(seed, p); // so it can't be empty
  for (uint32_t size = _rand(seed, 3); size; size--) {
    p = _random_item(seed, p);
    p += sprintf(p, "%s", (const char*[]){"", "?", "*", "+"}[_rand(seed, 4)]);
  }
  return p;
}

static char* _random_lookahead(uint32_t* seed, char* p) {
  uint32_t kind = _rand(seed, 9);
  if (kind < 2) {
    *p++ = ' ';
    *p++ = "&!"[kind];
    return _random_pattern(seed, p);
  }
  const char* others[] = {" &.v", " !.v", " &>X", " !>X"};
  return p + sprintf(p, "%s", kind < 6 ? others[kind - 2] : "");
}

[[maybe_unused]] static void _random_scopes(uint32_t* seed, char* p) {
  const char* units[] = {"", " a", " b c", " x d", " .v", " .w a", " .fail", " a .fail b"};
  p += sprintf(p, "%%ignore x\n%%.w=e|.fail\n%%.u=f|.end\n");
  for (int32_t i = 0; i < 4; i++) {
    bool is_trial = i == 3;
    if (i == 0) {
      p += sprintf(p, "M! - ");
    } else if (is_trial) {
      p += sprintf(p, "X  - ; ");
      p = _random_pattern(seed, p);
      p += sprintf(p, " .end%s ", _rand(seed, 2) ? "" : " a .v .end");
    } else {
      p += sprintf(p, "%c%c ", "MST"[i], " !"[_rand(seed, 2)]);
      p = _random_pattern(seed, p);
      p = _random_lookahead(seed, p);
      p += sprintf(p, "%s .begin%s ", _rand(seed, 3) ? "" : " .v", _rand(seed, 3) ? "" : " s");
      p += sprintf(p, "; ");
      p = _random_pattern(seed, p);
      p = _random_lookahead(seed, p);
      p += sprintf(p, "%s ", (const char*[]){" .end", " .end e", " a .end", " .u"}[_rand(seed, 4)]);
    }
    for (uint32_t size = 1 + _rand(seed, 4); size; size--) {
      p += sprintf(p, "; ");
      p = _random_pattern(seed, p);
      p = _random_lookahead(seed, p);
      p += sprintf(p, "%s ", units[_rand(seed, 8)]);
    }
    p += sprintf(p, "%s", (const char*[]){"", "; >S ", "; >T ", "; >S ; >T "}[_rand(seed, 4)]);
    if (_rand(seed, 3) == 0) {
      p += sprintf(p, "; \"\"");
      p = is_trial ? p : _random_lookahead(seed, p); // or it could start itself forever
      p += sprintf(p, "%s ", i && _rand(seed, 2) ? " .end" : " .fail");
    }
    p += sprintf(p, "%s", (const char*[]){"", "; EOF .end ", "; EOF e .end ", "; EOF e .fail "}[_rand(seed, 4)]);
    *p++ = '\n';
  }
  *p = 0;
}
