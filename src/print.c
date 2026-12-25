// specs/example_test.md, specs/tree.md
#include "print.h"
#include "darray.h"
#include "ll_intern.h"
#include "ustr.h"

#include <string.h>

void print_escaped(const char* s, int32_t size, FILE* out) {
  for (int32_t i = 0; i < size; i++) {
    uint8_t byte = (uint8_t)s[i];
    fprintf(out, byte < 0x20 || byte == 0x7f ? "\\x%02x" : "%c", byte);
  }
}

static const char* _scope_name(ParseState* ps, int32_t scope_id) {
  return ps->vpa.scopes[(size_t)scope_id - symtab_count(&ps->vpa.tokens) - 1].name;
}

static bool _is_token(ParseState* ps, int32_t term_id) { return term_id <= (int32_t)symtab_count(&ps->vpa.tokens); }

static const char* _term_name(ParseState* ps, int32_t term_id) {
  return _is_token(ps, term_id) ? symtab_get(&ps->vpa.tokens, term_id) : _scope_name(ps, term_id);
}

static void _print_term(ParseState* ps, int32_t term_id, FILE* out) {
  const char* name = _term_name(ps, term_id);
  fputs(_is_token(ps, term_id) ? "@" : "", out);
  print_escaped(name, (int32_t)strlen(name), out);
}

// --- Errors ---

static void _print_position(const char* text, int32_t cp_index, FILE* out) {
  int32_t line = 1;
  int32_t col = 1;
  UstrIter it;
  ustr_iter_init(&it, text, 0);
  while (it.cp_index < cp_index) {
    bool is_line_break = ustr_iter_next(&it) == '\n';
    line += is_line_break;
    col = is_line_break ? 1 : col + 1;
  }
  fprintf(out, "%d:%d: ", line, col);
}

int32_t error_message(char* message, size_t size, ParseState* ps, TreeError error) {
  if (error.kind == TREE_SKIPPED) {
    return snprintf(message, size, "token error");
  }
  const char* scope = _scope_name(ps, error.scope_id);
  if (error.kind == TREE_UNCLOSED) {
    return snprintf(message, size, "unclosed %s", scope);
  }
  if (!error.term_id) {
    return snprintf(message, size, "[%s]: ends too early", scope);
  }
  return snprintf(message, size, "[%s]: syntax error at %s%s", scope, _is_token(ps, error.term_id) ? "@" : "",
                  _term_name(ps, error.term_id));
}

void print_errors(ParseState* ps, TreeErrors errors, const char* text, FILE* out) {
  for (size_t i = 0; i < darray_size(errors); i++) {
    int32_t size = error_message(NULL, 0, ps, errors[i]);
    char* message = darray_new(sizeof(char), (size_t)size + 1);
    error_message(message, (size_t)size + 1, ps, errors[i]);
    _print_position(text, errors[i].span.start, out);
    print_escaped(message, size, out);
    fputc('\n', out);
    darray_del(message);
  }
}

// --- Tree ---

typedef struct {
  ParseState* ps;
  const Tree* tree;
  FILE* out;
} Printer;

typedef struct {
  uint32_t at; // the next child
  uint32_t end;
} Nodes;

static uint32_t _read_u32(Printer* p, uint32_t* at) {
  uint32_t value;
  memcpy(&value, p->tree->bytes.data + *at, sizeof(value));
  *at += (uint32_t)sizeof(value);
  return value;
}

// Positions are not printed, so gaps and lengths are only skipped.
static void _skip_token(Printer* p, Nodes* nodes) {
  tree_read_varint(p->tree, &nodes->at);
  tree_read_varint(p->tree, &nodes->at);
}

static Nodes _take_node(Printer* p, Nodes* nodes) {
  tree_read_varint(p->tree, &nodes->at);
  uint32_t size = _read_u32(p, &nodes->at);
  Nodes children = {nodes->at, nodes->at + size};
  nodes->at = children.end;
  tree_read_backward_varint(p->tree, &children.end);
  return children;
}

static Nodes _take_scope(Printer* p, Nodes* nodes) {
  tree_read_varint(p->tree, &nodes->at);
  Nodes children = {.at = _read_u32(p, &nodes->at)};
  tree_read_varint(p->tree, &children.at);
  return children;
}

static void _print_rule(Printer* p, LlRule* rule, Nodes children, int32_t depth);

// A literal in a sequence is not stored.
static void _print_symbol(Printer* p, LlSymbol symbol, Nodes* nodes, bool is_stored, int32_t depth) {
  LlRule* rule = ll_definition(p->ps->ll_rules, symbol);
  if (rule) {
    _print_rule(p, rule, symbol < 0 ? _take_node(p, nodes) : _take_scope(p, nodes), depth);
    return;
  }
  if (is_stored) {
    _skip_token(p, nodes);
  }
  fprintf(p->out, "%*s", depth * 2, "");
  _print_term(p->ps, symbol, p->out);
  fputc('\n', p->out);
}

static bool _is_literal(Printer* p, LlSymbol symbol) {
  return symbol > 0 && bitset_contains(p->ps->literals, (uint32_t)symbol);
}

static void _print_repetition(Printer* p, LlUnit* unit, Nodes items, int32_t depth) {
  while (items.at != items.end) {
    _print_symbol(p, unit->symbol, &items, true, depth);
    if (unit->separator && items.at != items.end) {
      _print_symbol(p, unit->separator, &items, !_is_literal(p, unit->separator), depth);
    }
  }
}

// `choices`: from those of the first unit on. Units that were not chosen have their bits too.
static void _print_units(Printer* p, LlUnits units, Nodes* nodes, uint64_t choices, int32_t depth) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (unit->branches) {
      int32_t bitsize = ll_group_bitsize(unit);
      size_t chosen = choices & ((UINT64_C(1) << bitsize) - 1);
      choices >>= bitsize;
      for (size_t j = 0; j < darray_size(unit->branches); j++) {
        if (j == chosen) {
          _print_units(p, unit->branches[j].units, nodes, choices, depth);
        }
        choices >>= ll_choice_bitsize(unit->branches[j].units);
      }
      continue;
    }
    if (ll_is_optional(unit)) {
      bool is_there = choices & 1;
      choices >>= 1;
      if (!is_there) {
        continue;
      }
    }
    if (ll_is_repetition(unit)) {
      _print_repetition(p, unit, _take_node(p, nodes), depth);
    } else {
      _print_symbol(p, unit->symbol, nodes, !_is_literal(p, unit->symbol), depth);
    }
  }
}

static void _print_rule(Printer* p, LlRule* rule, Nodes children, int32_t depth) {
  fprintf(p->out, "%*s%s\n", depth * 2, "", rule->name);
  uint64_t choices = 0;
  for (int32_t bit = 0; bit < ll_choice_bitsize(rule->units); bit += 8) {
    choices |= (uint64_t)p->tree->bytes.data[children.at++] << bit;
  }
  _print_units(p, rule->units, &children, choices, depth + 1);
}

void print_tree(ParseState* ps, const Tree* tree, uint32_t version, FILE* out) {
  Printer p = {ps, tree, out};
  LlRule* rule = ps->ll_rules;
  while (strcmp(rule->name, "main") != 0) {
    rule++;
  }
  Nodes root = {.at = version};
  _print_rule(&p, rule, _take_scope(&p, &root), 0);
}
