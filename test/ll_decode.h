// Reads a tree back from its bytes, with the rules.
#pragma once

#include "ll_sentence.h"

typedef struct {
  LlRules rules;
  const uint8_t* bytes;
  uint32_t at;
  uint32_t decoded; // bytes in all pieces
  int32_t end;      // of the previous sibling, or the parent's start
  Text text;
} Decoder;

static uint32_t _decode_varint(Decoder* d) {
  uint32_t value = 0;
  for (int32_t shift = 0;; shift += 7) {
    uint8_t byte = d->bytes[d->at++];
    value |= (uint32_t)(byte & 127) << shift;
    if (byte < 128) {
      return value;
    }
  }
}

static void _decode_units(Decoder* d, LlUnits units, const uint8_t* choices, uint32_t* bit);

static uint32_t _decode_choice(const uint8_t* choices, uint32_t* bit, uint32_t bitsize) {
  uint32_t value = 0;
  for (uint32_t i = 0; i < bitsize; i++, ++*bit) {
    value |= (uint32_t)(choices[*bit / 8] >> *bit % 8 & 1) << i;
  }
  return value;
}

static uint32_t _choice_bitsize(size_t branch_size) {
  uint32_t bitsize = 0;
  while (1u << bitsize < branch_size) {
    bitsize++;
  }
  return bitsize;
}

static uint32_t _rule_choice_bitsize(LlUnits units) {
  uint32_t bitsize = 0;
  for (size_t i = 0; i < darray_size(units); i++) {
    bitsize += units[i].multiplier == LL_MAYBE || units[i].multiplier == LL_STAR;
    if (units[i].branches) {
      bitsize += _choice_bitsize(darray_size(units[i].branches));
      for (size_t j = 0; j < darray_size(units[i].branches); j++) {
        bitsize += _rule_choice_bitsize(units[i].branches[j].units);
      }
    }
  }
  return bitsize;
}

typedef struct {
  uint32_t limit; // where the children end
  uint32_t next;  // where the next sibling starts
  int32_t end;
} NodeEnd;

static NodeEnd _decode_node(Decoder* d, const char* name) {
  int32_t start = (int32_t)((uint32_t)d->end + _decode_varint(d));
  uint32_t size;
  memcpy(&size, d->bytes + d->at, 4);
  d->at += 4;
  NodeEnd node = {.next = d->at + size, .limit = d->at + size};
  uint32_t length = 0;
  for (int32_t shift = 0;; shift += 7) {
    uint8_t byte = d->bytes[--node.limit];
    length |= (uint32_t)(byte & 127) << shift;
    if (byte < 128) {
      break;
    }
  }
  node.end = start + (int32_t)length;
  d->end = start;
  _print(&d->text, "%s[%d,%d]", name, start, node.end);
  return node;
}

static void _leave_node(Decoder* d, NodeEnd node) {
  assert(d->at == node.limit);
  d->at = node.next;
  d->end = node.end;
}

static void _decode_content(Decoder* d, LlRule* rule) {
  const uint8_t* choices = d->bytes + d->at;
  uint32_t bit = 0;
  d->at += (_rule_choice_bitsize(rule->units) + 7) / 8;
  _decode_units(d, rule->units, choices, &bit);
}

static void _decode_rule(Decoder* d, LlRule* rule) {
  NodeEnd node = _decode_node(d, rule->name);
  _print(&d->text, "(");
  _decode_content(d, rule);
  _print(&d->text, ") ");
  _leave_node(d, node);
}

// The record in front of a piece, its size at the end.
static uint32_t _record_size(Decoder* d, uint32_t piece_at) {
  uint32_t size = 0;
  uint32_t at = piece_at;
  for (int32_t shift = 0;; shift += 7) {
    uint8_t byte = d->bytes[--at];
    size |= (uint32_t)(byte & 127) << shift;
    if (byte < 128) {
      return size + piece_at - at;
    }
  }
}

static void _decode_scope(Decoder* d, LlRule* rule) {
  int32_t start = (int32_t)((uint32_t)d->end + _decode_varint(d));
  uint32_t piece_at;
  memcpy(&piece_at, d->bytes + d->at, 4);
  uint32_t next = d->at + 4;
  d->at = piece_at;
  uint32_t header = _decode_varint(d);
  int32_t end = start + (int32_t)(header / 2);
  d->end = start;
  _print(&d->text, "%s[%d,%d](", rule->name, start, end);
  if (header % 2 == 0) {
    _decode_content(d, rule);
  }
  d->decoded += d->at - piece_at + _record_size(d, piece_at);
  _print(&d->text, header % 2 ? ") ! " : ") ");
  d->at = next;
  d->end = end;
}

static void _decode_symbol(Decoder* d, LlSymbol symbol, bool is_repeated) {
  LlRule* scope = symbol > 0 ? _scope_rule(d->rules, symbol) : NULL;
  if (symbol < 0) {
    _decode_rule(d, &d->rules[-symbol - 1]);
  } else if (scope) {
    _decode_scope(d, scope);
  } else if (IS_LITERAL(symbol) && !is_repeated) {
    _print(&d->text, "'%c ", 'a' + symbol - 1);
  } else {
    int32_t start = (int32_t)((uint32_t)d->end + _decode_varint(d));
    d->end = start + (int32_t)_decode_varint(d);
    _print(&d->text, "%c[%d,%d] ", 'a' + symbol - 1, start, d->end);
  }
}

static void _decode_units(Decoder* d, LlUnits units, const uint8_t* choices, uint32_t* bit) {
  for (size_t i = 0; i < darray_size(units); i++) {
    LlUnit* unit = &units[i];
    if (unit->branches) {
      size_t branch_size = darray_size(unit->branches);
      uint32_t branch = _decode_choice(choices, bit, _choice_bitsize(branch_size));
      _print(&d->text, "#%d ", branch);
      for (size_t j = 0; j < branch_size; j++) {
        if (j == branch) {
          _decode_units(d, unit->branches[j].units, choices, bit);
        } else {
          *bit += _rule_choice_bitsize(unit->branches[j].units);
        }
      }
      continue;
    }
    if (unit->multiplier == LL_MAYBE || unit->multiplier == LL_STAR) {
      uint32_t present = _decode_choice(choices, bit, 1);
      _print(&d->text, "?%d ", present);
      if (!present) {
        continue;
      }
    }
    if (unit->multiplier == LL_ONCE || unit->multiplier == LL_MAYBE) {
      _decode_symbol(d, unit->symbol, false);
      continue;
    }
    NodeEnd node = _decode_node(d, "");
    _print(&d->text, "{");
    for (bool is_first = true; d->at < node.limit; is_first = false) {
      if (!is_first && unit->separator) {
        _decode_symbol(d, unit->separator, false);
      }
      _decode_symbol(d, unit->symbol, true);
    }
    _print(&d->text, "} ");
    _leave_node(d, node);
  }
}

static void _decode_version(Decoder* d, LlRules rules, Tree* tree, uint32_t version) {
  *d = (Decoder){.rules = rules, .bytes = tree->bytes.data, .at = version};
  _decode_scope(d, &rules[0]);
  d->decoded += d->at - version;
}
