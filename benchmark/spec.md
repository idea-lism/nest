# Benchmarks

```sh
ruby config.rb release && ninja
ruby benchmark/run.rb
```

Prints markdown tables, and writes them to `benchmark/results/report.md`. The first run downloads the competitors to
`benchmark/vendor`, nothing is installed. Needs `git`, `curl`, `unzip` and a C compiler (`CC`).

## Comparison

| | grammar | result of a parse |
|---|---|---|
| nest | `grammars/*.nest`, for kotlin `test/examples/kotlin/grammar.nest` | tree |
| PackCC | `grammars/*.peg`, unchanged from its own benchmark | none: json and kotlin only check, calc computes the answers |
| tree-sitter | `grammars/calc.js`, and its own json and kotlin grammars | tree |

- The inputs are those of PackCC's benchmark. All grammars accept the whole input: a runner that finds an error aborts.
- PackCC reads from memory and prints nothing, so only parsing is timed.
- The kotlin grammars don't cover the same versions of the language. The input is old enough for all of them.

## Measurement

`runners/bench.h` is the same for all parsers. All code is compiled with `-O2`.

- **MB/s**: text to result and free, the median over at least 1 second. For nest it includes the UTF-8 check.
- **memory**: how much the first parse raises the peak memory of the process.
- **edit**: insert one digit at a random place and update the tree, the median of 200 edits. PackCC can't do this.
- **generate**, **compile**: grammar to C, C to a program with the runner. The library of tree-sitter is compiled before.

## Shapes

nest only: generated inputs of 10 KB and 1 MB, to see how speed and edits depend on size and nesting.
## .nest files

The parser generated from `specs/bootstrap.nest` against the handwritten `src/parse.c`, on `bootstrap.nest` and the kotlin
grammar. The work differs: the generated one builds a tree, `parse.c` builds the `ParseState` and resolves names.
