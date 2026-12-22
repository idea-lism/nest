# LL(1) parser

Classical, input driven LL(1) parser.

- `src/ll.c`, compile time: `[[ll]]` rules → prediction table → [codegen](codegen.md).
- `src/ll_parser.c`, runtime: the lexer pushes terms in, the parser pushes events out. It stores neither tokens nor a tree.

## Compile time

```c
// > 0: term id (token or scope, see parse.md); < 0: -rule_id
// A call to a rule that names a scope is a term.
typedef int32_t LlSymbol;

typedef enum { LL_ONCE, LL_MAYBE, LL_STAR, LL_PLUS } LlMultiplier;

typedef struct LlBranch* LlBranches;

typedef struct {
  LlSymbol symbol;     // 0 for a [ ... ] group
  LlBranches branches; // the group
  LlMultiplier multiplier;
  LlSymbol separator;  // the interlace rhs, 0 = none
  int32_t source_line;
  int32_t source_col;
} LlUnit;
typedef LlUnit* LlUnits;

typedef struct LlBranch {
  LlUnits units;
  int32_t tag_id;
} LlBranch;

typedef struct {
  char* name;
  int32_t scope_id; // same-name VPA scope, 0 = none
  bool is_todo;
  LlUnits units;
  int32_t source_line;
  int32_t source_col;
} LlRule;
typedef LlRule* LlRules; // rule_id = index + 1

typedef struct {
  int32_t rule_id;
  int32_t term_id;
  int32_t source_line;
  int32_t source_col;
} LlConflict;

typedef struct LlTable LlTable;

// NULL on conflict. Also serves pp_check_ll1_conflicts.
LlTable* ll_compile(LlRules rules, LlConflict* conflict);
void ll_table_del(LlTable* table);
```

## Runtime

```c
typedef struct {
  int32_t start; // codepoint offsets
  int32_t end;
} Span;

typedef enum {
  LL_ENTER, // rule id
  LL_TAG,   // tag id
  LL_TERM,  // token id
  LL_EXIT,
  LL_ERROR, // rejected term id, 0 = scope ended too early
} LlEventKind;

typedef struct {
  LlEventKind kind;
  int32_t id;
  Span span;
} LlEvent;

typedef void (*LlListener)(void* userdata, LlEvent event);

typedef struct LlCode LlCode; // the generated functions
typedef struct LlParser LlParser;

LlParser* ll_new(const LlCode* code, LlListener listener, void* userdata);
void ll_del(LlParser* p);

// Terms that can come next in the current scope, for error messages. Caller frees the darray.
int32_t* ll_expected(LlParser* p);

void ll_begin(LlParser* p, int32_t scope_id, Span leader);
void ll_feed(LlParser* p, int32_t token_id, Span span);
void ll_end(LlParser* p, Span closing);
```

- `ll_begin` also feeds the scope term to the enclosing parser, so events come in source order.
- A scope is one node: ENTER / EXIT, no extra TERM.
- All open scopes share one stack, and repetition does not grow it.

## Errors

At most one error per scope: report it, exit the open rules, drop the scope's remaining tokens. Child scopes are still parsed. ENTER / EXIT always balance.

A `TODO` scope drops its tokens the same way, without the error.

## Tests

- FIRST/FOLLOW and events against a brute-force reference, on random grammars.
- Constant stack depth over a long repetition.
- Balanced events after errors in parent and child scopes.
