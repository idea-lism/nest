// The output of `nest w`. Run by scripts/test_wasm.
const assert = require("node:assert/strict");
const { spawnSync } = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");
const { test } = require("node:test");

const NEST = process.env.NEST;
const EXAMPLES = path.join(__dirname, "examples");

function load(grammar) {
  const { status, stdout, stderr } = spawnSync(NEST, ["w", "-", "-o", "-"], { input: grammar, maxBuffer: 1 << 26 });
  assert.equal(status, 0, `${stderr}\n${grammar}`);
  return import(`data:text/javascript;base64,${stdout.toString("base64")}`);
}

// With the hooks of its %example lines
async function openGrammar(grammar) {
  const { open, exampleHooks } = await load(grammar);
  return open({ hooks: exampleHooks });
}

const escape = (text) =>
  text.replace(/[\0-\x1f\x7f]/g, (c) => `\\x${c.charCodeAt(0).toString(16).padStart(2, "0")}`);

// Lines as `nest p` prints them: columns count codepoints
function errorLines(text, errors) {
  const position = (offset) => {
    const lines = text.slice(0, offset).split("\n");
    return `${lines.length}:${[...lines.at(-1)].length + 1}`;
  };
  return errors.map(({ kind, scope, scopeStart, start, message }) => {
    const opened = `${kind === "unclosed" ? "" : `${scope} `}opened at ${position(scopeStart)}`;
    return `${position(start)}: ${message}${scope === "main" || kind === "skipped" ? "" : ` (${opened})`}\n`;
  });
}

// Only nodes of rules have a class of their own.
const isToken = (node) => Object.getPrototypeOf(Object.getPrototypeOf(node)) === Object.prototype;

// [name, node] of each child, in source order
function children(node) {
  if (isToken(node)) {
    return [];
  }
  const fields = Object.entries(Object.getOwnPropertyDescriptors(Object.getPrototypeOf(node)));
  return fields
    .filter(([name, { get }]) => get && name !== "$is")
    .flatMap(([name]) => {
      const value = node[name];
      const nodes = value === null ? [] : Symbol.iterator in value ? [...value] : [value];
      return nodes.map((child) => [name.replace(/\$\d+$/, ""), child]);
    })
    .sort(([, a], [, b]) => a.$start - b.$start || a.$end - b.$end);
}

// The tree as `nest p` prints it, but without literals: they have no fields
function treeLines(name, node, depth = 0) {
  const line = `${"  ".repeat(depth)}${isToken(node) ? "@" : ""}${name}\n`;
  return line + children(node).map(([name, child]) => treeLines(name, child, depth + 1)).join("");
}

const withoutLiterals = (lines) => lines.replace(/^ *@lit\..*\n/gm, "");

// All that a version tells
function dump(version) {
  const walk = (name, node) => {
    const { $start, $end, $text, $failed, $is } = node;
    assert.equal($text, version.text.slice($start, $end));
    return [name, $start, $end, $failed, { ...$is }, children(node).map((child) => walk(...child))];
  };
  return JSON.stringify([version.errors, walk("main", version.root)]);
}

test("the examples", async () => {
  let count = 0;
  let treeCount = 0;
  for (const name of fs.readdirSync(EXAMPLES)) {
    const dir = path.join(EXAMPLES, name);
    const parser = await openGrammar(fs.readFileSync(path.join(dir, "grammar.nest")));
    for (const file of fs.readdirSync(dir).filter((file) => file.endsWith(".input"))) {
      const at = `${name}/${file}`;
      const text = fs.readFileSync(path.join(dir, file), "utf8");
      const { terms, errors } = parser.tokens(text);
      const tokens = terms.filter((term) => !term.isScope && !term.isIgnored);
      const lines = tokens.map(({ name, start, end }) => `@${escape(name)} "${escape(text.slice(start, end))}"\n`);
      const expected = fs.readFileSync(path.join(dir, file.replace(/input$/, "expected")), "utf8").split("------\n");
      assert.equal(errorLines(text, errors).join(""), expected[0], at);
      // without the indentation: scopes have a test of their own
      assert.equal(lines.join(""), expected[1].replace(/^ +/gm, ""), at);
      const version = parser.parse(text);
      assert.deepEqual(version.errors, errors, at);
      if (!errors.length) {
        assert.equal(treeLines("main", version.root), withoutLiterals(expected[2]), at);
        treeCount++;
      }
      count++;
    }
  }
  assert.ok(count > 50 && treeCount > 40);
});

