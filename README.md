# nest

Super fast parser generator.

## Install

Download the package for your system from the [releases](https://github.com/idea-lism/nest/releases/latest):

| Package | Runs on |
|---|---|
| `nest-<version>-macos-arm64.tar.gz` | Apple silicon, macOS 11 or later |
| `nest-<version>-linux-x86_64.tar.gz` | x86-64 with AVX2, glibc 2.34 or later (Ubuntu 22.04, Debian 12) |
| `nest-<version>-windows-x86_64.tar.gz` | x86-64 with AVX2 |

It holds a single executable, with all documentation inside:

```sh
tar -xzf nest-*.tar.gz
cd nest-*/
./nest h usage
```

If macOS blocks it: `xattr -d com.apple.quarantine nest`.

## Quick start

A grammar, `sum.nest`:

```nest
[[vpa]]
main = {
  /\d+/ @number
  "+" @plus
  /\s+/
  EOF .end
}

[[ll]]
main = @number+<@plus>
```

Try it, then generate the parser. You need a C compiler only to use `sum.h`:

```sh
echo '1 + 2 + 3' | ./nest p sum.nest    # prints the tree
./nest c sum.nest -p sum                # writes sum.h
```

Next: `./nest h syntax` for grammars, `./nest h usage` for a complete C program.

## Build

To build `nest` itself, you need clang, Ruby, unzip, [Ninja](https://ninja-build.org/) and `wasm-ld`, a part of LLVM's `lld`:
`brew install lld`, or `apt install lld`. If it has another name, set `WASM_LD`.
The clang must know wasm. Apple's does since Xcode 27. With an older one, run `brew install llvm` and set
`CC=$(brew --prefix llvm)/bin/clang`.

```
ruby config.rb debug    # or: ruby config.rb release
ninja
```

## Test

```
scripts/test            # release mode
scripts/test debug      # debug mode with sanitizers
scripts/test_wasm       # the output of nest w. Needs Node.js 24 or later
```

## Usage

### Run a lexer (for test, usually)

Given a file with one regex per line (`token_defs.txt`):

```
if
else
while
[a-zA-Z_]\w*
\d+
\s+
```

Run it:

```
nest l token_defs.txt <some_source_file
```

Each line is assigned an `action_id` starting from 1. Outputs token list in text form.

Options:

- `-m i` — case-insensitive

### Run a parser (for test, usually)

```
nest p grammar.nest <some_source_file
```

Outputs AST in text form. Hooks written in C can't run here, `%example` lines in the grammar stand in for them.

### Parser generation

Compile a `.nest` syntax file to a C header

```
nest c grammar.nest -p calc
```

This produces `<prefix>.h` (here `calc.h`), a single self-contained header. In one `.c` file, include the implementation too:

```c
#define CALC_IMPLEMENTATION
#include "calc.h"
```

Options:

- `-p <prefix>` — generated function prefix (required; must match `[a-zA-Z]\w*`, max 64 chars)
- `-o <file>` — write to this file instead, or to stdout if it is `-`

With `-` as grammar, `nest c`, `nest w` and `nest v` read it from stdin.

The generated `<prefix>.h`:

- Declares `<prefix>_parse()`, `<prefix>_edit()` to parse again after an edit, and getters for the tree
- Provides `<prefix>_tok_name()`, the name of every `<PREFIX>_TOK_*` and `<PREFIX>_SCOPE_*` id
- With `<PREFIX>_MAIN` defined, `main()` reads the file named by `argv[1]`, runs `<prefix>_parse()`, and prints errors, token list, and AST

### JS

```
nest w grammar.nest -o grammar.mjs
```

A JS module with the parser as wasm in it, and its types for TypeScript in `grammar.d.mts`. It has a tree, edits and hooks, like the
C header, and needs an engine with 64-bit memory for wasm: Chrome 133, Firefox 134, Safari 27.3, Node 24, or later. See
`nest h usage`.

### Editors

```
nest s
```

A [language server](https://microsoft.github.io/language-server-protocol/) for `.nest` files, on stdin and stdout: all errors of a
grammar while you type. The VS Code extension in [vscode](vscode/README.md) uses it, and has a workbench to try a grammar on a
text.

### Documentation

```
nest h syntax    # the syntax of grammars, and their complete grammar
nest h skill     # caveats: wrong and slow grammars. Tricks for hard cases
nest h usage     # how to use the generated code
```

## Examples

### Full parser (`examples/simple_nest`)

An interpreter for integer arithmetic with `if`, `else` and `while`. `grammar.nest` is the syntax, `main.c` walks the tree
with the generated getters.

```sh
examples/simple_nest/build.sh
echo 'n = 5; f = 1; while (n > 1) { f = f * n; n = n - 1; }' | examples/simple_nest/main
```

The build script uses the debug build of `nest`. Override it with `NEST=path/to/nest`, and the compiler with `CC` and `CFLAGS`.

## Benchmarks

nest against [PackCC](https://github.com/arithy/packcc) and [tree-sitter](https://tree-sitter.github.io/), on an Apple M5 Max:

**calc.txt, 224 KB**

|  | MB/s | memory KB | edit µs | generate ms | compile ms | binary KB |
|---|---|---|---|---|---|---|
| nest | 58.5 | 7616 | 3743 | 3 | 253 | 53 |
| PackCC | 10.6 | 64320 | - | 2 | 129 | 37 |
| tree-sitter | 18.2 | 12800 | 1592 | 6 | 68 | 238 |

**json.json, 276 KB**

|  | MB/s | memory KB | edit µs | generate ms | compile ms | binary KB |
|---|---|---|---|---|---|---|
| nest | 127.6 | 1488 | 34 | 3 | 251 | 53 |
| PackCC | 65.2 | 28832 | - | 2 | 119 | 36 |
| tree-sitter | 49.4 | 4064 | 35 | 7 | 75 | 255 |

**kotlin.kt, 49 KB**

|  | MB/s | memory KB | edit µs | generate ms | compile ms | binary KB |
|---|---|---|---|---|---|---|
| nest | 37.6 | 1488 | 29 | 422 | 4059 | 412 |
| PackCC | 1.1 | 98848 | - | 7 | 939 | 319 |
| tree-sitter | 13.5 | 4144 | 1624 | 7053 | 655 | 3741 |

PackCC builds no tree here. "edit" is the time to update the tree after typing one character. nest parses only the scopes
around an edit again: in `json.nest` each object, array and string is a scope, `calc.nest` has only one.

The [kotlin grammar](test/examples/kotlin/grammar.nest) shows how to fit a large language into LL(1): scopes, lookahead and
trial runs in the lexer decide what a `<` or `{` means. Its price is the time to compile the parser.

```sh
ruby config.rb release && ninja
ruby benchmark/run.rb
```

What is measured, and how: [benchmark/spec.md](benchmark/spec.md).
