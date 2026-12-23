#include "bootstrap_dump.h"
#include "../src/darray.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void dump(Dump* d, const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  d->size += (size_t)vsnprintf(d->s + d->size, sizeof(d->s) - d->size, fmt, args);
  va_end(args);
  assert(d->size < sizeof(d->s));
}

static void _dump_re(Dump* d, ReIr re) {
  static const char* ops[] = {
      [RE_IR_RANGE_BEGIN] = "[",    [RE_IR_RANGE_END] = "]",      [RE_IR_RANGE_NEG] = "^",
      [RE_IR_RANGE_IC] = "i",       [RE_IR_APPEND_GROUP_S] = "s", [RE_IR_APPEND_GROUP_W] = "w",
      [RE_IR_APPEND_GROUP_D] = "d", [RE_IR_APPEND_GROUP_H] = "h", [RE_IR_APPEND_GROUP_DOT] = ".",
      [RE_IR_LPAREN] = "(",         [RE_IR_RPAREN] = ")",         [RE_IR_FORK] = "|",
      [RE_IR_LOOP_BACK] = "+",
  };
  for (size_t i = 0; i < darray_size(re); i++) {
    if (re[i].kind == RE_IR_FRAG_REF) {
      dump(d, "{%d}", re[i].start);
    } else if (re[i].kind == RE_IR_APPEND_CH) {
      dump(d, "<%x-%x>", (uint32_t)re[i].start, (uint32_t)re[i].end);
    } else if (re[i].kind == RE_IR_APPEND_CH_IC) {
      dump(d, "<%x>i", (uint32_t)re[i].start);
    } else {
      dump(d, "%s", ops[re[i].kind]);
    }
  }
}

static const char* _scope_name(const ParseState* ps, int32_t scope_id) {
  size_t i = 0;
  while (ps->vpa.scopes[i].scope_id != scope_id) {
    i++;
  }
  return ps->vpa.scopes[i].name;
}

static void _dump_actions(Dump* d, const ParseState* ps, VpaActionUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    if (units[i] > 0) {
      dump(d, " @%s", symtab_get(&ps->vpa.tokens, units[i]));
    } else {
      dump(d, " .%s", symtab_get(&ps->vpa.hooks, -units[i]));
    }
  }
}

static void _dump_unit(Dump* d, const ParseState* ps, const VpaUnit* unit) {
  dump(d, "  %d:%d ", unit->source_line, unit->source_col);
  if (unit->kind == VPA_MACRO_REF) {
    dump(d, "%s", unit->macro_name);
  } else if (unit->kind == VPA_CALL) {
    dump(d, "%s", _scope_name(ps, unit->call_scope_id));
  } else if (unit->kind == VPA_EOF) {
    dump(d, "EOF");
  }
  _dump_re(d, unit->re);
  const VpaLookahead* lookahead = &unit->lookahead;
  if (lookahead->kind) {
    dump(d, lookahead->kind == VPA_LOOKAHEAD_POSITIVE ? " &" : " !");
    _dump_re(d, lookahead->re);
    if (lookahead->hook_id) {
      dump(d, ".%s", symtab_get(&ps->vpa.hooks, lookahead->hook_id));
    } else if (lookahead->scope_id) {
      dump(d, "%s", _scope_name(ps, lookahead->scope_id));
    }
  }
  _dump_actions(d, ps, unit->action_units);
  dump(d, "\n");
}

// In source order. Their ids are in the order of the first mention.
static void _dump_frags(Dump* d, ReFrags frags) {
  int32_t line = 0;
  for (size_t i = 0; i < darray_size(frags); i++) {
    size_t next = 0;
    for (size_t j = 1; j < darray_size(frags); j++) {
      if (frags[j][0].line > line && (frags[next][0].line <= line || frags[j][0].line < frags[next][0].line)) {
        next = j;
      }
    }
    line = frags[next][0].line;
    dump(d, "%zu = ", next);
    _dump_re(d, frags[next]);
    dump(d, "\n");
  }
}

