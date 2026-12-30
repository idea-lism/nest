# The .nest syntax

A grammar has two parts, in this order:

- `[[vpa]]`, the lexer: scopes made of regexps. It turns text into tokens.
- `[[ll]]`, the parser: LL(1) rules. They turn tokens into a tree.

```nest
[[vpa]]
%ignore @space @comment
%define ID /[a-z_]\w*/

main = {
  *keywords
  ID @name
  /\d+/ @number
  string
  *noise
  EOF .end
}

*keywords = @{
  "let"
  "print"
  "="
  ";"
  "+"
  "*"
  "("
  ")"
}

*noise = {
  /\s+/ @space
  /#[^\n]*/ @comment
}

string = /"/ .begin {
  /\\./ @escape
  /[^"\\]+/ @chars
  /"/ .end
}

[[ll]]
main = stmt*

stmt = [
  "let" @name "=" expr ";" : let
  "print" expr ";" : print
]

expr = term+<"+">
term = factor+<"*">

factor = [
  @number
  @name
  string
  "(" expr ")" : group
]

string = string_part*

string_part = [
  @escape
  @chars
]
```

Try a grammar without a C compiler, then generate the parser:

```
nest v lang.nest                 # check it. nest h skill tells what it can't see
nest p lang.nest < input.txt     # print the tree of an input
nest c lang.nest -p lang         # write lang.h, see nest h usage
```

`#` starts a comment. A comma is the same as a line break: `sign = [@plus, @minus]`. Lines end with `\n` or `\r\n`.

