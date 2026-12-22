# Parse tree

One byte buffer: parent first, then children, depth first. The generated parser writes it while parsing.

After any lexer or parse error there is no tree, only the errors.

Node layouts are compiled into the parser and the getters, so the buffer holds no rule ids, token ids or field names.

## Layout

| item | bytes |
|---|---|
| token | `gap`, `length` |
| rule or scope | `gap`, `u32 size`, choices, children, `length` |
| repetition | same as a rule, without choices |

- `gap`: distance from the end of the previous sibling, or from the parent's start for a first child. Tokens can share a match, then it is negative and wraps.
- `size`: bytes left in the node, so siblings are skipped without decoding. Patched on exit.
- choices: bit-packed, width fixed per rule, at most 32 bits. One bit per `?` and `*`; per `[ ... ]` of n branches, the branch number in ceil(log2 n) bits. In source order, lowest bit first, a group's own bits before its branches'.
- `gap` and `length` are varints in source codepoints. A node's `length` comes last and is read backwards.
- An empty node starts at the next token.
- A `sorry` scope has no children.
- Literals are not stored, since the layout implies them. A repeated literal is stored like a token.

## Access

For `-p calc`:

```conf
item = [
  @number
  @name "=" item? : pair
  list
]
list = "[" item*<","> "]"
```

```c
typedef struct {
  struct {
    bool number : 1;
    bool pair : 1;
    bool list : 1;
  } is;
  CalcRef number;
  CalcRef name;
  CalcRef item;
  CalcRef list;
} CalcItem;

CalcRef calc_root(const CalcTree* tree);
CalcItem calc_item_get(CalcRef ref); // one per rule
CalcRef calc_next(CalcRef ref);      // next element of a repetition
CalcSpan calc_span(CalcRef ref);     // rule or token

for (CalcRef r = calc_list_get(ref).item; !r.empty; r = calc_next(r)) {
  CalcItem item = calc_item_get(r);
  if (item.is.pair) { ... }
}
```

- `CalcRef` is a small value pointing into the buffer. Getters don't allocate.
- One field per rule or token used. A name used twice on one path becomes `name$1`, `name$2`.
- Fields of other branches and skipped `?` are `empty`.
- Generated names must not collide, e.g. rules `foo_bar` and `fooBar`: compile error.

## Tests

- Random grammars and inputs: walking the tree gives back every token and tag, with the right spans.
- No tree after a lexer error, a parse error, or an error in a child scope only.