test("the program in doc/usage.md", async () => {
  const doc = fs.readFileSync(path.join(__dirname, "../doc/usage.md"), "utf8");
  const block = (language) => doc.split(`\n\`\`\`${language}\n`)[1].split("\n```")[0];
  const dir = path.join(path.dirname(NEST), "wasm_usage");
  fs.mkdirSync(dir, { recursive: true });
  fs.writeFileSync(path.join(dir, "conf.nest"), block("nest"));
  fs.writeFileSync(path.join(dir, "main.mjs"), block("js"));
  const run = (program, ...args) => spawnSync(program, args, { cwd: dir, encoding: "utf8" });
  assert.equal(run(NEST, "w", "conf.nest", "-o", "conf.mjs").status, 0);
  const { stdout, stderr } = run(process.execPath, "main.mjs");
  const expected = doc.split("$ nest w conf.nest -o conf.mjs && node main.mjs\n")[1].split("\x60")[0];
  assert.equal(stdout, expected, stderr);
});

// --- Terms ---

const NESTED = String.raw`[[vpa]]
%ignore @comment @space
%define ID /[a-z]+/
main = {
  *common
  EOF .end
}
*common = {
  ID &head @call
  ID @name
  list
  note
  /\s+/ @space
}
list = "(" @open .begin {
  *common
  ")" @close .end
}
note = "{" .begin {
  /[^{}]+/ @comment
  note
  "}" .end
}
head = {
  "(" @open
  /[^()]/ @name
  ")" .end
}
[[ll]]
main = item*
list = item* @close
item = [
  @call
  @name
  @open list
]
`;

// "name start-end", scopes in brackets, ignored tokens with a minus
const show = ({ terms }) =>
  terms.map((t) => `${t.isIgnored ? "-" : ""}${t.isScope ? `[${t.name}]` : t.name} ${t.start}-${t.end}`);

test("scopes and ignored tokens", async () => {
  const parser = await openGrammar(NESTED);
  const nested = parser.tokens("a(b) {c{d}e}f");
  assert.deepEqual(nested.errors, []);
  assert.deepEqual(show(nested), [
    "call 0-1", "open 1-2", "[list] 1-4", "call 2-3", "close 3-4", "-space 4-5",
    "[note] 5-12", "-comment 6-7", "[note] 7-10", "-comment 8-9", "-comment 10-11", "name 12-13",
  ]); // nothing of the trial run
  // not closed: up to the end of the text. The trial fails there too.
  const unclosed = parser.tokens("a(b {c");
  assert.deepEqual(show(unclosed), [
    "name 0-1", "open 1-2", "[list] 1-6", "name 2-3", "-space 3-4", "[note] 4-6", "-comment 5-6",
  ]);
  assert.deepEqual(unclosed.errors.map((e) => [e.kind, e.scope, e.scopeStart, e.term, e.start, e.end, e.message]), [
    ["unclosed", "note", 4, null, 6, 6, "unclosed note"],
    ["unclosed", "list", 1, null, 6, 6, "unclosed list"],
  ]);
  assert.deepEqual(show(parser.tokens("")), []);
  parser.parse("a"); // reports no terms
  assert.deepEqual(show(parser.tokens("a(b) {c{d}e}f")), show(nested)); // nothing is left of the others
});

// --- Positions ---

