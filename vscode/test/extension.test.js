// The extension in a stand-in for VS Code, with the real `nest s`: build it first, or set NEST.
const assert = require("node:assert/strict");
const { once } = require("node:events");
const fs = require("node:fs");
const path = require("node:path");
const { beforeEach, test } = require("node:test");
const { release, serve } = require("./releases.js");
const { NEST, activate, edit, events, newDocument, state } = require("./vscode.js");

const BAD = "[[vpa]]\nmain = {\n  /a/ @a ^\n  EOF .end\n}\n[[ll]]\nmain = @a\n";

beforeEach(() => (state.documents = [newDocument(BAD)]));

test("diagnostics follow the text", async () => {
  const urls = serve({});
  state.settings.path = NEST;
  activate();
  const [[error]] = await once(events, "diagnostics");
  assert.deepEqual([error.message, error.severity, error.range.numbers], ["unexpected '^'", 0, [2, 9, 2, 9]]);

  const [document] = state.documents;
  edit(document, " ^", "");
  assert.deepEqual(await once(events, "diagnostics"), [[]]);

  state.documents = [];
  events.emit("close", document);
  assert.equal(state.shown.size, 0);
  state.documents = [newDocument("^", "plaintext")];
  events.emit("open", state.documents[0]);
  state.documents = [newDocument(BAD)];
  events.emit("open", state.documents[0]);
  assert.equal((await once(events, "diagnostics"))[0].length, 1);
  assert.deepEqual(urls, []); // nest.path wins
});

test("names lead to their definitions", async () => {
  const [document] = state.documents;
  state.settings.path = NEST;
  activate();
  await new Promise(setImmediate); // the server runs, but is not initialized
  const find = (text) =>
    state.definitionProvider.provideDefinition(document, document.positionAt(document.text.lastIndexOf(text)));
  const [location] = await find("@a");
  assert.deepEqual([location.uri, location.range.numbers], [document.uri, [2, 6, 2, 8]]);
  edit(document, "main", "\n\nmain"); // the answer is about the new text
  assert.deepEqual((await find("main")).map(({ range }) => range.numbers), [[3, 0, 3, 4]]);
  assert.deepEqual(await find("EOF"), []);
});

test("an older nest without definitions, and one that ends", { skip: process.platform === "win32" }, async () => {
  const file = path.join(state.dir, "old");
  const answer = (message) => `Content-Length: ${message.length}\\r\\n\\r\\n${message}`;
  const error = '{"id":1,"error":{"code":-32601,"message":""}}';
  fs.writeFileSync(file, `#!/bin/sh\nprintf '${answer('{"id":0,"result":{}}')}${answer(error)}'\nsleep 0.3\n`, { mode: 0o755 });
  state.settings.path = file;
  activate();
  const find = () => state.definitionProvider.provideDefinition(state.documents[0], { line: 0, character: 0 });
  assert.deepEqual(await Promise.all([find(), find()]), [undefined, undefined]);
  assert.equal(await find(), undefined);
});

test("a relative nest.path is refused", async () => {
  state.settings.path = "nest";
  activate();
  assert.match((await once(events, "message"))[0], /must be an absolute path: nest/);
});

test("nest.path changes", async () => {
  state.settings.path = path.join(state.dir, "none");
  activate();
  assert.match((await once(events, "message"))[0], /nest s has stopped: .*ENOENT/);
  state.settings.path = NEST;
  events.emit("configuration", { affectsConfiguration: (name) => name === "nest.path" });
  assert.equal((await once(events, "diagnostics"))[0].length, 1);
});

const isPosix = process.platform !== "win32"; // these programs are scripts

test("download only after asking", { skip: !isPosix }, async () => {
  const urls = serve(release("v1.0.0", Buffer.from(`#!/bin/sh\nexec '${NEST}' "$@"\n`)));
  activate();
  assert.match((await once(events, "message"))[0], /Download nest v1\.0\.0 from GitHub\?/);
  await new Promise(setImmediate);
  assert.equal(urls.length, 1);
  assert.deepEqual(fs.readdirSync(state.dir), []);

  state.answers = { Download: "Download" };
  events.emit("configuration", { affectsConfiguration: () => true });
  assert.equal((await once(events, "diagnostics"))[0].length, 1);
  assert.equal(urls.length, 3);

  // a new release, whose program does not work
  serve(release("v1.0.1", Buffer.from("#!/bin/sh\necho broken >&2\nexit 2\n")));
  state.answers = { available: "Update" };
  events.emit("configuration", { affectsConfiguration: () => true });
  assert.match((await once(events, "message"))[0], /nest v1\.0\.1 is available\. You have v1\.0\.0/);
  assert.match((await once(events, "message"))[0], /nest s has stopped: broken/);
  while (fs.readdirSync(state.dir).length > 2) {
    await new Promise((resolve) => setTimeout(resolve, 5)); // until the old copy is gone
  }
  assert.ok(fs.readdirSync(state.dir).includes("current.json"));

  // without network the copy still works
  serve({});
  events.emit("configuration", { affectsConfiguration: () => true });
  assert.match((await once(events, "log"))[0], /status 404/);
});

test("no nest and no network", async () => {
  activate();
  assert.match((await once(events, "message"))[0], /No nest to find errors with: .*(status 404|no package)/);
});
