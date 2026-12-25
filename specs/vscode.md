# VS Code extension

In `vscode/`: syntax highlighting, errors in `.nest` files, and a workbench to try a grammar on a text.

## Goals

- Works after installing the extension, without building `nest`.
- Live: a valid change of the grammar shows in the text by itself, and so does any change of the text.
- A broken grammar or a slow parser never disturbs editing.

Not yet: outline, go to definition, completion, a view of the tree, the user's hooks in the workbench.

## Constraints

- It runs the native `nest`: `nest s` for errors ([server](server.md)), `nest w` for the workbench ([wasm](wasm.md)).
- It downloads and runs a program, so: only after asking, only from nest's releases on GitHub, and only if the SHA-256
  is the one that GitHub gives for the package.
- A workspace must not choose which program runs.
- Trial runs can take exponential time ([vpa](vpa.md)), so a parser may not come back.

## Installing nest

- The setting `nest.path` wins, for the machine only, not per workspace. Then nothing is downloaded.
- Otherwise the extension keeps its own copy of the newest release, and offers updates. A failed update leaves the old
  copy as it was.
- There are packages for macOS arm64, Linux x86_64 and Windows x86_64. Other platforms need `nest.path`.
- If `nest` and the extension don't fit, it says which of them to update.

## Workbench

`Nest: Open Workbench`, in a `.nest` file, opens a text file beside the grammar. Both stay normal editors.

- **When `nest s` reports no error, the grammar goes to `nest w - -o -`** by stdin, so it need not be saved. A newer
  change stops one that still runs: the kotlin grammar takes about half a second.
- **The last good parser stays** while the grammar is broken. The status bar says that it is an old one, and why.
- **Hooks are answered by `%example` lines**, with `exampleHooks`. If a hook whose result matters has none, there is
  no new parser.
- **Parsers run in a worker** with a time limit. One that exceeds it is killed, and the next change starts a new one. The
  worker imports the module from memory: no file is written.
- **The text gets a language of its own** while the workbench is open, so no other extension colors it.

### Colors

A grammar says nothing about colors, so names decide. The first row with a word of the name wins, words are split at
`_`:

| words | color of |
|---|---|
| `comment` | comments |
| `str`, `string`, `char`, `quote` | strings |
| `num`, `number`, `int`, `float`, `digit` | numbers |
| `kw`, `keyword` | keywords |
| `type` | types |
| `op`, `operator` | operators |

- Literals are keywords if they begin with a letter or `_`, else operators.
- A scope colors all of its text, and what is inside goes on top. Terms without a row keep the color around them.

## Tests

- A valid change of the grammar changes the colors, an invalid one keeps them. A parser that hangs is killed.
- Colors in nested scopes, and of tokens over several lines.
- Installing: wrong digest, unknown platform, no network, interrupted download.
