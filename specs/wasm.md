# wasm

`nest w` compiles a grammar ahead of time into one `.wasm` file, for the workbench of the [VS Code extension](vscode.md).

## Goals

- Try a grammar on a text without a C compiler, and without a process per parse.
- Tokens, scopes and errors with their positions: what highlighting needs.
- All in one: `nest w` needs nothing but `nest`, and its output nothing but a small loader.

Not yet: the tree, edits, the user's C hooks.

## Constraints

- `nest` stays a native program. MIR only gets an output format ([codegen](codegen.md)), and never runs as wasm.
- The runtime must fit the code that calls it, whatever version of `nest` is installed.
- The loader is part of the extension, so it can be older or newer than `nest`. It must notice.
- A crash or an endless trial run must not take the editor down.

## Decisions

- **Two modules in one file, no linking by `nest`.** The file is the generated module. `nest` appends the runtime,
  which it contains as a wasm module, and a description as custom sections. The loader connects them.
- **The runtime is built from the same C as that of `nest c`**, when `nest` is built ([building](building.md)). It calls
  only 10 functions of libc, so it brings its own small ones: no WASI, no SDK.
- **Hooks work as in `nest p`**: `%example` gives their results. `nest w` fails where `nest p` would, if one has none.
- **Ignored tokens are reported too**, or comments would have no color. The parser still doesn't get them.
- **Always a full parse.** After an edit, skipped scopes would not report their tokens. The pilot parsed 276 KB in 10 ms.

## The file

| | content |
|---|---|
| exports | the functions of [vpa](vpa.md) and [ll](ll.md): `lex_scan`, `lex_look`, `lex_act`, `lex_eof`, `ll_expand` |
| imports | `memory` and the runtime functions, from module `nest` |
| section `nest.runtime` | the runtime. It imports `hook(hook_id, start, end)` and `fatal(message)` from the loader |
| section `nest.grammar` | JSON: `format`, the names of tokens and scopes by id, which are ignored, and the examples |

`format` is a number that changes with anything the loader relies on. A loader refuses other formats.

## Loader

`vscode/src/parser.js`, without dependencies:

```js
const parser = await loadParser(bytes);
const { terms, errors } = parser.parse(text);
// terms:  [{ name, isScope, isIgnored, start, end }], by start, a scope before what is inside
// errors: [{ kind, scope, term, start, end, message }], messages as in `nest p`
```

- Positions are UTF-16 offsets, as in JS strings.
- A scope reaches from its leader to its end, or to the end of the text if it is not closed. `main` is left out.
- A fatal error throws, then the parser can't be used any more.

## Pilot

A throwaway version, with the front end of `nest` in wasm too, gave the same trees as `nest p` on all 53 inputs without
errors in `test/examples/`. A complete calc parser took 47 KB. It was built with Zig and its libc: clang with `wasm-ld`
and our own libc functions are not tried yet.

## Tests

- `scripts/test_wasm`: for each input in `test/examples/`, errors and token list are those of the `.expected` file, once
  ignored tokens are left out.
- Modules of random scopes are valid wasm.
- Ignored tokens, nested and unclosed scopes, trial runs, characters outside of the BMP.
- Our `malloc`, `realloc` and `free` under random calls. A fatal error reaches JS with its message.
