#pragma once

#include "bitset.h"
#include "darray.h"
#include "ll.h"

// The prediction table: built by ll.c, turned into code by ll_gen.c. Below it, what the generators ask about rules.

typedef LlSymbol* LlSymbols;

typedef struct {
  LlSymbols symbols;
  Bitset* predict; // the terms that choose this production, 0 = end of scope
  int32_t choice;  // stored in the tree when not 0
  int32_t lhs_at;  // index of the repeated unit in symbols, -1 = none
  bool is_node;    // a rule or a repetition: a node in the tree
} LlProduction;
typedef LlProduction* LlProductions;

// A rule, a group or a multiplier. Rules come first, so a rule call is also a row symbol: -(row index + 1).
typedef struct {
  int32_t rule_id;
  int32_t source_line;
  int32_t source_col;
  int32_t choice_bitsize; // of a whole rule, 0 in other rows
  int32_t choice_offset;  // in bits, in the rule's choices
  bool reachable;
  bool nullable;
  bool can_finish;
  Bitset* first;
  Bitset* follow;
  Bitset* left; // -symbol of the rows it can reach before consuming a token
  LlProductions productions;
} LlRow;
typedef LlRow* LlRows;

struct LlTable {
  LlRows rows;
  LlSymbols scope_rows; // scope id => row symbol, 0 = none
};

// Bits for the branch number of a [ ... ] group, in the tree.
static inline int32_t ll_group_bitsize(const LlUnit* group) {
  int32_t bitsize = 0;
  for (size_t last = darray_size(group->branches) - 1; last; last >>= 1) {
    bitsize++;
  }
  return bitsize;
}

bool ll_is_optional(const LlUnit* unit);
bool ll_is_repetition(const LlUnit* unit);
int32_t ll_choice_bitsize(LlUnits units);
// The rule a symbol calls, NULL for tokens.
LlRule* ll_definition(LlRules rules, LlSymbol symbol);