The [last section](#the-complete-grammar-of-nest-files) of `nest h syntax` is the complete grammar of `.nest` files, in its own syntax.

## [[vpa]]: the lexer

### Scopes

The lexer is always in one scope, and only the lines of that scope can match. It starts in `main`.

```
string = /"/ .begin {
  /[^"]+/ @chars
  /"/ .end
}
```

- The regexp in front of `{` is the leader. When it matches in a scope that has a `string` line, `.begin` enters `string`.
- `.end` goes back to the scope around it.
- Scopes can contain each other, and themselves.
- `main` has no leader and needs an `EOF .end` line. A scope without a leader can't be called.
- A leader matches at least one character.

### Lines

| Line | Meaning |
|---|---|
| `/\d+/ @number` | a regexp and its actions |
| `"if" @kw_if` | a string and its actions |
| `ID @name` | a fragment from `%define` and its actions |
| `string` | a scope can begin here |
| `*noise` | all lines of a macro |
| `EOF .end` | the end of input. Needs `.end` or `.fail` |

- The longest match wins. If two are equally long, the first line wins, so keywords stand before names.
- A line without actions matches and drops its text.
- A scope call has no actions of its own: write them behind the leader.
- At most one line of a scope can match the empty text. It needs `.end` or `.fail`.
- In that line and in the `EOF` line, `.fail` can't stand behind `.end`.

### Actions

They run from left to right.

| Action | Meaning |
|---|---|
| `@number` | give this token to the parser |
| `.begin` | enter the scope, only behind a leader |
| `.end` | leave the scope |
| `.fail` | report an error, and skip the remaining actions |
| `.my_hook` | call your C function, see [hooks](#hooks) |

A token behind `.begin` belongs to the new scope, a token behind `.end` to the scope around it.

### Macros

A macro is a group of lines to use in several scopes. It is no scope of its own.

```
*noise = {
  /\s+/ @space
}

*keywords = @{
  "if"
  "else"
}
```

`@{ ... }` holds one string per line. Each one becomes a token, which `[[ll]]` rules write as the same string: `"if"`.

### Directives

| Directive | Meaning |
|---|---|
| `%ignore @space @comment` | the parser doesn't get these tokens |
| `%define ID /[a-z]\w*/` | a named fragment. Names begin with a capital, and can't be all hex digits, like `ADD` |
| `%effect .hook = @a \| .end` | what a hook can choose from |
| `%example "int" .hook = true` | what a hook returns in `nest p` |

### Lookahead

A regexp, string or fragment, also a leader, can be followed by one condition:

```
"if" !/\w/ @kw_if       # not before a word character
ID &/\s*\(/ @call_name  # only before a (
ID &.is_type @type_name # only if the hook returns non-zero
"{" &lambda_head @open  # only if a trial run says yes
ID @name
```

- `&` must hold, `!` must not.
- It is checked behind the longest match and is not part of the token. If it fails, the next line with a match of the same
  length gets its turn. A shorter match is not tried: `/\d+/ !/[a-z]/` finds nothing at `12a`. Only the empty line is: `"" .end`
  ends the scope at any text that no other line takes.
- A scope has at most 64 lines with one, called leaders included.

A regexp can't follow brackets to any depth. A trial run can: it lexes on in a scope, gives nothing to the parser, and goes
back.

```
lambda = /{\s*/ &lambda_head .begin { ... }
block = /{\s*/ .begin { ... }

lambda_head = {
  ID
  /\s*,\s*/
  /\s*->/ .end
}
```

- The scope has no leader and no rule. It begins behind the match, and can call other scopes.
- Yes: it ends, by `.end`. No: any error comes first, also in a scope that it calls.
- Hooks run too. What they change is taken back by your `load`.
- A trial can start others. `nest` warns if it can start itself again: nested ones may take exponential time, and
  thousands of them overflow the C stack.

### Hooks

A hook is a C function that you write. For the prefix `calc`:

```
uint32_t calc_hook_is_type(void* data, CalcSpan span);
```

`data` is what you gave to `calc_parse`, `span` is the match. The result matters in two places:

- Behind `&` or `!`: non-zero means that the condition holds. The hook may run for lines that lose in the end, so it must
  not change anything.
- With an `%effect`: bit 0 chooses the first effect, bit 1 the second one, and so on. 0 chooses none.
  At most 32 effects.

```
%effect .check_quote = @plain_char | .end

string = /["']/ .set_quote .begin {
  /["']/ .check_quote
  /./ @plain_char
}
```

For other hooks the result is ignored.

`nest p` can't call C functions. Give it the results by example:

```
%example "int" .is_type = true
%example "'" .check_quote = .end
```

- `true` is for hooks behind `&` or `!`. A hook with an `%effect` names one or more of its effects instead, with `|`
  between them.
- For any other text, the hook returns 0.
- A hook whose result matters needs an example, or `nest p` stops.
- `nest c` checks these lines, but doesn't use them.

## Regexps and strings

`/.../` is a regexp, `i/.../` ignores the case of ASCII letters. `"..."` and `'...'` match exactly this text.

| Regexp | Meaning |
|---|---|
| `.` | any character but a line break |
| `\s` `\w` `\d` `\h` | space, `[A-Za-z0-9_]`, `[0-9]`, `[0-9A-Fa-f]` |
| `[a-z_]` `[^a-z]` | one of these, none of these. `\s \w \d \h` work inside |
| `(a\|b)` | a group, one of its branches |
| `a?` `a+` `a*` | optional, one or more, any number |
| `\{ID}` | a fragment from `%define` |

In regexps and strings:

| Escape | Meaning |
|---|---|
| `\n` `\t` `\r` `\f` `\v` `\b` | as in C |
| `\{4e2d}` | a codepoint in hex |
| `\` and any other character | this character |

- A `/` in a regexp is always written `\/`, a `-` in `[...]` is written `\-`.
- A line break is written `\n`.
- Text is UTF-8, and a regexp matches codepoints. The mode `b/.../` (bytes) is reserved.

## [[ll]]: the parser

The parser begins with the rule `main`. Each rule becomes a node of the tree.

### Units

A rule is a sequence of units:

| Unit | Meaning |
|---|---|
| `@number` | a token |
| `"if"` | a token from a `@{ ... }` |
| `expr` | another rule, or a scope |
| `[ ... ]` | one of several branches |

A unit can be repeated, but not a `[ ... ]`: give it a rule of its own.

| Repetition | Meaning |
|---|---|
| `x?` | optional |
| `x+` `x*` | one or more, any number |
| `x+<",">` `x*<",">` | the same with a separator, which can be a token, string or rule |

### Branches

```
factor = [
  @number
  "-" factor : negative
  "(" expr ")" : group
  : nothing
]
```

- One branch per line, or with commas between them. The next token decides which one it is.
- A branch has a tag, its name in the tree. The default is the name of its first token or rule: `number` here.
- A branch that begins with a string, or is empty, needs a tag. So does one whose default is taken: tags are unique in a rule.
- A branch that can be empty comes last.
- A branch can't contain another `[ ... ]`.

### Rules and scopes

A scope and a rule with the same name belong together:

- The rule gets the tokens of the scope, `main` those of `main`. Around it, the whole scope counts as one token.
- An error in the scope doesn't disturb the rules around it.
- A scope without a rule is transparent: its tokens go to the scope around it.
- The rule must use exactly the tokens and scopes that its scope can give it, or `nest` reports the difference.

### sorry

```
class_body = sorry
```

A rule to be written later. It accepts everything in its scope and stores none of it, so it needs a scope of the same name.
This way a grammar can be written one scope at a time.

### LL(1)

One token must be enough to decide how to go on. `nest` reports the rule and the token if it isn't. The usual fixes:

Branches that begin with the same units are fine, `nest` looks behind them:

```
stmt = [
  @name "=" expr : assign
  @name : use             # the shorter one comes last
]
```

They must be next to each other, and really begin with the same units: a rule that begins with `@name` is not the same as
`@name`. Then take out what they share:

```
stmt = [                  # before
  call                    # call = @name "(" expr ")"
  @name "=" expr : assign
]

stmt = [                  # after
  @name "(" expr ")" : call
  @name "=" expr : assign
]
```

A rule calls itself first. Use a repetition:

```
expr = expr "+" term  # before
expr = term+<"+">     # after
```

A repetition is followed by its own separator. Let each line decide:

```
lines = line+<@nl> @nl*    # before

lines = line next_line*    # after
next_line = @nl line?
```

### Names

- Scopes, rules, tokens, hooks and tags are `[a-z_]\w*`.
- Rules, tokens and tags become names in C, so they can't be C keywords. `true` can't name a scope either.
- Names must stay different in C: rules in camel case (`foo_bar` = `fooBar`), tokens and scopes in upper case (`fooBar` =
  `foobar`). `is` and names of the header, like `tree`, `span` or `error`, are taken.
- The choices of a rule (`?`, `*`, `[ ... ]`) take at most 32 bits in total. Split a rule that needs more.

## Errors in the input

A parser made by `nest` goes on after an error, and always returns a tree.

| Message of `nest p` | Meaning |
|---|---|
| `1:3: token error` | no line of the scope matches here. The lexer skips one character |
| `1:9: [main > let]: syntax error at @semi, expected expr` | in the scope `main`, the rule `let` needs an `expr` here. The rest of this scope is skipped |
| `1:5: [main > let]: ends too early, expected ";"` | something is missing at the end of the scope |
| `1:7: unclosed string (opened at 1:3)` | the input ends inside the scope |

Only what is necessary counts as expected: in `let a = 1 2;` that is `;`, though an operator would fit too. Name your rules well,
since their names stand in messages. A group and a repetition with `+` have none, so nothing is expected in front of them.