const PAIRS = `[[vpa]]
main = {
  /[^!é()]/ @a
  /é+/ .check
  list
  EOF .end
}
list = "(" .begin {
  /[^!é()🈀]/ @a
  ")" .end
}
%effect .check = @a | @b
%example "éé" .check = @b
[[ll]]
main = item* @b
item = [
  @a
  list
]
list = @a*
`;

test("positions are UTF-16 offsets", async () => {
  const parser = await openGrammar(PAIRS);
  const text = "😀x!é😀éé\ud83d.";
  const { terms, errors } = parser.tokens(text);
  assert.deepEqual(show({ terms }), ["a 0-2", "a 2-3", "a 5-7", "b 7-9", "a 9-10", "a 10-11"]);
  assert.deepEqual(errors.map((e) => [e.kind, e.scope, e.term, e.start, e.end, e.message]), [
    ["skipped", "main", null, 3, 4, "token error"],
    ["rejected", "main", "a", 9, 10, "[main]: syntax error at @a"],
  ]);
  const version = parser.parse("😀(x😀)éé");
  const [first, second] = version.root.item;
  assert.deepEqual([first.a.$text, first.a.$start, first.a.$end], ["😀", 0, 2]);
  assert.deepEqual([...second.list.a].map((a) => [a.$text, a.$start]), [["x", 3], ["😀", 4]]);
  assert.deepEqual([version.root.b.$text, version.root.b.$start, version.root.$end], ["éé", 7, 9]);
  assert.equal(parser.parse("\ude00éé").text, "\ufffdéé");
});

test("what was expected", async () => {
  const parser = await openGrammar(`[[vpa]]
main = {
  /[a-z]/ @name
  ' '
  *ops
  list
  EOF .end
}
*ops = @{
  '='
  '\\n'
}
*face = @{
  '😀'
}
list = "(" .begin {
  /[a-z]/ @name
  *face
  ")" .end
}
[[ll]]
main = pair* name
pair = '=' name list '\\n'
name = @name
list = '😀' name
`);
  const errors = (text) =>
    parser.parse(text).errors.map((e) => [e.scope, e.scopeStart, e.term, e.rule, e.expected, e.start, e.message]);
  assert.deepEqual(errors("=a(😀a) a"), [["main", 0, "name", "pair", "lit.\n", 8, '[main > pair]: syntax error at @name, expected "\\x0a"']]);
  assert.deepEqual(errors("=a(😀)\na"), [["list", 2, null, null, "name", 5, "[list]: ends too early, expected name"]]);
  assert.deepEqual(errors("=aa"), [["main", 0, "name", "pair", "list", 2, "[main > pair]: syntax error at @name, expected list"]]);
  assert.deepEqual(errors("a="), [["main", 0, "lit.=", null, null, 1, '[main]: syntax error at "="']]);
});

test("edits that split and join surrogate pairs", async () => {
  const parser = await openGrammar(PAIRS);
  const fresh = await openGrammar(PAIRS);
  const texts = [
    "(😀)(a)éé", "(🈀)(a)éé", "(😁)(a)éé", // the first two end with the same unit
    "(\ud83d)(a)éé", "(\ude00)(a)éé", "(\ud83d\ud83d)(a)éé", "(😀😀)(a)éé", "(🀀)(a)éé",
    "(😀)(a)éé", "\ud83d(😀)(a)éé", "😀(😀)(a)éé", "😀😀(😀)(a)éé", "", "\ud83d", "😀", "\ude00", "éé",
  ];
  let version = parser.parse("");
  for (const from of texts) {
    for (const to of texts) {
      const old = parser.edit(version, from);
      version = parser.edit(old, to);
      assert.equal(dump(version), dump(fresh.parse(to)), JSON.stringify([from, to]));
      assert.equal(dump(old), dump(fresh.parse(from)));
    }
  }
});

// --- Random grammars, against `nest p` ---

