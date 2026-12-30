## Example Tests

End-to-end tests for `nest c` generated parsers.
Each test compiles a `.nest` grammar, feeds inputs, and checks output against expected files.

### Directory layout

```
test/examples/
  <name>/
    grammar.nest          # the grammar under test
    <case>.input          # one input file per test case
    <case>.expected       # expected combined output for that input
```

One grammar can have many `<case>` pairs.
`<case>` is any stem — `basic`, `empty`, `error`, etc.

### Expected file format

```
<errors lines>
------
<token list>
------
<parse tree>
```

Three sections separated by a line containing exactly `------`.

1. **errors** — in source order (may be empty, separator still required):
   - `<line>:<col>: token error`
   - `<line>:<col>: [<scope> > <rule>]: syntax error at <term>, expected <term or rule> (<scope> opened at <line>:<col>)`
   - `<line>:<col>: [<scope> > <rule>]: ends too early, expected <term or rule> (<scope> opened at <line>:<col>)`
   - `<line>:<col>: unclosed <scope> (opened at <line>:<col>)`

   Left out: ` > <rule>` if it is the rule of the scope, `, expected ...` if there is none ([ll](ll.md)), and
   `(... opened at ...)` for `main`. Terms are `@name` for a token, `";"` for a literal, `name` for a scope.

   ```
   3:9: [block > stmt]: syntax error at @number, expected ";" (block opened at 1:12)
   1:9: [main > let_decl]: syntax error at @semi, expected expr
   1:4: [main > assign_stmt]: ends too early, expected @semi
   1:11: unclosed block (opened at 1:6)
   ```
2. **Token list** — one token per line, indented by VPA scope depth.
   Each line: `<indent><token_name> "<matched text>"`. It goes on after an error.
3. **Parse tree** — tree defined by parsing rules, indented by nesting depth.
   Interior nodes are rule names; leaves are token names (no matched text). Empty if there are errors.

#### Multipliers and alternation in the parse tree

- `*` / `+`: each match of the inner rule appears as a direct child of the parent — no synthetic wrapper node.
- `?`: the child is present or absent — no wrapper.
- `[...]` alternation: only the matched branch appears.

Example (`main = stmt*`, `stmt = [if_stmt, assign_stmt]`):

```
------
@kw_if "if"
@lparen "("
@ident "x"
@rparen ")"
  @lbrace "{"
  @ident "y"
  @assign "="
  @number "1"
  @semi ";"
  @rbrace "}"
------
main
  stmt
    if_stmt
      @kw_if
      @lparen
      expr
        @ident
      @rparen
      block
        @lbrace
        stmt
          assign_stmt
            @ident
            @assign
            expr
              @number
            @semi
        @rbrace
```

### Generated program

The `<prefix>.h` from `nest c`, compiled with `<PREFIX>_IMPLEMENTATION` and `<PREFIX>_MAIN`, prints all three sections and both separators, so its captured output matches the expected format directly.
Token text is quoted; ASCII control bytes (`0x00`-`0x1f` and `0x7f`) are printed as lowercase hex escapes (`\xNN`).

### Test runner

`scripts/test_examples` iterates every directory under `test/examples/`.

For each directory:

1. Run `nest c grammar.nest -p <name>` (prefix = directory name).
2. Compile `<name>.h` as C with `$CC` (default `cc`).
3. For each `*.input` file, run the binary with the file name as `argv[1]`.
4. Diff combined output against the matching `*.expected` file.
5. For success cases (expected output has no errors before the first `------`), validate that parse-tree token leaves are exactly the tokenizer output tokens (after `%ignore` suppression), in the same order and with no missing or extra tokens. Not for grammars with a `sorry` rule, which keeps no tokens.
6. Run `nest p` on the same input: same errors on stderr, same tree on stdout.
   Both programs exit with 1 if there are errors, else with 0.
7. Report pass/fail per case; exit non-zero if anything failed.

Temp build artifacts go in a scratch directory and are cleaned up.

### Invocation

```sh
scripts/test_examples          # uses build/debug/nest
scripts/test_examples release  # uses build/release/nest
```

`scripts/test` runs it too.

On failure, print directory name, case name, and a unified diff.
