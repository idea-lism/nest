# nest

Super fast parser generator.

## Build

Requires Ruby, [Ninja](https://ninja-build.org/), and `unzip`.

```
ruby config.rb debug    # or: ruby config.rb release
ninja
```

## Test

```
scripts/test            # release mode
scripts/test debug      # debug mode with sanitizers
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

- `-m <regexp_case_mode>` — `i` for case-insensitive, `b` for binary

### Run a parser (for test, usually)

```
nest p grammar.nest <some_source_file
```

Outputs AST in text form.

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
- `-v <level>` — verbosity level

The generated `<prefix>.h`:

- Defines a `<prefix>_next_cp(void* userdata)` callback that reads codepoints via a `UstrIter` inside the userdata struct
- Provides a `tok_name()` helper mapping every `TOK_*` id to its name
- With `<PREFIX>_MAIN` defined, `main()` reads the file named by `argv[1]`, runs `<prefix>_parse()`, and prints errors, token list, and AST

### Syntax reference

```
nest h    # show .nest syntax reference
nest r    # show bootstrap.nest reference
```

## Examples

### Full parser (`examples/simple_nest`)

Compiles a `.nest` grammar (VPA lexer + LL(1) parser) supporting C-like integer
arithmetic with `if`/`else`/`while` control structures.

```sh
cd examples/simple_nest
./build.sh
echo 'while (x + 1) { y = 42; }' >input.txt
./main input.txt
```

The build script defaults to the debug build of `nest`. Override with
`NEST=path/to/nest`, `CC`, or `CFLAGS` environment variables.

## Benchmarks

Benchmarks compare nest against [PackCC](https://github.com/arithy/packcc) and [tree-sitter](https://tree-sitter.github.io/) across calc, json, and kotlin grammars.

### Prerequisites

Requires a release build of nest:

```sh
ruby config.rb release
ninja
```

### Quick run

```sh
benchmark/benchmark
```

This generates inputs, runs all benchmarks (internal + comparison), and produces markdown reports in `benchmark/results/`.

### Individual steps

```sh
ruby benchmark/run.rb setup      # install competitors (packcc, tree-sitter)
ruby benchmark/run.rb gen        # generate internal benchmark inputs
ruby benchmark/run.rb internal   # nest-only ablation: memoize modes × optimization levels
ruby benchmark/run.rb compare    # nest vs packcc vs tree-sitter
ruby benchmark/run.rb report     # generate markdown reports from CSVs
ruby benchmark/run.rb all        # gen + internal + compare + report
```

### Internal benchmarks

Nest-only comparison across:

- **Optimization:** `-O0`, `-O2`
- **Input sizes:** 1KB, 10KB, 100KB, 1MB

Metrics: parse time, throughput (MB/s), peak RSS, token/chunk counts, memoize table size, lex vs parse time split.

### Comparison benchmarks

Cross-framework on identical grammars/inputs (from PackCC benchmark repo):

- **nest** (shared memoize, `-O2`)
- **PackCC** (PEG-to-C)
- **tree-sitter** (GLR)

Metrics: parse throughput, peak RSS, grammar compile time, binary size.