function newRandom(seed) {
  return (n) => {
    seed ^= seed << 13;
    seed ^= seed >>> 17;
    seed ^= seed << 5;
    return (seed >>> 0) % n;
  };
}

function randomGrammar(random) {
  const pick = (values) => values[random(values.length)];
  const item = () => pick(["a", "b", "c", "é", "😀", "[a-b]", "[b-c]", "[^a]"]) + pick(["", "", "?", "*", "+"]);
  const regexp = () => `/${pick(["a", "b", "c", "[a-c]", "é"])}${item()}${pick(["", item()])}/`;
  const lookahead = () => pick(["", "", "", ` &${regexp()}`, ` !${regexp()}`, " &x", " !x", " &.v"]);
  const units = () => pick(["", " @a", " @b @c", " @i", " .w", " .fail"]);
  const lines = (size) => Array.from({ length: size }, () => `  ${regexp()}${lookahead()}${units()}\n`).join("");
  const eof = () => pick(["", "  EOF .end\n"]);
  const scope = (name) =>
    `${name} = ${regexp()} @d .begin {\n  "." @e .end\n${lines(random(4))}  *all\n${eof()}}\n`;
  return `[[vpa]]
%ignore @i
%effect .w = @a | .fail
%example "a" .v = true
%example "ab" .w = @a | .fail
%example "b" .w = @a
main = {
${lines(1 + random(4))}  *all
  EOF .end
}
*all = {
  "1" @a
  "2" @b
  "3" @c
  "4" @d
  "5" @e
  "!" &x @f
  s
  t
}
${scope("s")}${scope("t")}x = {
  "." .end
  /[a-c]/ @a
${lines(random(2)).replace(/ [&!]x/g, "")}}
[[ll]]
main = item*
s = item*
t = item*
item = [
  @a\n  @b\n  @c\n  @d\n  @e\n  @f\n  s\n  t
]
`;
}


test("random grammars and edits", async () => {
  const random = newRandom(7);
  const randomText = (size) =>
    Array.from({ length: size }, () => ["a", "b", "c", "é", "😀", ".", "!", "3", "\n"][random(9)]).join("");
  const texts = Array.from({ length: 6 }, (_, i) => randomText(i * 12));
  let count = 0;
  let errorCount = 0;
  let treeCount = 0;
  for (let i = 0; count < 60; i++) {
    assert.ok(i < 1000);
    const grammar = randomGrammar(random);
    if (spawnSync(NEST, ["v", "-"], { input: grammar }).status !== 0) {
      continue; // two lines may have the same match, for example
    }
    const file = path.join(path.dirname(NEST), "random.nest");
    fs.writeFileSync(file, grammar);
    const parser = await openGrammar(grammar);
    const versions = [];
    for (const text of texts) {
      const version = parser.parse(text);
      const { stdout, stderr } = spawnSync(NEST, ["p", file], { input: text, encoding: "utf8" });
      const at = `${grammar}\n${JSON.stringify(text)}`;
      assert.equal(errorLines(text, version.errors).join(""), stderr.replace(/^.*: warning: .*\n/gm, ""), at);
      assert.deepEqual(parser.tokens(text).errors, version.errors);
      if (!version.errors.length) {
        assert.equal(treeLines("main", version.root), withoutLiterals(stdout), at);
        treeCount++;
      }
      errorCount += version.errors.length;
      versions.push([version, dump(version)]);
    }
    const fresh = await openGrammar(grammar);
    for (let j = 0; j < 30; j++) {
      const [old] = versions[random(versions.length)];
      const start = random(old.text.length + 1);
      const text = old.text.slice(0, start) + randomText(random(4)) + old.text.slice(start + random(5));
      const version = parser.edit(old, text);
      const expected = dump(fresh.parse(text));
      assert.equal(dump(version), expected, `${grammar}\n${JSON.stringify([old.text, text])}`);
      versions.push([version, expected]);
    }
    versions.forEach(([version, expected]) => assert.equal(dump(version), expected)); // they are all still there
    count++;
  }
  assert.ok(errorCount > 100 && treeCount > 60, `${errorCount} ${treeCount}`);
});

