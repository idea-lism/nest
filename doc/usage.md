# Using the generated code

`nest c conf.nest -p conf` writes `conf.h`, a single file without dependencies: C11 or later. All public names begin with the
prefix: `conf_` for functions, `Conf` for types, `CONF_` for constants.

Include it wherever you need it. Exactly one `.c` file defines `CONF_IMPLEMENTATION` first, and gets the code. With two
parsers in a program, use a `.c` file for each: their implementations can't share one.

Writing or changing a grammar? Read `nest h skill` first: mistakes that `nest` can't report, what makes parsers slow, and
tricks for hard cases, like brackets of any depth or counting in hooks.

## A complete program

`conf.nest`, settings like `size = 5;`:

```nest
[[vpa]]
%ignore @space

main = {
  *signs
  *values
  EOF .end
}

list = "[" .begin {
  *comma
  *values
  "]" .end
}

*values = {
  /[a-z]\w*/ @name
  /\d+/ @number
  /\s+/ @space
  list
}

*signs = @{
  "="
  ";"
}

*comma = @{
  ","
}

[[ll]]
main = setting*
setting = @name "=" value ";"
list = value*<",">

value = [
  @number
  @name
  list
]
```

`main.c` parses a text with a mistake, corrects it, and parses again:

```c
#define CONF_IMPLEMENTATION
#include "conf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_text(const char* text, ConfRef token) {
  ConfSlice s = conf_slice(text, conf_span(token));
  printf("%.*s ", (int)s.size, s.s); // not 0-terminated
}

static void print_value(const char* text, ConfRef ref) {
  ConfValue value = conf_value_get(ref);
  if (value.is.number) {
    print_text(text, value.number);
  } else if (value.is.name) {
    print_text(text, value.name);
  } else if (conf_failed(value.list)) {
    printf("? ");
  } else {
    printf("[ ");
    for (ConfRef r = conf_list_get(value.list).value; !r.empty; r = conf_next(r)) {
      print_value(text, r);
    }
    printf("] ");
  }
}

static void print_errors(const ConfTree* tree, ConfVersion version, const char* text) {
  int32_t size;
  ConfError* errors = conf_errors(tree, version, &size);
  for (int32_t i = 0; i < size; i++) {
    ConfSlice before = conf_slice(text, (ConfSpan){0, errors[i].span.start});
    int32_t line = 1;
    for (int32_t j = 0; j < before.size; j++) {
      line += before.s[j] == '\n';
    }
    const char* scope = conf_tok_name(errors[i].scope_id);
    switch (errors[i].kind) {
    case ConfRejected:
      printf("line %d: unexpected %s in %s", line, conf_tok_name(errors[i].term_id), scope);
      printf(errors[i].expected ? ", expected %s\n" : "\n", errors[i].expected);
      break;
    case ConfSkipped:
      printf("line %d: unknown text in %s\n", line, scope);
      break;
    case ConfUnclosed:
      printf("line %d: unclosed %s\n", line, scope);
      break;
    }
  }
  free(errors);
}

static void print_version(const ConfTree* tree, ConfVersion version, const char* text) {
  print_errors(tree, version, text);
  ConfMain root = conf_main_get(conf_root(tree, version));
  for (ConfRef r = root.setting; !r.empty; r = conf_next(r)) {
    ConfSetting setting = conf_setting_get(r);
    print_text(text, setting.name);
    print_value(text, setting.value);
    printf("\n");
  }
}

int main(void) {
  const char* src = "size = 5;\nsides = [1 2];\n";
  char* text = conf_ustr_new(strlen(src), src);
  if (!text) {
    return 1; // not UTF-8
  }
  ConfTree* tree = conf_tree_new();
  ConfVersion first = conf_parse(tree, text, (ConfUser){0});
  print_version(tree, first, text);

  // a comma behind the 1
  const char* new_src = "size = 5;\nsides = [1, 2];\n";
  char* new_text = conf_ustr_new(strlen(new_src), new_src);
  ConfEdit edit = {.version = first, .replaced = {20, 20}, .inserted_size = 1};
  ConfVersion second = conf_edit(tree, new_text, edit, (ConfUser){0});
  print_version(tree, second, new_text);

  conf_tree_del(tree);
  conf_ustr_del(text);
  conf_ustr_del(new_text);
}
```

```
$ nest c conf.nest -p conf && cc -std=c11 main.c -o main && ./main
line 2: unexpected number in list
size 5 
sides ? 
size 5 
sides [ 1 2 ] 
```

## Text

`conf_ustr_new` copies UTF-8 text and indexes it. The parser takes only such a text, and always the whole of it.

- A `ConfSpan` has a `start` and an `end`, in codepoints, not bytes. `conf_slice` turns it into a pointer and a size in bytes.
- The tree holds positions, not text. Keep the text as long as you want slices of it.

## Reading the tree

A `ConfRef` points to a node or token. It is a small value: copy it freely, it is valid until `conf_tree_del`.

| Function | Result |
|---|---|
| `conf_root(tree, version)` | the node of `main` |
| `conf_setting_get(ref)` | the fields of a `setting`. There is one such function per rule |
| `conf_next(ref)` | the next element of a repetition |
| `conf_span(ref)` | where a rule or token stands in the text |
| `conf_failed(ref)` | is it a scope with a syntax error |

How a rule becomes a struct:

