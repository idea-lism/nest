# Nest

VS Code extension for `.nest` grammar files: syntax highlighting, errors while you type, go to definition, and a
workbench.

Errors come from [nest](https://github.com/idea-lism/nest) itself. The extension offers to download it, for macOS arm64, Linux
x86_64 and Windows x86_64. On other systems, or for your own build, set `nest.path` to its absolute path.

## Go to definition

`Cmd`+click or `Ctrl`+click a name, or press `F12` on it:

| name | leads to |
|---|---|
| `@token`, a literal in `[[ll]]` | where the lexer emits it. If there are several places, VS Code lists them |
| a rule in `[[ll]]` | its definition |
| a scope or `*macro` in `[[vpa]]` | its definition |
| `ID`, `\{ID}` | its `%define` |
| `.hook` | its `%effect` |
| `name =` | the other part: from the scope in `[[vpa]]` to the rule in `[[ll]]`, and back |

## Workbench

`Nest: Open Workbench`, in a grammar, opens a text beside it. The text gets colors and errors from the grammar, and follows
each change of both. While the grammar has an error, the last good parser stays: the status bar tells.

Names of tokens and scopes decide about colors, by their words between `_`:

| words | color of |
|---|---|
| `comment` | comments |
| `str`, `string`, `char`, `quote` | strings |
| `num`, `number`, `int`, `float`, `digit` | numbers |
| `kw`, `keyword` | keywords |
| `type` | types |
| `op`, `operator` | operators |

Literals like `"if"` are keywords, those like `"+"` operators. Your hooks don't run here: `%example` lines in the grammar stand
in for them.

The workbench runs what `nest w` writes. To use the same parser in your own JS program, see `nest h usage`.

## Try it

1. Open this folder in VS Code.
2. Press `F5` to launch an Extension Development Host.
3. Open `specs/bootstrap.nest`.

## Test

Build `nest` first, or set `NEST` to its path.

```sh
pnpm test
```

## Install

```sh
pnpm run deploy
```

This packages the `.vsix` and installs it with `code --install-extension`. It needs `build.ninja`: run `ruby config.rb` in the
root of the repository first.
The same script is wired to the default build task (`Cmd+Shift+B`).

## Package only

In the root of the repository:

```sh
ninja vsix    # writes build/nest.vsix
```
