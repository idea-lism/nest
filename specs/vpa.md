# Scoped lexer (VPA)

`vpa` compiles scoped regexps into per-scope DFAs and drives the character-level
scan. Its output is a stream of events (`token` / `hook`, with a source span),
not a token tree. Each event is fed immediately to the LL(1) parser of the
innermost active scope that has one; the scope stack is the feed path. No token
array or token chunk is materialized for parsing.

This spec fixes the input contract and VPA semantics only. Generation and
runtime output are [codegen](codegen.md) concerns.

## Input

An action is an ordered list of action units. A unit either emits a term or
runs a builtin/user hook.

```c
typedef enum {
  VPA_RE,        // regexp matcher; action_units normally holds its literal token
  VPA_CALL,      // call another scope
  VPA_MACRO_REF, // expanded by post_process; absent from VPA input
  VPA_EOF,       // matches end of input
} VpaUnitKind;

// > 0: term id (token or scope, see parse.md); < 0: -hook_id
typedef int32_t* VpaActionUnits;

typedef enum {
  VPA_LOOKAHEAD_NONE,
  VPA_LOOKAHEAD_POSITIVE, // &
  VPA_LOOKAHEAD_NEGATIVE, // !
} VpaLookaheadKind;

typedef struct {
  VpaLookaheadKind kind;
  ReIr re;          // regexp predicate, or one of:
  int32_t hook_id;  // user hook predicate
  int32_t scope_id; // trial run
} VpaLookahead;

typedef struct {
  VpaUnitKind kind;
  ReIr re;             // kind = VPA_RE
  VpaLookahead lookahead; // kind = VPA_RE
  bool binary_mode;    // 'b' mode
  int32_t call_scope_id;
  char* macro_name;    // kind = VPA_MACRO_REF, before post_process
  VpaActionUnits action_units;
  int32_t source_line; // diagnostics only; 0 = unknown
  int32_t source_col;
} VpaUnit;

typedef VpaUnit* VpaUnits;

typedef struct {
  int32_t scope_id;     // stable id used by the runtime
  char* name;           // owned
  VpaUnit leader;       // none: main, and scopes for trial runs
  VpaUnits children;    // body lines: regexp + actions, or scope call
  bool is_macro;        // removed by pp_inline_macros
  bool has_parser;      // same-name LL(1) rule exists, sorry included
  int32_t eof_action;   // action for VPA_EOF, 0 = none
  int32_t source_line;
  int32_t source_col;
} VpaScope;

typedef struct {
  int32_t hook_id;
  VpaActionUnits effects; // in declaration order; bit i of the hook result selects effects[i]
} EffectDecl;
typedef EffectDecl* EffectDecls;

typedef struct {
  VpaScope* scopes;
  EffectDecls effect_decls; // owned by ParseState
  Symtab tokens;            // owned by ParseState, 1-based
  Symtab hooks;             // owned by ParseState
  Symtab ignore_names;      // tokens suppressed from the feed
  const char* source_file_name;
  ReFrags re_frags;         // owned by ParseState
} VpaGenInput;
```

Preprocess once into an action table. The table is indexed by action id;
entry 0 is the empty action. Equal actions share an id, also those of different scopes.

```c
typedef struct {
  VpaActionUnits action_units; // not owned
  VpaLookahead lookahead;      // not owned
  int32_t begin_scope_id;      // target of .begin, -1 if none
} Action;
```

`end_scope_name` is gone: `.end` pops the runtime scope stack, so no generated
`parse_{name}` callback is needed.

## Actions

Units run in order.

- `id > 0` feeds the term to the active parser; ignored tokens are dropped
  before feeding.
- `id < 0` runs hook `-id`.
- Once `main` has ended, the rest of the action does not run.
- Builtins: `.begin` pushes a scope, `.end` pops and completes it, `.fail`
  raises a lexer error and skips the rest of the units.
- A user hook with `%effect` returns a bitset of its declared effects. Selected
  effects run in declaration order; 0 is a no-op; an undeclared bit is fatal.
  A hook without `%effect` has its return value ignored.
- The user defines hook `.is_type` as `int32_t <prefix>_hook_is_type(void* data, <Prefix>Span span)`: `data` is
  from the `<Prefix>User` given to `<prefix>_parse`, `span` the match. Hook predicates have the same form.
- An empty action is valid: consume input and commit progress without emitting
  a term or running a hook.
- Greedy match: run the DFA until it cannot move, then take the last accepting
  position. Of the actions accepting there, the smallest id whose lookahead
  holds wins ([aut](aut.md) MIN-RULE).

## Lookahead

A regexp line in a scope body, or a leader, may carry one lookahead, before its actions:

```nest
"if" !/\w/ @kw_if
ID &"(" @call_name
ID &.is_type @type_name
ID @id
```

- Atomic predicate: checked once, after the greedy match. It never shortens the
  match: `/\d+/ !/[a-z]/` on `12a` rejects `12` and does not retry `1`.
- If it fails for every line of the longest match, the empty line of the scope is next, as for any text no line matches.
- A regexp predicate tests the input after the match, zero width.
- A hook predicate holds if the hook returns non-zero for the matched range. It
  may run for actions that lose, so it must not have side effects.

## Trial runs

A regexp lookahead can't follow brackets to any depth. So a lookahead may also name a scope: lex on with it, feed
nothing, and keep only the answer.

```nest
lambda = /{\s*/ &lambda_head .begin { ... }
block = /{\s*/ .begin { ... }

lambda_head = {
  ID
  type_head
  /\s*,\s*/
  /\s*->/ .end
}
```

