### Overview

Parser generator combining visibly pushdown automata (VPA) and an LL(1) parser.

- VPA is a set of minimized DFAs with a scope stack
  - it emits a nested token stream
  - it can be extended by hooks and lookahead
- LL(1) works on the token level, not character level
  - whenever a token is created, it is fed to the LL(1) parser for that scope
  - scope isolation lets the parser recover and produce more than one error

`src/parse.c` reads `.nest` source by hand. The commands that generate code don't use the parser generated from
`bootstrap.nest`, since nest's own build would need it first. `nest s` compiles it at the start, to find all errors and
to parse edits ([server](server.md)). Tests and benchmarks compare the two.

1. a manual pushdown automaton lexes the source into a scoped token stream
2. a recursive descent parser parses each scope's token stream

```c
typedef char* Bytes;

// `%example`, below
typedef struct {
  Bytes text; // no NUL at the end
  int32_t hook_id;
  VpaActionUnits effects; // NULL = `true`
  uint32_t result;        // set by post_process
  int32_t source_line;
  int32_t source_col;
} HookExample;
typedef HookExample* HookExamples;

typedef struct {
  VpaGenInput vpa; // macros still in place, their scope_id is 0
  LlRules ll_rules;
  HookExamples examples;
  Symtab tags;      // from 1, 0 = untagged
  Bitset* literals; // ids of the tokens written as "...", named `lit.<text>`
  char error[256];  // "line:col: message", empty = none
} ParseState;

bool parse_nest(ParseState* ps, const char* src); // `src` is a ustr. false on error
void parse_state_free(ParseState* ps);            // in both cases
void parse_scope_free(VpaScope* scope);
// Only the first error is kept.
void parse_error(ParseState* ps, int32_t line, int32_t col, const char* fmt, ...);

// One line of `nest l`'s definitions, a ustr: what stands between the slashes of a regexp. NULL on error.
ReIr parse_regexp(ParseState* ps, const char* src, int32_t line, bool ignore_case);
```

It stops at the first error. Names are resolved at the end, so an undefined scope, rule or fragment is a parse error.
Token names must differ in more than case, since they are enum constants in C: `TOK_FOOBAR`.
A `b` (binary) regexp is an error for now: a scope is one automaton over codepoints.

The rest of this spec is about generated parsers.

`specs/bootstrap.nest` is the full syntax definition, in its own syntax.

### The nested word `[[vpa]]`

Visibly pushdown (nested word) definition, served as lexer.

Acts as a low-level ambiguity resolver; prefer the first-declared action when possible.

The lexer stays simple: it only solves the state and macro problem.

Hooks receive the match as a `Span`. With `%effect`, a hook returns a bitset of its declared effects, at most 32 (details in [vpa](vpa.md)).

`%example` gives the result of a user hook for one matched text. `nest p` uses it as a stub for the C function, and `nest w` for its `exampleHooks` ([wasm](wasm.md)):

```nest
%example "int" .is_type = true
%example "some_token" .some_hook = @foo_token
```

- `true`: for a hook behind `&` or `!`. For a hook with an `%effect`: one or more of its effects, joined by `|`.
- For any other text the hook returns 0.

A regexp of the lexer may be followed by a lookahead, either a regexp, a user hook or a scope to try: `&` must hold, `!` must not (details in [vpa](vpa.md)). `[[ll]]` has no lookahead predicates.

Semantics (also validated in [post process](post_process.md)):

- `main` is the entrance.
- User hooks fire during lexing for semantic actions (tracking definitions, resolving names, etc.); they affect the token stream only when combined with `%effect`.
- A scope is a union of `vpa_rules`.
  - if an LL(1) rule is defined with the same name, the scope takes up one token in the parent scope
  - otherwise the scope is flattened into the parent scope
- Greedy match: when no further transition is possible, the last minimum action wins (see MIN-RULE in [aut](aut.md)).
- Names shared between `[[vpa]]` and `[[ll]]`:
  - both LL(1) & VPA: the scope gets its own parser, fed token by token
  - non-LL(1) VPA: tokens feed the nearest enclosing parser
  - non-VPA LL(1): a normal LL(1) sub-rule
- In the `re` scope, `\{UPPER_CASED_ID}` interpolates a predefined regexp fragment.
  - `\{...}` with only hex digits is a codepoint, so `%define` rejects names like `ADD`.

Token stream at runtime, when `scope1` has an LL(1) rule and `scope2` does not:

```
tok1 tok2 scope1 tok7 tok8
            |
         tok3 tok4 (scope2 begins) tok5 tok6 (scope2 ends)
```

### The LL(1) parser `[[ll]]`

Define a grammar in the intersection of PEG and LL(1): both read it the same way. The concrete syntax is in `bootstrap.nest`.

Semantics (also validated in [post process](post_process.md)):

- There must be exactly one entrance rule named `main`.
- Branches must be distinguishable by their first token; conflicts are compile errors.
- Besides sequence and alternation, `join/interlace` interlaces the "operator" inside angle brackets with the base multi-unit.
- Each branch may be tagged with `: the_tag`; untagged branches are auto-tagged by [post process](post_process.md).

### Parsing model

- Parsers work on the scope level. The parent sees a sub-scope as a single token; the sub-scope's own parser consumes its content.
- Calling a rule that names a scope matches that scope's token. Any other call expands the rule in the current parser.
- Scope entry/exit, token feed, and error recovery: [vpa](vpa.md).
- Regexps are converted to [IR](re_ir.md) before VPA; `frag_ref` is resolved when VPA executes the IR.

### Token, hook, and action numbering

- Produced token ids and scope ids are non-zero and share one numbering; 0 is the sentinel.
- Builtin hook ids are fixed (see [vpa](vpa.md)); user-defined hooks are numbered after them.
- Unified `action_unit_id`: > 0 maps to a token id; < 0 maps to `-hook_id`.

### What is FORBIDDEN, a no-go

- Re-inventing regexp/lexer machine in parse.c
- Stub implementations

### Test

Should at least check these cases:

- `/[a-]/`, `/[-a]/` regexp with bad range, should report syntax error
- The parser generated from `bootstrap.nest` accepts and rejects the same sources, reads the same content, and finds the
  first error at the same place. Only for a bad `:` or `\{` it may point inside, `parse.c` at the start.
- Damaged sources end in an error at a place in the source, never in a hang or crash.
