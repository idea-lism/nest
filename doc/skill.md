# Skill: tricks and caveats

- [Caveats](#caveats): grammars that `nest` accepts, but that read the text wrongly or slowly. Check yours against them.
- [Tricks](#tricks): what to do when regexps are not enough.

## Caveats

### Wrong tokens

`nest` can't know what you mean, so there is no message for these. Try `nest p` on small inputs.

| Grammar | What happens | Instead |
|---|---|---|
| `/[a-z]+/ @name` before `"if" @kw_if` | `if` is always a name: of equally long matches, the first line wins | keywords first |
| `"if" !/\w/ @kw_if` before a name line | works, but the condition is useless: `iffy` is longer, so it is a name anyway | `"if" @kw_if` |
| `/\n/ @nl` and `/\s+/` | `\s` takes line breaks too. In front of an indented line it is longer, and `@nl` is lost | `/[ \t\r]+/` |
| `/-?\d+/ @number` | `3-1` is `3` and `-1`, without an operator | `/\d+/`, and a rule `"-" factor : negative` |
| `/\/\*.*\*\//` for comments | goes on to the last `*/` of the line, and never over a line break | a scope, below |
| `">>"` next to generics | `a<b<c>>` ends with a shift | only `">"`, and `">" ">" : shr` in front of `">" : gt`. Compare their spans to refuse `> >` |
| `/\w+/ @name` | `\w` is ASCII: `é` is a token error | `/[\w\{80}-\{10ffff}]+/` |

A comment is a scope without a rule. This also reports the ones that never end:

```
comment = "/*" .begin {
  /[^*]+|\*/
  "*/" .end
}
```

### Errors that spread

- **A forgotten quote takes the rest of the file,** if strings can contain line breaks. Let anything unknown end the string,
  and let the rule ask for the quote. Then the error stays in this line:

  ```
  string = /"/ .begin {
    /[^"\n]+/ @chars
    /"/ @close .end
    "" .end              # a line break: the rule misses its @close
  }

  string = @chars? @close
  ```

- **One syntax error empties its whole scope.** With `main` as the only scope, a mistake anywhere leaves no tree. Make scopes
  of what stands in brackets: blocks, lists, strings.

### LL(1) conflicts

`nest` reports these. The fixes for common prefixes and left recursion are in `nest h syntax`, here are more:

- **An assignment begins like an expression.** `path "=" expr` and `path` are fine as neighbours, but `@name "=" expr` and
  `path` are not. Allow more than you want, and check the left side in C:

  ```
  stmt = expr assign? ";"
  assign = "=" expr
  ```

- **A comma at the end of a list:** `@number*<","> ","?` can go two ways. Let the lexer drop the last one, by a line before
  the one of the normal comma:

  ```
  /,/ &/\s*]/           # no action
  ```

- **`else` without braces.** `"if" cond stmt else_part?` can go two ways, and no rule can fix that. Demand a block:
  `"if" cond block else_part?`.

### Slow parsers

The lexer is fast as long as it reads each character about once. The numbers are from small tests on an Apple M5 Max.

- **Regexps that read far, and then fail.** `/'[^#]*#/` with the fallback `/'/` reads to the end of the file at each `'` that has
  no `#`. The time grows with the square of the text: from 12 KB to 48 KB, it took 12 times as long. Make it a scope, which
  never goes back.
- **Conditions that read far.** `ID &/[^\n]*=/` reads the rest of the line for each name, `ID &/\s*=/` only what comes next.
  On a line of 20 KB, that is 0.5 against 27 MB/s.
- **Trials that fail late.** With a line that takes nearly everything, each trial goes on to the end of the file: 0.2 instead of
  31 MB/s. See [trial runs](#trial-runs) on how to write one.
- **Trials that start themselves.** 22 brackets in each other took 0.1 s, and each one more can double it. `nest` warns about
  it. Do take this warning seriously if others can send you texts.
- **One token per character.** `/[^"]/ @chars` made the tree 12 times larger than `/[^"]+/ @chars`, and took 3 times as long.
- **A rule for each precedence level.** Each number then stands in one node per level, even if there is no operator:

  | `5a5a5...` | MB/s | bytes of tree per number |
  |---|---|---|
  | 12 levels | 6 | 148 |
  | 3 levels | 21 | 40 |
  | flat | 37 | 9 |

  Few levels are fine. For many, parse a flat list, and sort out the precedence while you walk it:

  ```
  expr = unary+<op>
  op = [
    "+" : add
    "*" : mul
  ]
  ```

- **Recursion for lists.** `sum = @number rest?` with `rest = "+" sum` nests each element into the one before. The tree is 9
  times larger than for `sum = @number+<"+">`, and a function that walks it may overflow the C stack.
- **Regexps that must remember much.** `/[ab]*a[ab][ab][ab]/` needs twice the states for each `[ab]` more. With 12 of them the
  header has 1.5 MB. If `nest c` or your C compiler gets slow, look for a regexp with a `*` in front of something that it can
  match too.

### Slow edits

`conf_edit` keeps scopes that the edit doesn't touch. So your scopes decide how much there is to parse again. On 470 KB, with
one digit inserted into a list:

| Grammar | µs |
|---|---|
| no scopes but `main` | 4710 |
| a scope per list, 10000 of them in `main` | 685 |
| the same, with `"]" .end @close` | 5178 |
| the same, in groups of 100 with a scope of their own | 11 |

- **Make scopes of what nests,** also where the lexer doesn't need them. Each open scope is gone through again, so avoid one
  with thousands of direct children.
- **Nothing behind `.end`.** A scope whose last line does something behind `.end` is never kept. Write `"]" @close .end`, and
  use `@close` in the rule of the scope.
- **Conditions count as read.** If a scope looks far behind its end, or tries far, each edit there parses it again.
- **The same state is the same number.** A scope is only kept if `save` returns what it did before. If the state counts all
  names, one more name changes it for every scope behind, and none of them is kept. See
  [counting in hooks](#counting-in-hooks).

## Tricks

### Trial runs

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

### Counting in hooks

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

### A `{` that isn't yours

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
