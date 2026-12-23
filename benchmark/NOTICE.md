# Benchmark Third-Party Notices

Benchmark assets in this directory include upstream code, grammars, inputs, or copied benchmark material from third-party projects.

## Included upstream material

### PackCC
- Repo: https://github.com/arithy/packcc
- Used for:
  - `benchmark/grammars/calc.peg`
  - `benchmark/grammars/json.peg`
  - `benchmark/grammars/kotlin.peg`
  - `benchmark/inputs/compare/calc.txt`
  - `benchmark/inputs/compare/json.json`
  - `benchmark/inputs/compare/kotlin.kt`
- Snapshot commit: `43001eea5899fab824abb98e450ad1f6f681b9ac`
- License copy: `benchmark/licenses/packcc.LICENSE`

## Notes
- PackCC comparison grammars/inputs kept verbatim for benchmark comparability.
- `run.rb` downloads PackCC, tree-sitter, tree-sitter-json and tree-sitter-kotlin to `benchmark/vendor`, they are not part of this repository.
- See each copied license file for full terms.
