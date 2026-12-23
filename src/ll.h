#pragma once

#include <stdbool.h>
#include <stdint.h>

// > 0: term id (token or scope, see parse.md); < 0: -rule_id
// A call to a rule that names a scope is a term.
typedef int32_t LlSymbol;

typedef enum { LL_ONCE, LL_MAYBE, LL_STAR, LL_PLUS } LlMultiplier;

typedef struct LlBranch* LlBranches;

typedef struct {
  LlSymbol symbol;     // 0 for a [ ... ] group
  LlBranches branches; // the group, always LL_ONCE
  LlMultiplier multiplier;
  LlSymbol separator; // the interlace rhs, 0 = none
  int32_t source_line;
  int32_t source_col;
} LlUnit;
typedef LlUnit* LlUnits;

typedef struct LlBranch {
  LlUnits units;
  int32_t tag_id; // 0 = none: it holds branches with a common prefix
  int32_t source_line;
  int32_t source_col;
} LlBranch;

typedef struct {
  char* name;
  int32_t scope_id; // same-name VPA scope, 0 = none
  bool is_sorry;
  LlUnits units;
  int32_t source_line;
  int32_t source_col;
} LlRule;
typedef LlRule* LlRules; // rule_id = index + 1

// The first one is reported, in this order.
typedef enum {
  LL_UNREACHABLE,
  LL_TOO_MANY_CHOICES,
  LL_NULLABLE_INTERLACE,
  LL_LEFT_RECURSION,
  LL_NEVER_FINISHES,
  LL_EMPTY_NOT_LAST,
  LL_CONFLICT,
} LlErrorKind;

typedef struct {
  LlErrorKind kind;
  int32_t rule_id;
  int32_t term_id;        // LL_CONFLICT
  int32_t choice_bitsize; // LL_TOO_MANY_CHOICES
  int32_t source_line;
  int32_t source_col;
} LlError;

typedef struct LlTable LlTable;

// NULL on error. Also serves pp_check_ll1_conflicts.
LlTable* ll_compile(LlRules rules, LlError* error);
void ll_table_del(LlTable* table);