static void _dump_symbol(Dump* d, const ParseState* ps, LlSymbol symbol) {
  if (symbol < 0) {
    dump(d, "%s", ps->ll_rules[-symbol - 1].name);
  } else if ((size_t)symbol > symtab_count(&ps->vpa.tokens)) {
    dump(d, "%s", _scope_name(ps, symbol));
  } else {
    dump(d, "@%s", symtab_get(&ps->vpa.tokens, symbol));
  }
}

static void _dump_ll_units(Dump* d, const ParseState* ps, LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    dump(d, "  %d:%d ", units[i].source_line, units[i].source_col);
    if (units[i].branches) {
      dump(d, "[\n");
      for (size_t j = 0; j < darray_size(units[i].branches); j++) {
        const LlBranch* branch = &units[i].branches[j];
        dump(d, "%d:%d :%s\n", branch->source_line, branch->source_col,
             branch->tag_id ? symtab_get(&ps->tags, branch->tag_id) : "");
        _dump_ll_units(d, ps, branch->units);
      }
      dump(d, "]\n");
      continue;
    }
    _dump_symbol(d, ps, units[i].symbol);
    dump(d, "%s", (const char*[]){"", "?", "*", "+"}[units[i].multiplier]);
    if (units[i].separator) {
      dump(d, "<");
      _dump_symbol(d, ps, units[i].separator);
      dump(d, ">");
    }
    dump(d, "\n");
  }
}

void dump_parse_state(Dump dumps[DUMP_SIZE], const ParseState* ps) {
  for (int32_t i = 0; i < DUMP_SIZE; i++) {
    dumps[i].size = 0;
  }
  for (int32_t i = 0; i < (int32_t)symtab_count(&ps->vpa.ignore_names); i++) {
    dump(&dumps[DUMP_IGNORED], "@%s\n", symtab_get(&ps->vpa.ignore_names, i));
  }
  for (size_t i = 0; i < darray_size(ps->vpa.effect_decls); i++) {
    dump(&dumps[DUMP_EFFECTS], ".%s =", symtab_get(&ps->vpa.hooks, ps->vpa.effect_decls[i].hook_id));
    _dump_actions(&dumps[DUMP_EFFECTS], ps, ps->vpa.effect_decls[i].effects);
    dump(&dumps[DUMP_EFFECTS], "\n");
  }
  for (size_t i = 0; i < darray_size(ps->examples); i++) {
    const HookExample* example = &ps->examples[i];
    dump(&dumps[DUMP_EXAMPLES], "%d:%d %.*s .%s =", example->source_line, example->source_col,
         (int)darray_size(example->text), example->text, symtab_get(&ps->vpa.hooks, example->hook_id));
    _dump_actions(&dumps[DUMP_EXAMPLES], ps, example->effects);
    dump(&dumps[DUMP_EXAMPLES], example->effects ? "\n" : " true\n");
  }
  _dump_frags(&dumps[DUMP_FRAGS], ps->vpa.re_frags);
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    const VpaScope* scope = &ps->vpa.scopes[i];
    dump(&dumps[DUMP_SCOPES], "%d:%d %s\n", scope->source_line, scope->source_col, scope->name);
    if (!scope->is_macro) {
      _dump_unit(&dumps[DUMP_SCOPES], ps, &scope->leader);
    }
    for (size_t j = 0; j < darray_size(scope->children); j++) {
      _dump_unit(&dumps[DUMP_SCOPES], ps, &scope->children[j]);
    }
  }
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    const LlRule* rule = &ps->ll_rules[i];
    dump(&dumps[DUMP_RULES], "%d:%d %s%s\n", rule->source_line, rule->source_col, rule->name,
         rule->is_sorry ? " sorry" : "");
    _dump_ll_units(&dumps[DUMP_RULES], ps, rule->units);
  }
}
