# JS target

`nest w` compiles a grammar ahead of time into one JS module, with the lexer and parser as wasm in it. For JS programs, and for
the workbench of the [VS Code extension](vscode.md).

## Goals

- What a C program can do with `nest c`, a JS program can do too: tree, errors, edits, hooks.
- All in one: `nest w` needs nothing but `nest`, and its output is a single file without dependencies.
- Tokens, scopes and errors with their positions, for highlighting.

Not yet: tokens after an edit without a full parse, hooks in C.

## Constraints

- `nest` stays a native program. MIR only gets an output format ([codegen](codegen.md)), and never runs as wasm.
- Memory is 64-bit: Chrome 133, Firefox 134, Safari 27.3, Node 24, or later.
- Browsers need the CSP `wasm-unsafe-eval`, if a page has one.
- Of a grammar, only names of hooks, rules, tokens and tags become JS code. All other text, like literals and examples, is in
  strings.

## Decisions

- **The module brings its own loader**, so both always fit. There is no format number.
- **Two wasm modules, no linking by `nest`:** the generated one, and the runtime, which `nest` contains. Both are in the file as
  base64. The runtime owns the memory, and the generated module imports it: that way only a few calls go through JS.
- **The runtime is built from the same C as that of `nest c`**, when `nest` is built ([building](building.md)). It calls only
  10 functions of libc, so it brings its own small ones: no WASI, no SDK.
- **Getters read the tree in JS, from the wasm memory.** A call into wasm per field would cost more.
- **One wasm instance per `open`.** It holds all versions, like a `Tree` in C. JS frees it as a whole, so there is no `del`.
  An instance takes 0.2 ms and 1.1 MB.

## Output

`nest w <grammar.nest> -o <file>`:

| `<file>` | written |
|---|---|
| `calc.mjs` | the module, and its types in `calc.d.mts` |
| `calc.js` | the module, and its types in `calc.d.ts` |
| `-` | the module, on stdout |

Any other ending is an error. The module is an ES module in each case.

## API

```js
import { open } from "./calc.mjs";

const calc = await open({ hooks: { is_type: (start, end, text) => types.has(text) } });
const v1 = calc.parse(text);
const v2 = calc.edit(v1, newText);
for (const setting of v2.root.setting) {
  console.log(setting.name.$text, setting.value.$is.number);
}
```

| | |
|---|---|
| `open({ hooks, save, load })` | a promise of a parser. All three are optional |
| `parser.parse(text)` | a version |
| `parser.edit(version, text)` | a version. It compares the text with that of `version` to find the edit |
| `parser.tokens(text)` | `{ terms, errors }`, for highlighting. Always a full parse, and no version |
| `version.root` | the node of `main` |
| `version.errors` | in source order |
| `version.text` | |
| `exampleHooks` | hooks that answer from the `%example` lines |

- Positions are UTF-16 offsets, as in JS strings.
- Half a surrogate pair becomes U+FFFD, in `version.text` too. An edit that splits or joins pairs grows to whole codepoints.
- All versions stay valid, as long as the parser is reachable. Each one keeps its text.

### Nodes

Fields have the names of [tree](tree.md), `name$1` included, and the same rules say which there are. What is not a field begins
with `$`, so it can't collide with one.

| | |
|---|---|
| a rule, scope or token | a node, or `null` if it is not there |
| a repetition, a separator that is not a literal | an iterable of nodes. It is empty if it is not there |
| `$is.<tag>` | `true` for the branch taken. Only in rules with tags |
| `$start`, `$end`, `$text` | where it stands |
| `$failed` | is it a scope with a syntax error. It has no fields then |

- Getters are lazy, and make a new object each time. Don't compare nodes with `===`.
- An iterable can be read more than once.
- A name that is repeated in one branch of a rule and not in another one is an iterable in both.

### Errors and terms

```js
{ kind, scope, scopeStart, term, rule, expected, start, end, message } // an error
{ name, isScope, isIgnored, start, end }   // a term
```

- `kind` is `"rejected"`, `"skipped"` or `"unclosed"`. `scope` and `term` are names. `term` is `null` if the scope ended too
  early, or if the kind has none. Messages are those of `nest p`, without positions.
- `rule` and `expected` are names, or `null`, as in the C header ([tree](tree.md)). `scopeStart` is where the scope was
  opened.
- Terms are sorted by start, a scope before what is inside. Ignored tokens are among them.
- A scope reaches from its leader to its end, or to the end of the text if it is not closed. `main` is left out.

### Hooks

The rules are those of C hooks ([vpa](vpa.md)), but a hook also gets the text of its match, and returns a number or a boolean.

- `open` throws if a hook is missing, as a C program would not link.
- `save()` and `load(state)` are for hooks with state. Give both or none.
- `exampleHooks` leaves out a hook whose result matters but has no example, so `open` tells. A hook whose result does not matter
  returns 0.

### Failures

A fatal error of the runtime throws, and so does a hook that throws. The parser is dead then: every later call throws, the
versions it gave can still be read.

### Types

`calc.d.mts` has one interface with an entry per rule, `Rules["setting"]`, so names of rules collide with nothing. Fixed types are
next to it: `Parser`, `Version`, `Node`, `ParseError`, `Term`, `Options`, `Hooks`. A field that is always there has no `null` in its
type.

## Tests

`scripts/test_wasm`:

- Each input in `test/examples/`: errors, tokens and tree are those of the `.expected` file, once ignored tokens are left out.
- Random grammars against `nest p`. Random edits, from older versions too: the same tree and errors as a full parse.
- Ignored tokens, nested and unclosed scopes, trial runs.
- Characters outside of the BMP, half surrogate pairs, edits that split and join pairs.
- Hooks: results, effects, state over edits, a missing one, one that throws.
- Fields named like something in JS, e.g. `constructor`. Quotes, backslashes and line ends in literals and examples.
- Our `malloc`, `realloc` and `free` under random calls. A fatal error reaches JS with its message.

.github/workflows/wasm.yml also checks the types: `tsc` on the `.d.mts` of each example, and on a program that uses them.