- The trial begins behind the match, in the body of the named scope. That scope has no leader and can't be called.
- Yes: the trial scope ends. The rest of that action does not run, as at the end of `main`.
- No: any lexer error, in inner scopes too: no match, `.fail`, an end of input that is not accepted.
- `&` holds on yes, `!` on no. The rest is as for other lookaheads: checked once, never shortens the match.
- Terms are dropped, so a trial can call scopes that normal lexing uses too. Their parsers don't run.
- Hooks run, since they may decide where a scope ends. `load` then restores the state that `save` gave before the trial.

The lookahead of a leader is checked in the calling scope, like that of a line, and counts for its limit of 64. If it
fails, the next line with the same match is tried: above, `block`.

A trial may start others. If it can start itself again, n nested ones may take 2^n scans, and n levels of the C stack,
which thousands overflow: `nest` warns about it. If it would do so before reading anything, it never ends: an error
([post process](post_process.md)).

`int64_t lex_try(int64_t lexer, int64_t scope_id)` is called by `lex_look`, 1 = yes. It runs on the same scope stack as
`lex_run`, and is over when that is back at its height.

Everything a trial reads counts as read by the calling scope, so an edit there runs the trial again ([tree](tree.md)).
A trial never adds or reuses pieces.

## Scopes and leader inlining

`main` is the entry and has no leader, like the scopes for trial runs. Every other scope has a leader regexp;
once it matches, the scope body is the union of its lines.

A scope call in a body inlines the callee's leader regexp. If that leader
matches, run the callee's leader actions, then continue with the callee's body.
Thus, for

```nest
s = /regex1/ .begin {
  /regex2/ .end
  a
}

a = /regex3/ .hook1 .begin {
  /regex4/ .end
}
```

the matcher for `s` is `/regex1/` followed by `/regex2/ | /regex3/`. Matching
`/regex3/` runs `.hook1` and then continues in `a`'s body.

`.begin` / `.end` push/pop the scope stack for every scope. `has_parser` only
controls whether `.begin` also attaches a new LL(1) parser instance.

## Token feed

- The innermost active parser receives every term. Scopes without a parser are
  transparent: their terms feed the nearest enclosing parser.
- `.begin` of a scope with a parser calls `ll_begin` ([ll](ll.md)): the parent
  gets one scope term and is suspended until `.end` calls `ll_end`.
- `.begin` / `.end` of a scope without a parser only move the scope stack.
- The scope's `eof_action`, if any, fires at end of input. It has `.end` or `.fail` ([post process](post_process.md)).

## Output contract

Each scope yields one DFA (they are merged, see [aut](aut.md)) and an EOF action id; actions with a lookahead are
conditional in [aut](aut.md). Term ids are the `action_unit_id` contract;
`TOK_*` / `HOOK_*` constants belong to codegen, not VPA.

`src/vpa_gen.c` turns them into MIR functions, the action table included ([codegen](codegen.md)):

```c
typedef struct {
  MIR_item_t scan; // int64_t lex_scan(int64_t lexer, int64_t scope_id): the action of the longest match, 0 = none
  MIR_item_t look; // int64_t lex_look(int64_t lexer, int64_t action_id): does its lookahead hold
  MIR_item_t act;  // void lex_act(int64_t lexer, int64_t action_id)
  MIR_item_t eof;  // int64_t lex_eof(int64_t lexer, int64_t scope_id): 0 = none
} VpaFuncs;

VpaFuncs vpa_gen(MIR_context_t ctx, VpaGenInput* input);
```

## Runtime

`src/lexer.c` drives them, and the parser. All state is in one struct: no globals, and only trial runs inside trial runs recurse.

```c
typedef struct {
  // scan, look, act, eof: as above
  int32_t (*hook)(void* user, int32_t hook_id, Span span); // calls the user's hooks
  int32_t main_scope_id;
} LexCode;

// What hooks work with.
typedef struct {
  void* data;
  int32_t (*save)(void* data); // same number = same state. NULL if hooks keep no state
  void (*load)(void* data, int32_t state);
} LexUser;

// An older version, and how its text became the new one.
typedef struct {
  uint32_t version;
  Span replaced;         // in the old text
  int32_t inserted_size; // codepoints in the new text instead
} LexEdit;

// Parse a ustr and return the new version. With an edit, scopes it does not affect are taken from the older version.
uint32_t lex_run(const LexCode* code, const LlCode* parser_code, Tree* tree, const char* text, const LexEdit* edit,
                 LexUser user);
```

- `save` runs at the start and the end of every scope with a parser. An edit loads the state of `main`'s start first, and
  the end state of each scope it skips.
- A hook may only depend on the matched text and its state, not on positions or the text around: it does not run for
  skipped scopes ([tree](tree.md)).

## Errors

Lexer errors are recoverable: report, skip one codepoint (or the `.fail` match,
if not empty), stay in the scope. Adjacent errors in one scope merge into one. If a scope does
not accept end of input, report, close it, and try the enclosing scope. The parser reports nothing about its end then.

An undeclared `%effect` bit is fatal.

Parse errors: [ll](ll.md).

## Tests

- Nested scopes, leader inlining, and a scope call from inside a body.
- Empty-action branches, ignored tokens, and EOF actions.
- Lexing goes on after each kind of lexer error, `.fail` on an empty match included.
- `%effect` results: 0, one bit, several bits, an undeclared bit.
- Lookahead: regexp and hook, `&` and `!`, at end of input, fallback to the next
  action on the same state.
- Trial runs: yes and no at each kind of end, at any depth; `.end .end`; hook state after a trial; a trial inside a
  trial; nothing in the feed trace; random edits inside the text a trial has read.
- Feed trace `(scope, term)` for scopes with and without parsers; no token-tree
  assertion.