| In the rule | In the struct |
|---|---|
| `@name`, `value` | a field with this name |
| `value?` | the same, `.empty` if it is missing |
| `value*`, `value+` | the first element. Go on with `conf_next` until `.empty` |
| `value+<op>` | two lists, `value` and `op`, each with its own `conf_next` |
| `value "=" value` | `value$1` and `value$2` |
| `[ ... ]` | `is.<tag>` tells the branch. Fields of other branches are `.empty` |
| `"="` | nothing. Tag the branches if you need to know which one it was |

- Check `.empty` before you pass a ref on: an empty one can't be read.
- Call the function that belongs to the rule: nothing checks that a `ConfRef` is a `setting`.
- A rule with neither fields nor tags has no struct.

The structs stand at the top of `conf.h`: look there for what your grammar has become.

## Errors

`conf_parse` always returns a version, with errors or not. `conf_errors` lists them in source order. The array is yours to
`free`.

| `kind` | Meaning |
|---|---|
| `ConfRejected` | the parser didn't expect `term_id`, a token or scope. 0: the scope ended too early |
| `ConfSkipped` | the lexer found no token |
| `ConfUnclosed` | the text ended inside of the scope |

`scope_id` is where it happened, and `scope_start` where that scope was opened. With `ConfRejected`, `expected` is the name of
the token, scope or rule that is missing, and `rule` that of the innermost rule that needs it. `rule` is `NULL` if that is the
rule of the scope, `expected` if there is nothing to name.

`conf_tok_name` gives the name of a token or scope, the constants are `CONF_TOK_NUMBER` and `CONF_SCOPE_LIST`. Tokens from a `@{ ... }` have no constant, and names like `lit.=`.

A syntax error only fails its own scope: above, `size` and `sides` are still there, but the list has no elements. Unknown text
is skipped and fails nothing.

## Edits

`conf_edit` takes the whole new text and what has changed. It keeps the scopes that the edit doesn't touch, so it is faster
than `conf_parse`.

- `replaced` is a span of the old text, `inserted_size` the number of codepoints that stand there now. To insert, use an empty
  span. To delete, use 0.
- `version` is the one that the old text gave, not necessarily the latest.
- All versions stay readable, each with its own text: undo means going back to an older one. They are freed together, by
  `conf_tree_del`.

## Hooks

For each `.my_hook` in the grammar, you write a function. Without it, the program doesn't link:

```
uint32_t conf_hook_my_hook(void* data, ConfSpan span);
```

`nest h syntax` tells what the result means. `data` comes from the `ConfUser` that you give to `conf_parse` and `conf_edit`:

```
ConfUser user = {.data = &state, .save = save, .load = load};
```

- No hooks, or hooks that only look at the match: leave out `save` and `load`.
- Hooks that remember something need both. `save` returns the state as a number, `load` goes back to it. The same number must
  always mean the same state.
- A hook may only depend on its match and this state: an edit doesn't run it again in scopes that it keeps.
- To read the match, keep the text in `data`. Before `conf_edit`, put the new text there.

`nest h skill` has a complete example, under "Counting in hooks".

## Trying it out

With `CONF_MAIN` defined next to `CONF_IMPLEMENTATION`, the header brings a `main` that prints the errors, tokens and tree of a
file:

```
cc -std=c11 -DCONF_IMPLEMENTATION -DCONF_MAIN -x c conf.h -o conf
./conf input.txt
```

## JS instead of C

`nest w conf.nest -o conf.mjs` writes the same parser as a JS module, and its types for TypeScript to `conf.d.mts`. It has no
dependencies either, and needs 64-bit memory for wasm: Chrome 133, Firefox 134, Safari 27.3, Node 24, or later.

`main.mjs`, the program from above:

```js
import { open } from "./conf.mjs";

function show(value) {
  if (!value.$is.list) {
    return value.$text;
  }
  return value.list.$failed ? "?" : `[ ${[...value.list.value].map(show).join(" ")} ]`;
}

function printVersion(version) {
  for (const { start, message } of version.errors) {
    console.log(`line ${version.text.slice(0, start).split("\n").length}: ${message}`);
  }
  for (const setting of version.root.setting) {
    console.log(setting.name.$text, show(setting.value));
  }
}

const conf = await open();
const first = conf.parse("size = 5;\nsides = [1 2];\n");
printVersion(first);
const second = conf.edit(first, "size = 5;\nsides = [1, 2];\n");
printVersion(second);
```

```
$ nest w conf.nest -o conf.mjs && node main.mjs
line 2: [list]: syntax error at @number
size 5
sides ?
size 5
sides [ 1 2 ]
```

What differs from C:

- **Nodes** have the fields of the structs above, and `$start`, `$end`, `$text` and `$failed`. `$is` tells the branch. A missing
  node is `null`. A repetition is an iterable, empty if there is nothing.
- **Positions** are offsets in the JS string, `version.text`.
- **`edit`** finds out by itself what has changed.
- **Nothing to free.** All versions stay valid.
- **`conf.tokens(text)`** gives `{ terms, errors }`: all tokens and scopes, ignored tokens too, for highlighting.

Hooks go to `open`. One that is missing makes it throw:

```
const conf = await open({ hooks: { my_hook: (start, end, text) => 0 }, save, load });
```

`save` returns the state of the hooks as a 32-bit integer, `load` gets it back. Leave out both if there is no state. The module also
exports `exampleHooks`, which answer from the `%example` lines like `nest p`. If a hook throws, so does `parse`, and the parser
can't be used any more.
