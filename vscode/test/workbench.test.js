// The workbench in a stand-in for VS Code, with the real `nest`: build it first, or set NEST.
const assert = require("node:assert/strict");
const { once } = require("node:events");
const fs = require("node:fs");
const path = require("node:path");
const { beforeEach, test } = require("node:test");
const { NEST, activate, edit, events, newDocument, state } = require("./vscode.js");

const GRAMMAR = String.raw`[[vpa]]
%ignore @space
main = {
  /\d+/ @number
  /[a-z]+/ @name
  /\s+/ @space
  str
  EOF .end
}
str = "{" .begin {
  /[^{}\d]+/ @text
  /\d+/ @number
  str
  "}" .end
}
[[ll]]
main = item*
str = part*
item = [
  @number
  @name
  str
]
part = [
  @number
  @text
  str
]
`;

let grammar;

beforeEach(() => {
  state.settings.path = NEST;
  grammar = newDocument(GRAMMAR);
  state.documents = [grammar];
  state.activeDocument = grammar;
});

async function until(isDone) {
  while (!isDone()) {
    await new Promise((resolve) => setTimeout(resolve, 5));
  }
}

const statusIs = (pattern) => until(() => pattern.test(state.status ?? ""));

// "text color" of each part that has a color
async function colors(document) {
  const result = await state.provider.provideDocumentSemanticTokens(document);
  if (!result) {
    return undefined;
  }
  const lines = document.text.split("\n");
  const parts = [];
  let line = 0;
  let from = 0;
  for (let i = 0; i < result.data.length; i += 5) {
    const [lineDelta, delta, size, type] = result.data.subarray(i);
    from = lineDelta ? delta : from + delta;
    line += lineDelta;
    parts.push(`${lines[line].slice(from, from + size)} ${state.provider.legend.types[type]}`);
  }
  return parts;
}

// Returns the document of the text.
async function open(text) {
  activate();
  state.picked = "New Text";
  const shown = once(events, "shown");
  await state.commands["nest.openWorkbench"]();
  const [document, options] = await shown;
  assert.equal(options.viewColumn, -2);
  document.text = text;
  return document;
}

test("the colors follow the grammar and the text", async () => {
  const text = await open("a 1 {b\n2 {c}}");
  assert.equal(text.languageId, "nest-text");
  assert.equal(text.languageId, state.provider.selector.language);
  await once(events, "colors");
  await statusIs(/^\$\(check\) /);
  assert.deepEqual(await colors(text), ["1 number", "{b string", "2 number", " {c}} string"]);

  edit(text, "a 1", "a 1 1!");
  assert.deepEqual(await colors(text), ["1 number", "1 number", "{b string", "2 number", " {c}} string"]);
  const [error] = state.shown.get("untitled:1");
  assert.deepEqual([error.message, error.severity, error.range.numbers], ["token error", 0, [0, 5, 0, 6]]);

  // a valid change
  edit(grammar, "/[a-z]+/ @name", "/[a-z]+/ @type_name");
  edit(grammar, "  @name", "  @type_name");
  await once(events, "colors");
  assert.equal((await colors(text))[0], "a type");

  // an invalid one keeps the parser: from nest s
  edit(grammar, "/[a-z]+/ @type_name", "/[a-z]+/ @type_name ^");
  await statusIs(/Old parser.*:5:\d+: unexpected '\^'/);
  assert.equal((await colors(text))[0], "a type");
  edit(grammar, " ^", "");
  await once(events, "colors");
  await statusIs(/check/);
  // and one that only the parser finds
  edit(grammar, "/[a-z]+/ @type_name", "/[a-z]+/ &.is_type @type_name");
  await statusIs(/Old parser.*hook \.is_type is missing.*%example/);
  assert.equal((await colors(text))[0], "a type");
  // the example lines stand in for hooks
  edit(grammar, "[[vpa]]\n", '[[vpa]]\n%example "a" .is_type = true\n');
  await once(events, "colors");
  await statusIs(/check/);
  assert.equal((await colors(text))[0], "a type");
});

test("the grammar is broken at first", async () => {
  grammar.text = GRAMMAR.replace("EOF", "EOF ^");
  const text = await open("1");
  await statusIs(/No parser yet/);
  assert.equal(await colors(text), undefined);
  edit(grammar, "^", "");
  await once(events, "colors");
  assert.deepEqual(await colors(text), ["1 number"]);
});

test("many changes, and only the last one counts", async () => {
  const text = await open("1 a");
  for (let i = 0; i < 20; i++) {
    edit(grammar, i % 2 ? "@str_name\n  /\\s" : "@name\n  /\\s", i % 2 ? "@name\n  /\\s" : "@str_name\n  /\\s");
    edit(grammar, i % 2 ? "  @str_name\n  str" : "  @name\n  str", i % 2 ? "  @name\n  str" : "  @str_name\n  str");
    await new Promise((resolve) => setTimeout(resolve, i));
  }
  edit(grammar, "@name\n  /\\s", "@op_name\n  /\\s");
  edit(grammar, "  @name\n  str", "  @op_name\n  str");
  await statusIs(/check/);
  let result;
  for (let i = 0; i < 400 && result?.[1] !== "a operator"; i++) {
    result = await colors(text);
    await new Promise((resolve) => setTimeout(resolve, 5));
  }
  assert.deepEqual(result, ["1 number", "a operator"]);
});

test("a parser that hangs is killed", async () => {
  grammar.text = `[[vpa]]
main = {
  /a/ &t @number
  /./ @name
  EOF .end
}
t = {
  /a/ &t
  /b/ .end
}
[[ll]]
main = item*
item = [
  @number
  @name
]
`;
  const text = await open("aab");
  await once(events, "colors"); // only a warning
  assert.deepEqual(await colors(text), ["aa number"]);
  edit(text, "aab", `${"a".repeat(60)}b`);
  assert.equal(await colors(text), undefined);
  assert.match(state.status, /needs more than 2 s/);
  edit(text, "a".repeat(60), "a");
  assert.deepEqual(await colors(text), ["a number"]); // in a new worker
  assert.match(state.status, /check/);
});

test("closing gives the language back", async () => {
  const file = path.join(state.dir, "a.txt");
  fs.writeFileSync(file, "");
  activate();
  state.picked = "Open a File...";
  await state.commands["nest.openWorkbench"](); // nothing is chosen
  assert.equal(state.status, undefined);
  state.chosenFile = { path: file, toString: () => file };
  await state.commands["nest.openWorkbench"]();
  const text = state.documents[1];
  assert.equal(text.languageId, "nest-text");
  await once(events, "colors");
  events.emit("close", grammar);
  await until(() => text.languageId === "plaintext");
  assert.equal(state.status, undefined);
  assert.equal(await colors(text), undefined);

  // the user takes another language: it stays
  await state.commands["nest.openWorkbench"]();
  const again = state.documents[2];
  events.emit("close", again);
  again.languageId = "json";
  await new Promise(setImmediate);
  assert.equal(again.languageId, "json");
  assert.equal(state.status, undefined);
});

test("only for grammars", async () => {
  activate();
  state.activeDocument = newDocument("", "plaintext");
  const message = once(events, "message");
  await state.commands["nest.openWorkbench"]();
  assert.match((await message)[0], /Open a \.nest file first/);
  state.activeDocument = grammar;
  state.picked = "Open a File...";
  state.chosenFile = grammar.uri;
  const refused = once(events, "message");
  await state.commands["nest.openWorkbench"]();
  assert.match((await refused)[0], /can't be the grammar itself/);
});
