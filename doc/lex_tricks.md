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