// --- Fields ---

test("names from JS, separators, branches", async () => {
  const { open } = await load(String.raw`[[vpa]]
%ignore @space
main = {
  /[a-z]+/ @constructor
  /\d+/ @__proto__
  /[+\-]/ @toString
  / +/ @space
  /"/ @quote
  "\"\\\n'" @mixed
  "$x" @template
  *literals
  paren
  EOF .end
}
*literals = @{
  "=>"
  "\\"
  "\n"
}
paren = "(" .begin {
  /[a-z]+/ @constructor
  "," @comma
  ")" .end
}
[[ll]]
main = line*
line = [
  "=>" sum : arrow
  "\\" pair : __proto__
  "\n" @quote? : valueOf
  @constructor @toString @constructor @toString? : twice
  @mixed : one
  @template @mixed+ @template : many
  paren
]
sum = @__proto__*<@toString>
pair = @__proto__ @quote?
paren = @constructor+<@comma>
`);
  const parser = await open();
  const [arrow, pair, value, twice, paren, failed, ...rest] =
    parser.parse('=> 1+2 - 3 \\ 4 " \n" a+b (c,d) (,) "\\\n\'').root.line;
  const texts = (nodes) => [...nodes].map(({ $text }) => $text);
  assert.equal(rest.length, 1);

  assert.equal(arrow.$is.arrow, true);
  assert.equal(arrow.$is.__proto__, false);
  assert.deepEqual(Object.keys(arrow.$is), ["arrow", "__proto__", "valueOf", "twice", "one", "many", "paren"]);
  const numbers = arrow.sum.__proto__;
  assert.deepEqual(texts(numbers), ["1", "2", "3"]);
  assert.deepEqual(texts(numbers), ["1", "2", "3"]); // again
  assert.deepEqual(texts(arrow.sum.toString), ["+", "-"]);
  assert.equal(arrow.sum.$is, undefined);

  assert.equal(pair.$is.__proto__, true);
  assert.deepEqual([pair.pair.__proto__.$text, pair.pair.quote.$text], ["4", '"']);
  assert.deepEqual([pair.sum, pair.paren, pair.quote, pair.constructor$1], [null, null, null, null]);
  assert.equal(value.quote.$text, '"');
  assert.deepEqual([twice.constructor$1.$text, twice.toString$1.$text, twice.constructor$2.$text], ["a", "+", "b"]);
  assert.equal(twice.toString$2, null);

  assert.deepEqual(texts(paren.paren.constructor), ["c", "d"]);
  assert.deepEqual(texts(paren.paren.comma), [","]);
  assert.deepEqual([paren.paren.$failed, paren.paren.$text], [false, "(c,d)"]);
  assert.deepEqual([failed.paren.$failed, failed.paren.$text], [true, "(,)"]);
  assert.deepEqual(texts(failed.paren.constructor), []);

  // repeated in one branch only: a list in both
  assert.deepEqual([rest[0].$is.one, texts(rest[0].mixed)], [true, ["\"\\\n'"]]);
  const [many] = parser.parse("$x\"\\\n'\"\\\n'$x").root.line;
  assert.deepEqual([many.$is.many, texts(many.mixed).length, texts(arrow.mixed)], [true, 2, []]);
});

// --- Hooks ---

// The strings of doc/skill.md, "Counting in hooks"
const STRINGS = String.raw`[[vpa]]
main = {
  *code
  EOF .end
}
*code = {
  /[a-z ]/ @word
  string
}
string = /\$*"/ .open_string .begin {
  /[^"$]+|\$+/ @text
  template
  /\$+\{7b}/ @text
  /"/ .close_string .end
}
template = /\$+\{7b}/ &.is_template .begin {
  *code
  "}" .end
}
[[ll]]
main = item*
string = part*
template = item*
item = [
  @word
  string
]
part = [
  @text
  template
]
`;

