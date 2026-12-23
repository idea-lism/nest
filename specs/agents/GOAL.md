# Goal of the nest parser generator

- low memory footprint
  - token feeds to the parser one by one, so no token array
- lexer driven, each token feeds to the parser of its scope
- early checks on grammar definitions so parser won't loop or crash
- linear tree output within a scope: parent first, children later, depth first.
  - node access like https://github.com/ianh/owl#parse-tree-construction
