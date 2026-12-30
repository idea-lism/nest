# Server

`nest s` is a [language server](https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/)
for `.nest` files, on stdin and stdout.

## Goals

- All errors of a grammar while the user types, not only the first one.
- An edit is parsed as an edit ([tree](tree.md)): `nest` uses its own incremental parser.
- Any LSP client can use it, nothing is special to VS Code.

Not yet: outline, completion.

## Constraints

- The build of `nest` must not need a generated parser.
- Whether a grammar is valid must not differ from `nest v`.
- Memory stays bounded in a long session.
- LSP counts UTF-16 code units, the runtime codepoints. LSP also ends lines at a lone `\r`, `parse.c` only at `\n`.

## Decisions

- **The parser is `bootstrap.nest`, compiled at the start by MIR's JIT.** `nest` contains that file already, and it takes
  19 ms. Its hooks are C functions here, and their state, the quote character, is saved and loaded for edits.
- **Two checks after each change.** `parse_nest` and `post_process` decide if the grammar is valid, and explain best, but
  stop at the first error. The generated parser finds the others: 9 instead of 1 in a grammar with several mistakes.
  Of its errors, those on the same line as the first check's error are dropped.
- **The first check is not incremental**, since names are resolved across the whole text. All of `nest v` takes 7 ms for
  the kotlin grammar, 25 KB.
- **A tree that has grown to 8 times its first size is replaced** by a full parse in a new one. Old versions are never
  freed: in the pilot, 200 edits of a 224 KB text in a single scope took 214 MB.
- **Each change is answered with all diagnostics and the document version**, also without errors, so a client knows when
  the grammar is valid: no diagnostic is an error. The warnings of `nest v` are warnings.

## Definitions

`textDocument/definition` answers with all places a name leads to, but never with the clicked one:

- a token or literal: where the lexer emits it
- a rule, scope, macro or `%define`: its definition. A hook: its `%effect`
- the name in the definition of a scope: the rule that parses it, and back

Names are read from the text between child scopes in the tree, so syntax errors don't hide them.

## Tests

- Random changes, several per message: the same diagnostics as opening the final text.
- Characters outside of the BMP, `\r\n`, and an edit inside a string whose opening quote is outside of it.
- The same after the tree was replaced.
- Malformed messages end in exit code 1, not in a crash.