function stringHooks() {
  const quotes = [{ outer: 0, dollars: 0 }]; // every state, never changed
  const calls = { count: 0 };
  let current = 0;
  const dollars = (text) => text.match(/^\$*/)[0].length;
  return {
    calls,
    hooks: {
      open_string(start, end, text) {
        const quote = { outer: current, dollars: dollars(text) || 1 };
        const same = (q) => q.outer === quote.outer && q.dollars === quote.dollars;
        current = quotes.findIndex(same);
        if (current < 0) {
          current = quotes.push(quote) - 1;
        }
      },
      close_string() {
        calls.count++;
        current = quotes[current].outer;
      },
      is_template: (start, end, text) => dollars(text) >= quotes[current].dollars,
    },
    save: () => current,
    load: (state) => (current = state),
  };
}

test("hooks with a state, over edits", async () => {
  const { open, exampleHooks } = await load(STRINGS);
  const options = stringHooks();
  const parser = await open(options);
  const fresh = await open(stringHooks());
  const text = '$$"${ a $${ b "${c} d" }"';
  const [string] = parser.parse(text).root.item;
  assert.deepEqual([...string.string.part].map(({ template }) => template?.$text ?? null), [null, null, '$${ b "${c} d" }']);

  const random = newRandom(5);
  const pieces = ['"', '"', "$", "$", "${", "}", "a", "b "];
  const versions = [parser.parse(text)];
  for (let i = 0; i < 400; i++) {
    const old = versions[random(versions.length)];
    const start = random(old.text.length + 1);
    const inserted = Array.from({ length: random(4) }, () => pieces[random(pieces.length)]).join("");
    const newText = old.text.slice(0, start) + inserted + old.text.slice(start + random(4));
    const version = parser.edit(old, newText);
    assert.equal(dump(version), dump(fresh.parse(newText)), JSON.stringify([old.text, newText]));
    versions.push(version);
  }

  // what an edit does not touch is not lexed again
  const long = '"${a}" '.repeat(100);
  const version = parser.parse(long);
  options.calls.count = 0;
  parser.edit(version, `${long}"a"`);
  assert.equal(options.calls.count, 1);

  assert.deepEqual(Object.keys(exampleHooks), ["open_string", "close_string"]); // no example for .is_template
  assert.equal(exampleHooks.close_string(0, 1, '"'), 0);
  await assert.rejects(open(), /hook \.open_string is missing/);
  await assert.rejects(open({ hooks: exampleHooks }), /hook \.is_template is missing/);
  await assert.rejects(open({ ...options, load: undefined }), /save and load/);
});

const HOOK = String.raw`[[vpa]]
main = {
  "a" .constructor
  "b" .constructor
  EOF .end
}
%effect .constructor = @a | @b
%example "a" .constructor = @a
[[ll]]
main = item*
item = [
  @a
  @b
]
`;

test("results of hooks", async () => {
  const { open, exampleHooks } = await load(HOOK);
  assert.deepEqual([exampleHooks.constructor(0, 1, "a"), exampleHooks.constructor(0, 1, "b")], [1, 0]);
  await assert.rejects(open({ hooks: {} }), /hook \.constructor is missing/); // not that of Object
  const calls = [];
  const hooks = {
    result: 3,
    constructor(...args) { // may use `this`
      calls.push(args);
      return args[2] === "a" ? this.result : 2;
    },
  };
  const parser = await open({ hooks });
  const { terms } = parser.tokens("ab");
  assert.deepEqual(show({ terms }), ["a 0-1", "b 0-1", "b 1-2"]);
  assert.deepEqual(calls, [[0, 1, "a"], [1, 2, "b"]]);
  hooks.result = true;
  assert.deepEqual(show(parser.tokens("a")), ["a 0-1"]);
  hooks.result = undefined;
  assert.deepEqual(show(parser.tokens("a")), []);
});

