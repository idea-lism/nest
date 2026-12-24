# Lexer tricks

## Trial runs

Sometimes the meaning of a bracket only shows much later. In Kotlin, both of these begin with `{`:

```
{ a, b -> a + b }     # a lambda with parameters
{ a }                 # none
```

LL(1) must decide at the `{`, but the `->` can be any number of tokens away. So let the lexer try it: read on as if it
were a parameter list, see if that works out, go back, and only then say which `{` it was.

```nest
main = {
  lambda              # first, so it wins if the trial says yes
  block
  ...
}

lambda = /{\s*/ &lambda_head .begin { ... }
block = /{\s*/ .begin { ... }

# what can stand between { and ->
lambda_head = {
  /\w+/               # a name
  type_head
  /\s*,\s*/
  /\s*->/ .end        # yes
}                     # anything else: no

type_head = /\s*:\s*/ .begin {
  /[\w.?*]+/
  brackets
  "" .end
}

brackets = /[(<]/ .begin {
  /[\w\s.,:?*]+/
  "->"                # a function type, its > closes nothing
  brackets
  /[)>]/ .end
}
```

| Text | Answer | |
|---|---|---|
| `{ a, b -> a }` | yes | |
| `{ m: Map<K, (A) -> B> -> m }` | yes | `brackets` skips the first arrow |
| `{ val f: (A) -> B = g }` | no | stops at the space behind `val` |
| `{ a }` | no | no line takes ` }` |
| `{ f(x) { y -> y } }` | no | stops at the `(` |

The parser then gets two different scopes, `lambda` and `block`, and stays LL(1).

How to write one:

- **List only what can stand there, in the right places.** The first thing that doesn't fit ends the trial. With a line
  like `/./`, each trial could run to the end of the file. And with one like `/[\w\s:]+/` for names and types,
  `{ val f: (A) -> B = g }` would be a lambda.
- **Skip, don't parse.** The answer is only yes or no, so `brackets` needn't know what is inside.
- **Same match, trial first.** Both leaders must match the same text: the longest match is chosen before any trial.
- **Watch out for trials in trials.** They work, but if one can start itself again, n nested brackets may take 2^n scans.
  `nest` warns about it. Small skipping scopes like `brackets` avoid it: they don't lead back to `lambda`.
- **A regexp is enough for short distances:** `ID &/\s*=/`. Use a trial for brackets of any depth.

Others do this too. Eclipse's Java compiler runs a second scanner and parser at a `(`, and puts an extra `BeginLambda` token
in front if they succeed. Kotlin's compiler tries the parameter list and rolls back without a `->`. Another way is to buffer
tokens: Postgres holds one, javac as many as it takes. nest doesn't, because the scope decides how text becomes tokens, so
those buffered before the scope is known could be the wrong ones.

## Counting in hooks

In Kotlin, the number of `$` in front of a string says how many a template needs:

```
$$"$a $$b"            # $a is text, $$b a template
```

A scope per number works for one or two. For any number, let a hook store it, and a predicate compare:

```nest
string = /\$*"/ .open_string .begin {
  /[^"$]+|\$+/ @text
  /\$+\{ID}/ &.is_template @ref
  /\$+\{ID}/ @text              # not enough $
  template
  /\$+{/ @text
  /"/ .close_string .end
}

template = /\$+{/ &.is_template .begin { ... }
```

Strings nest: `$$"$${ f("$x") } $$y"`. So one number is not enough, and `.close_string` must bring back the outer one.
But `save` returns a single `int32_t`, and the same number must mean the same state. So keep every state in a table and
never change it. The current state is an index:

```c
typedef struct {
  int32_t outer, dollars;
} Quote;

typedef struct {
  const char* text;
  Quote quotes[256]; // quotes[0]: outside of strings
  int32_t size;      // begins with 1
  int32_t current;
} State;

static int32_t dollars(State* s, CalcSpan span) {
  CalcSlice match = calc_slice(s->text, span);
  int32_t n = 0;
  while (match.s[n] == '$') { // something else always follows
    n++;
  }
  return n;
}

uint32_t calc_hook_open_string(void* data, CalcSpan span) {
  State* s = data;
  int32_t n = dollars(s, span);
  Quote q = {s->current, n ? n : 1};
  int32_t i = 1;
  while (i < s->size && (s->quotes[i].outer != q.outer || s->quotes[i].dollars != q.dollars)) {
    i++;
  }
  if (i == s->size) {
    assert(i < 256);
    s->quotes[s->size++] = q;
  }
  s->current = i;
  return 0;
}

uint32_t calc_hook_close_string(void* data, CalcSpan span) {
  (void)span;
  State* s = data;
  s->current = s->quotes[s->current].outer;
  return 0;
}

uint32_t calc_hook_is_template(void* data, CalcSpan span) {
  State* s = data;
  return dollars(s, span) >= s->quotes[s->current].dollars;
}

static int32_t save(void* data) { return ((State*)data)->current; }
static void load(void* data, int32_t current) { ((State*)data)->current = current; }

// calc_parse(tree, text, (CalcUser){&state, save, load});
```

- **Keep the table between edits.** Older versions of the tree refer to its indexes.
- **Two lines for the same match.** If the predicate fails, no shorter match is tried, so a second line must take the text.
- **Too many `$` are part of the match:** in `$$"$$$b"`, the first `$` is text, but `@ref` has all three.
- `nest p` can't count. It needs an example for each text: `%example "$$b" .is_template = true`.

## A `{` that isn't yours

```
class A(b: B) : B by b as C { ... }     # the class body, not a lambda for C
class A(b: B) : B by f({ 1 }) { ... }   # in brackets, { 1 } is a lambda
```

Behind `by` comes an expression, but outside of brackets its `{` belongs to the class. No lookahead is needed: give
`by` its own scope, without a line for `{`. That ends the scope, and the class goes on.

```nest
by_delegate = /by\s+/ .begin {
  *by_operand
  "" .end             # also at {
}

*by_operand = {
  ID @identifier
  as_type
  paren               # lambdas are fine in here
  by_if
  ...
}
```

- **Such scopes don't nest into normal ones.** `by if (c) a else b { ... }` needs its own `by_if`, `by_then` and `by_else`,
  made of `*by_operand`. In the normal `if`, `b { ... }` would be a call. The condition stands in brackets, so it is a normal
  expression.
- **They need their own rules.** A rule may only use what its scope emits, so `by_delegate = expression` is an error:
  `expression` has lambdas. A flat list is enough: `by_delegate = by_unit by_suffix*`.

The Kotlin grammar in `test/examples` has such a scope, still without `as_type` and `by_if`.
