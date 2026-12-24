# Post-process AST and validate it

`src/post_process.c`: passes run in the order listed; each returns `false` on the first error. `bool post_process(ParseState* ps)` runs them all.

### vpa: inline macros

`bool pp_inline_macros(ParseState* ps);`

1. Inline macro VPA rules. Macros may reference each other: topologically sort by dependency, report an error on cycles, then expand in topological order.
2. No repeated macro names. A macro can't be called like a scope: `parse.c` finds no scope of that name.
3. Replace the scope list with the non-macro scopes.

### ll: auto tag branches

`bool pp_auto_tag_branches(ParseState* ps);`

- Auto-tag an untagged branch by its first token or sub-rule name.
- Tags within one rule must be distinct; report conflicts.
- Keyword literals cannot induce a tag, so such branches need an explicit tag.

```conf
foo = a [
  @foo bar      # auto tag "foo" from the first token
  sub_rule      # auto tag "sub_rule" from the first sub-rule
  @foo : tag2   # "foo" is taken, so tag explicitly
  "a-keyword" : tag3
  : tag4        # epsilon branch needs a tag
]
```

Multiple alternatives in sequence are tagged branch by branch:

```conf
# gives b1..b4
foo = a [
  b1
  b2
] [
  b3
  b4
]
```

Tags become C identifiers in the generated header, so they must be valid identifiers and not C keywords (`src/c_keyword.c`).

### ll: extract common prefixes

`void pp_extract_prefixes(ParseState* ps);`

Neighbouring branches that begin with the same units become one branch, the rest goes to a nested group:

```conf
stmt = [
  @name "=" expr : assign   # [
  @name "(" expr ")" : call #   @name [ "=" expr : assign | "(" expr ")" : call ]
  @number                   #   @number
]                           # ]
```

- Units are the same if symbol, multiplier and separator are. Rules are not looked into, since they are nodes of the tree.
- Only neighbours: a branch between them comes first if it matches too.
- The user doesn't see it: same tags, same fields, same tree. The new branch has no tag.

### ll rule validity

`bool pp_validate_ll_rules(ParseState* ps);`

- `main` must exist.
- No repeated rule names.
- A rule `= sorry` must match a scope.
- Token and rule names become struct fields, so they must not be C keywords either. `@char : plain_char` is still an error: rename the token. `is` is taken by the tags.
- Rules become types, named in camel case: no two may get the same name, e.g. `foo_bar` and `fooBar`, nor one that the header has already, e.g. `tree` or `error`.

### ll: FIRST/FOLLOW conflicts

`bool pp_check_ll1_conflicts(ParseState* ps);`

For each rule, compute nullable, FIRST and FOLLOW.

- Two branches conflict when their FIRST sets overlap, or when a nullable branch's FOLLOW overlaps another branch's FIRST. Report the token and rule.
- `?`, `*`, `+` and interlace are branches too: one more round vs. stop. So `a+<@nl> @nl*` conflicts on `@nl`.
- A branch that can be empty must be the last one.
- Left recursion is an error: a rule must not reach itself before consuming a token, directly, through other rules, or after parts that can be empty. Repeating something that can be empty counts too.
- A rule that can never finish is an error, e.g. `a = @x a`. Look through scope calls here; a `sorry` rule can finish.
- For interlace `lhs*<rhs>` / `lhs+<rhs>`, report an error when both sides are nullable.
- Report rules unreachable from `main`.
- A rule's choices must fit in 32 bits ([tree](tree.md)); report the rule and its bit count.
- Skip `sorry` rules.
- Do not expand a call across a scope boundary: the scope token is the terminal.

### vpa scope validity

`bool pp_validate_vpa_scopes(ParseState* ps);`

- A `main` scope must exist, and must contain an `EOF` line.
- No repeated scope names, also when upper and lower case are the same: `SCOPE_FOOBAR`.
- `main` has no leader. A scope without a leader can't be called.
- A lookahead can only name a scope without a leader, and not `main`.
- A trial run must not start itself again before it has read anything.
- `.begin` is only for the leader of a scope.
- At most one `EOF` line per scope. It consumes nothing, so it needs `.end` or `.fail`.
- Every scope with a leader must have a `.begin` (or a user hook producing the `.begin` effect).
- Every scope must have one or more `.end` (or a user hook producing the `.end` effect).
- A leading `re` / `re_str` / `re_frag_id` before the scope bracket must match at least one character.
- Inside `{ ... }`, after macro expansion, at most one `re` / `re_str` / `re_frag_id` may be empty.
  - An empty branch is a fallback action; the following action must be `.end` or `.fail`.
- In a line that can match nothing, `EOF` included, no `.fail` behind an `.end`, effects of user hooks included: the scope
  is closed already, so at the end of input `.fail` would close the one around it.
- After macro expansion, a scope has at most 64 lines with a lookahead (`AUT_MAX_CONDITIONALS`), called leaders included. Plain lines are not limited.
- Actions on a scope call are an error, e.g. `foo @x` inside a scope: only the called scope's own actions run.
- Report scopes unreachable from `main`, by calls and lookaheads.

`bool pp_is_recursive_trial(ParseState* ps, VpaScope* scope);` is for a warning: the trial run can start itself again, so
nested ones may take exponential time ([vpa](vpa.md)).

### vpa & ll

`bool pp_match_scopes(ParseState* ps);`

- If a VPA scope has a same-name LL(1) rule, set `VpaScope.has_parser = true`.
- For the `main` scope, `has_parser` must be true.
- A scope for trial runs can't have a rule: it gives no tokens.
- For every VPA scope whose same-name LL(1) rule is not `sorry`, `used_set` must equal `emit_set` of that VPA scope.
  - `emit_set` contains tokens and scopes. Expand scopes that have no mapped LL(1) rule.
    - Exclude ignored tokens.
    - Include tokens emitted after the scope's `.begin`.
    - Tokens emitted after `.end` belong to the caller's set.
  - `used_set` contains tokens and scopes. Expand child rules that have no mapped VPA scope.
  - A user hook may or may not choose `.begin` / `.end`: what follows counts for both scopes.
  - Example:
    1. VPA `foo = /.../ { @a ... }`, `bar = /.../ { @b ... foo ... }`: `bar.emit_set = { @b, foo }`.
    2. LL(1) `foo = @a`, `baz = @c?`, `bar = foo @b baz`, with `baz` not a scope: `bar.used_set = { @b, @c, foo }`.
    3. The sets differ, so report that the VPA and LL(1) definitions do not agree.

### examples

`bool pp_check_examples(ParseState* ps);`

- `true` needs a hook that is used behind `&` or `!` and has no `%effect`. Effects must be in the `%effect` of the hook.
- One example per hook and text.

`int32_t pp_hook_without_example(ParseState* ps);` is for `nest p`: a hook whose result matters, but without an example, 0 = none.

### Acceptance criteria

- Macro inlining: recursion, and cascaded expansion (reorder macro definitions to exercise the topological sort).
- LL(1) conflicts: overlapping FIRST, nullable branch vs FOLLOW, repetition vs FOLLOW, empty branch not last, left recursion, nullable interlace.
- Rules that never finish: directly, through other rules, through a scope.
- Choices: 32 bits pass, 33 fail.
- Emit set: do not expand scopes that have a mapped LL(1) rule; expansion must terminate.