test("failures", async () => {
  const { open } = await load(HOOK);
  const failing = async (hook) => {
    let run = () => 1;
    const parser = await open({ hooks: { constructor: (...args) => run(...args) } });
    const version = parser.parse("aa");
    const before = dump(version);
    run = (...args) => hook(parser, version, ...args);
    return { parser, version, before };
  };
  const cases = [
    [() => 4, /^Error: hook 4 returned an undeclared effect at 0-1$/],
    [() => { throw new TypeError("mine"); }, /^TypeError: mine$/],
    [(parser) => parser.parse(""), /a hook can't use its own parser/],
  ];
  for (const [hook, message] of cases) {
    const { parser, version, before } = await failing(hook);
    assert.throws(() => parser.edit(version, "aab".repeat(50000)), message);
    assert.throws(() => parser.parse(""), /dead/);
    assert.throws(() => parser.tokens(""), /dead/);
    assert.equal(dump(version), before);
  }
  const nothing = await failing(() => { throw undefined; });
  assert.throws(() => nothing.parser.parse("a"));
  assert.throws(() => nothing.parser.parse(""), /dead/);

  // a hook may read an older version, while the tree grows
  let reads = 0;
  const reading = await failing((parser, version) => {
    reads += [...version.root.item].length;
    return 1;
  });
  reading.parser.edit(reading.version, "a".repeat(100000));
  assert.equal(reads, 200000);

  const other = await open({ hooks: { constructor: () => 1 } });
  assert.throws(() => other.edit(reading.version, ""), /not a version of this parser/);
});

// --- Memory ---

async function openRuntime() {
  const module = await WebAssembly.compile(fs.readFileSync(path.join(__dirname, "../build/nest_wasm_runtime.wasm")));
  const env = Object.fromEntries(WebAssembly.Module.imports(module).map(({ name }) => [name, () => {}]));
  return (await WebAssembly.instantiate(module, { env })).exports;
}

test("malloc, realloc and free", async () => {
  const { malloc, realloc, free, memory } = await openRuntime();
  const random = newRandom(3);
  const blocks = []; // { at, size, byte }
  const bytes = ({ at, size }) => new Uint8Array(memory.buffer, at, size);
  const isFilled = (block, size) => bytes(block).subarray(0, size).every((byte) => byte === block.byte);
  const randomSize = () => random([40, 3000, 300000][random(3)]);
  const firstSize = memory.buffer.byteLength;
  for (let i = 0; i < 5000; i++) {
    const kind = blocks.length < 60 ? random(3) : 2;
    const index = random(blocks.length || 1);
    const block = blocks[index];
    if (kind === 0 || !block) {
      const size = randomSize();
      blocks.push({ at: Number(malloc(BigInt(size))), size, byte: i & 255 });
    } else if (kind === 1) {
      const size = randomSize();
      const kept = Math.min(size, block.size);
      block.at = Number(realloc(BigInt(block.at), BigInt(size)));
      assert.ok(isFilled(block, kept));
      Object.assign(block, { size, byte: i & 255 });
    } else {
      assert.ok(isFilled(block, block.size)); // no other block has written to it
      free(BigInt(block.at));
      blocks.splice(index, 1);
      continue;
    }
    const changed = kind === 1 && block ? block : blocks.at(-1);
    assert.ok(changed.at >= 1 << 20 && changed.at % 16 === 0); // behind the stack
    bytes(changed).fill(changed.byte);
  }
  assert.ok(blocks.every((block) => isFilled(block, block.size)));
  assert.ok(memory.buffer.byteLength > firstSize && memory.buffer.byteLength < 1e8); // it grows, and is used again
  assert.equal(malloc(1n << 60n), 0n);
  assert.equal(malloc(1n << 39n), 0n); // more than an engine allows
  free(0n);
  assert.ok(realloc(0n, 5n) > 0n);
});
