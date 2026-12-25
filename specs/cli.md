# CLI

`nest` command line tool. Lexers and parsers are generated through MIR ([codegen](codegen.md)).

## Subcommands

| command | input | output |
|---|---|---|
| `nest l <token_defs.txt> [-m i]` | source on stdin | token list (text) on stdout |
| `nest v <grammar.nest>` | — | nothing if the grammar is valid, else the first error on stderr |
| `nest p <grammar.nest>` | source on stdin | AST (text) on stdout, or errors on stderr |
| `nest c <grammar.nest> -p <prefix> [-o <file>]` | — | a C header: `<file>`, or `<prefix>.h` in the current directory |
| `nest w <grammar.nest> -o <file>` | — | a JS module with the parser as wasm, and its types ([wasm](wasm.md)) |
| `nest s` | LSP messages on stdin | LSP messages on stdout ([server](server.md)) |
| `nest h syntax` | — | prints `doc/nest_syntax.md`, then `specs/bootstrap.nest` as its last section |
| `nest h skill` | — | prints `doc/skill.md`: caveats and tricks |
| `nest h usage` | — | prints `doc/usage.md`: how to use the generated code |

- `-o <file>`, or `--output=<file>`: `-` is stdout. Nothing is written if the grammar has an error.
- `v`, `c` and `w` read the grammar from stdin if `<grammar.nest>` is `-`. Messages then call it `stdin`.

`nest l` and `nest p` are test drivers: they compile in memory with MIR's JIT, writing no files. The AST and error formats are those of [example test](example_test.md).

`v`, `p`, `c` and `w` print `<file>:<line>:<col>: warning: <message>` on stderr if a trial run may take exponential time
([post process](post_process.md)). The exit code stays 0.

`nest p` can't run the user's C hooks: `%example` lines give their results ([parse](parse.md)). A hook whose result matters
(it has an `%effect`, or is used behind `&` or `!`) but has no example is an error.

## lex

- `token_defs.txt`: one regexp per line, as between the slashes in a grammar; each line gets an `action_id`, starting from 1. Empty lines don't count.
- `-m i`, or `--mode=i`: case-insensitive.
- output: one token per line, `<action_id> "<matched text>"`, escaped as in [example test](example_test.md).
- where nothing matches, or only the empty text: `<line>:<col>: token error` on stderr, go on behind it.

## parser

- `-p <prefix>`, or `--prefix=<prefix>`: required. Generated functions are prefixed `<prefix>_`.
  - must match `[a-zA-Z]\w*`, max 64 chars.
  - `parse`, `ustr`, `load`, `lex`, `ll`, `tree` are reserved: report "prefix name reserved" and exit.
- Pipeline: parse `.nest` → post_process → LL(1) analysis → vpa_gen → MIR → C.

### generated `<prefix>.h`

Single self-contained header. Including it gives the declarations and the [tree](tree.md) API. One `.c` file defines `<PREFIX>_IMPLEMENTATION` first to get the code too:

- the runtime.
- the grammar's lexer and parser, as C translated from MIR.
- the input is the whole text as a `ustr`, no read callback.
- `<prefix>_tok_name()`: maps every `<PREFIX>_TOK_*` and `<PREFIX>_SCOPE_*` id to its name.
- the API, next to the getters:

```c
char* calc_ustr_new(size_t bytesize, const char* text); // NULL if it is not UTF-8
void calc_ustr_del(char* text);
CalcSlice calc_slice(const char* text, CalcSpan span); // the bytes of a span

CalcTree* calc_tree_new(void); // holds all versions
void calc_tree_del(CalcTree* tree);

// `user`: data for the hooks, and `save` / `load` of their state (see vpa.md)
CalcVersion calc_parse(CalcTree* tree, const char* text, CalcUser user);
CalcVersion calc_edit(CalcTree* tree, const char* text, CalcEdit edit, CalcUser user);
CalcError* calc_errors(const CalcTree* tree, CalcVersion version, int32_t* size); // free() the result
```

- `main(argc, argv)`, only with `<PREFIX>_MAIN` defined, for tests: reads file `argv[1]` with `ustr_from_file`, runs `<prefix>_parse()`, prints errors, token list, and AST in the [example test](example_test.md) format.

## example

`examples/simple_nest`: `nest c` on a grammar with C-like integer arithmetic and `if () { ... }`, `else { ... }`, `while () { ... }`; each block is a scope.

Its build script compiles, doesn't run, and honors:

```sh
CC="${CC:-cc}"
CFLAGS="${CFLAGS:--std=c23 -O0 -g}"
```

`examples/.gitignore` ignores built results.
