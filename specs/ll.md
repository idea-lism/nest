# LL(1) parser

Classical, input driven LL(1) parser.

- `src/ll.c`, compile time: `[[ll]]` rules → prediction table.
- `src/ll_gen.c`, compile time: table → the MIR function `ll_expand` ([codegen](codegen.md)).
- `src/ll_parser.c`, runtime: the lexer pushes terms in, the parser writes the [tree](tree.md). No token array.

## Compile time

```c
// > 0: term id (token or scope, see parse.md); < 0: -rule_id
// A call to a rule that names a scope is a term.
typedef int32_t LlSymbol;

typedef enum { LL_ONCE, LL_MAYBE, LL_STAR, LL_PLUS } LlMultiplier;

typedef struct LlBranch* LlBranches;

typedef struct {
  LlSymbol symbol;     // 0 for a [ ... ] group
  LlBranches branches; // the group, always LL_ONCE
  LlMultiplier multiplier;
  LlSymbol separator;  // the interlace rhs, 0 = none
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

// Add `ll_expand` to the current module. `literals`: ids of the tokens written as "...".
MIR_item_t ll_gen(MIR_context_t ctx, LlTable* table, Bitset* literals);
```

## Runtime

```c
// Span, Tree and TreeChild: see tree.md

typedef struct {
  void (*expand)(int64_t parser, int64_t symbol, int64_t term_id); // ll_expand
  int32_t rule_size; // rule ids are at most this. Groups and repetitions come behind them
} LlCode;
typedef struct LlParser LlParser;

// Errors go to the tree.
LlParser* ll_new(const LlCode* code, Tree* tree);
void ll_del(LlParser* p);

void ll_begin(LlParser* p, int32_t scope_id, Span leader);
void ll_feed(LlParser* p, int32_t token_id, Span span);
void ll_end(LlParser* p, Span closing);
// At the end of input. The lexer has reported it, so what is missing in the scope is no error of its own.
void ll_unclosed(LlParser* p, Span closing);

// A whole scope from an older version. `child` is where it starts now.
void ll_reuse(LlParser* p, int32_t scope_id, Span leader, TreeChild child);
```

- `ll_begin` also feeds the scope term to the enclosing parser, so nodes come in source order.
- A scope is one node.
- `ll_expand` replaces a rule on the stack with the symbols of the branch the term chooses, and writes the node's start and choices.
- Where a rule ends, the stack holds its rule id, so an error knows the rule it is in.
- All open scopes share one stack, and repetition does not grow it.

## Errors

At most one error per scope: report it, drop the scope's remaining tokens. Child scopes are still parsed, to report their errors.

The scope is failed in the [tree](tree.md), the enclosing one goes on.

An error tells what was expected: the first symbol on the stack that can't be empty. A token, a scope or a rule. What is
optional in front of it is left out: in `x = 1 2;` that is `;`, though an operator fits too.

- No search is needed. A term that doesn't fit chooses the empty branch wherever there is one, so it stops at that symbol.
- The rule of the error is the one that this symbol belongs to: the innermost one that is not complete. Above, that is
  the assignment, not the expression.
- Nothing is expected if the scope could have ended, or if the symbol has no name: a group, or a repetition with `+`.

A `sorry` scope drops its tokens the same way, without the error.

## Tests

- FIRST/FOLLOW and trees against a brute-force reference, on random grammars.
- Constant stack depth over a long repetition.
- Errors in parent and child scopes are all reported.
- What was expected, and in which rule, against a brute-force reference on random grammars.
