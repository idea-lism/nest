# Parse tree

An append-only byte buffer of pieces, one per scope. A piece never changes once its scope has ended, and holds
references to the pieces of its child scopes. Inside a piece: parent first, then children, depth first. The generated
parser writes it while parsing.

A version is the offset of a reference to a `main` piece. Parsing again adds a version, older ones stay valid: undo is
reading an older one. The buffer is freed as a whole.

A scope with a parse error is a failed piece: a span, no children. The rest of the tree is not affected. Skipped text of
a lexer error is not in the tree.

Node layouts are compiled into the parser and the getters, so the buffer holds no rule ids, token ids or field names,
except in errors.

## Layout

| item | bytes |
|---|---|
| token | `gap`, `length` |
| rule | `gap`, `u32 size`, choices, children, `length` |
| repetition | same as a rule, without choices |
| scope, version | `gap`, `u32` offset of the piece |
| piece | `length * 2 + failed`, choices, children |

- `gap`: distance from the end of the previous sibling, or from the parent's start for a first child. Tokens can share a match, then it is negative and wraps.
- `size`: bytes left in the node, so siblings are skipped without decoding. Patched on exit.
- choices: bit-packed, width fixed per rule, at most 32 bits. One bit per `?` and `*`; per `[ ... ]` of n branches, the branch number in ceil(log2 n) bits. In source order, lowest bit first, a group's own bits before its branches'.
- `gap` and `length` are varints in source codepoints. A rule's `length` comes last and is read backwards.
- An empty node starts at the next token.
- A `sorry` or failed piece has no choices and no children.
- Literals are not stored, since the layout implies them. A repeated literal is stored like a token.

## Edit

After an edit, the lexer ([vpa](vpa.md)) parses the new text from `main`, and skips every child scope whose old piece
still holds: it adds a reference to that piece and goes on behind it. So it lexes only the scopes around the edit,
without their untouched child scopes.

An old piece still holds if

- the same scope started there, positions moved by the edit, with a leader of the same length;
- its text is outside of the edit, including what the lexer read past its end;
- the hook state at its start is the same;
- nothing of its last action runs behind `.end`.

The parser gets such a piece as

```c
typedef struct {
  int32_t start; // in the new text
  uint32_t piece_at;
} TreeChild;
```

What this needs is in a record in front of each piece: scope id, leader length, byte length, how far the lexer read past
the end, hook states at both ends, the errors of the scope, child scopes with their positions. The size of the record
comes last and is read backwards.

An edit adds the pieces of the scopes around it, and those hold a reference per child scope. A scope with very many
direct child scopes is therefore expensive to edit in.

## Errors

They belong to a version, and are stored in the pieces:

```c
typedef struct {
  int32_t start; // codepoint offsets
  int32_t end;
} Span;

typedef enum {
  TREE_REJECTED, // the parser rejects a term
  TREE_SKIPPED,  // the lexer finds no match, or .fail
  TREE_UNCLOSED, // the scope does not accept the end of input
} TreeErrorKind;

typedef struct {
  TreeErrorKind kind;
  int32_t scope_id;
  int32_t scope_start; // of its leader. A scope without a rule has no piece, its errors are in the one around it
  int32_t term_id;     // TREE_REJECTED: 0 = the scope ended too early
  int32_t rule_id;     // TREE_REJECTED: the innermost rule that is not complete, 0 = the one of the scope
  int32_t expected;    // TREE_REJECTED: LlSymbol of a token, scope or rule, 0 = none. See ll.md
  Span span;
} TreeError;
typedef TreeError* TreeErrors;

// All errors of a version in source order. Caller frees the darray.
TreeErrors tree_errors(const Tree* t, uint32_t version);
```

In the generated header, rules and what is expected are names, since the header has no rule ids:

```c
typedef struct {
  CalcErrorKind kind;
  int32_t scope_id;
  int32_t scope_start;  // where the scope was opened
  int32_t term_id;      // CalcRejected: a token or scope, 0 = the scope ended too early
  const char* rule;     // CalcRejected: the innermost rule that is not complete, NULL = the one of the scope
  const char* expected; // CalcRejected: the name of a token, scope or rule, NULL = none
  CalcSpan span;
} CalcError;
```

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

CalcRef calc_root(const CalcTree* tree, CalcVersion version);
CalcItem calc_item_get(CalcRef ref); // one per rule
CalcRef calc_next(CalcRef ref);      // next element of a repetition
CalcSpan calc_span(CalcRef ref);     // rule or token
bool calc_failed(CalcRef ref);       // a scope with a parse error

for (CalcRef r = calc_list_get(ref).item; !r.empty; r = calc_next(r)) {
  CalcItem item = calc_item_get(r);
  if (item.is.pair) { ... }
}
```

`src/tree_gen.c` writes them as plain C: declarations, then the bodies under `CALC_IMPLEMENTATION`.

```c
// Names come from the symtabs that assigned the ids. `literals`: ids of the tokens written as "...".
void tree_gen_declarations(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, const char* prefix,
                           FILE* out);
void tree_gen_getters(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, const char* prefix, FILE* out);
```

- `CalcRef` is a small value: the tree and an offset, so it stays valid when versions are added. Getters don't allocate.
- One field per rule or token used. A name used twice on one path becomes `name$1`, `name$2`. After a group, counting goes on from the branch that uses the name most.
- Literals have no field, not even repeated ones: tag the branches to tell them apart.
- A separator that is not a literal has its own field, `calc_next` goes to the next separator.
- A rule with no field and no tag has no struct and no getter.
- Fields of other branches, skipped `?` and failed scopes are `empty`. An empty ref can't be read.
- Generated names must not collide, e.g. rules `foo_bar` and `fooBar`: an error of [post process](post_process.md).

## Tests

- Random grammars and inputs: walking the tree gives back every token and tag, with the right spans.
- Random parse errors: the scope is failed, the rest of the tree is complete.
- Many versions in one tree: each one reads the same as before.
- Random edits, from older versions too: the same tree and errors as a full parse of the new text.
