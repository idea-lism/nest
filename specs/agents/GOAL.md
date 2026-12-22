# Goal of the nest parser generator

- low memory footprint
  - token feeds to the parser one by one, so no token array
- lexer driven, parses when a scope is ready
- early checks on grammar definitions so parser won't loop or crash
- linear tree output: parent first, children later, depth first.
  - node access like https://github.com/ianh/owl#parse-tree-construction
