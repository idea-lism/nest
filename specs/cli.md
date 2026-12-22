# CLI

`nest` command line tool. No clang, no LLVM IR: lexers and parsers run as bytecode on the runtime VM ([vm](vm.md)).

## Subcommands

| command | input | output |
|---|---|---|
| `nest l <token_defs.txt> [-m <regexp_case_mode>]` | source on stdin | token list (text) on stdout |
| `nest v <grammar.nest>` | source on stdin | Validation of the grammar on stdout |
| `nest p <grammar.nest>` | source on stdin | AST (text) on stdout |
| `nest c <grammar.nest> -p <prefix>` | — | `<prefix>.c` in the current directory |
| `nest h` | — | prints `doc/nest_syntax.md` |
| `nest r` | — | prints `specs/bootstrap.nest` |

`nest l` and `nest p` are test drivers: they compile in memory and run the VM directly, writing no files. The AST format is the parse tree section of [example test](example_test.md).

## Common options

- `-v <level>`, or `--verbose=<level>`: verbose output (prints each step).

## lex

- `token_defs.txt`: one regexp per line; each line gets an `action_id`, starting from 1.
- `-m <regexp_case_mode>`: `i` case-insensitive, `b` binary.
- output: one token per line, `<action_id> "<matched text>"`, escaped as in [example test](example_test.md).

## parser

- `-p <prefix>`, or `--prefix=<prefix>`: required. Generated functions are prefixed `<prefix>_`.
  - must match `[a-zA-Z]\w*`, max 64 chars.
  - `parse`, `ustr`, `load`, `lex` are reserved: report "prefix name preserved" and exit.
- Pipeline: parse `.nest` → post_process → LL(1) analysis → vpa_gen → bytecode.

### generated `<prefix>.c`

Self-contained program, no header or library needed: `cc -std=c23 <prefix>.c`. Contains:

- the runtime VM.
- the grammar's bytecode (lexer tables + LL(1) parse program).
- `int32_t <prefix>_next_cp(void* userdata)`: userdata points to a struct holding a `UstrIter`; returns the next codepoint via `ustr_iter_next`, or EOF.
- `tok_name()`: maps every `TOK_*` id to its lowercase name.
- `main(argc, argv)`: reads file `argv[1]` with `ustr_from_file`, runs `<prefix>_parse()`, prints errors, token list, and AST in the [example test](example_test.md) format.

## example

`examples/simple_nest`: `nest c` on a grammar with C-like integer arithmetic and `if () { ... }`, `else { ... }`, `while () { ... }`; each block is a scope.

Its build script compiles, doesn't run, and honors:

```sh
CC="${CC:-cc}"
CFLAGS="${CFLAGS:--std=c23 -O0 -g}"
```

`examples/.gitignore` ignores built results.
