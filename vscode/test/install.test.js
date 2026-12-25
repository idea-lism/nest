const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { beforeEach, afterEach, test } = require("node:test");
const { install, installed, latestRelease, uninstall } = require("../src/install.js");
const { newDir, release, serve } = require("./releases.js");

let dir;
beforeEach(() => (dir = newDir()));
afterEach(() => fs.rmSync(dir, { recursive: true }));

const isTarball = (url) => url.endsWith(".tar.gz");

async function installFirst() {
  serve(release("v1.0.0", Buffer.from("old")));
  await install(await latestRelease("linux-x64"), dir);
}

test("a release for each platform", async () => {
  const program = Buffer.from("x".repeat(1000));
  serve(release("v1.2.3", program));
  for (const [platform, name] of [["darwin-arm64", "nest"], ["linux-x64", "nest"], ["win32-x64", "nest.exe"]]) {
    const { tag, file } = await install(await latestRelease(platform), dir);
    assert.equal(tag, "v1.2.3");
    assert.equal(path.basename(file), name);
    assert.deepEqual(fs.readFileSync(file), program);
    assert.deepEqual(await installed(dir), { tag, file });
    if (process.platform !== "win32") {
      assert.equal(fs.statSync(file).mode & 0o700, 0o700);
    }
  }
});

test("an update", async () => {
  assert.equal(await installed(dir), undefined);
  await installFirst();
  const old = await installed(dir);
  serve(release("v1.0.1", Buffer.from("new")));
  const { file } = await install(await latestRelease("linux-x64"), dir);
  assert.equal(fs.readFileSync(old.file, "utf8"), "old"); // it may still run
  await uninstall(old);
  assert.equal(fs.readFileSync(file, "utf8"), "new");
  assert.equal(fs.readdirSync(dir).length, 2); // the copy and current.json
});

test("unknown platform", async () => {
  const urls = serve({});
  await assert.rejects(latestRelease("linux-arm64"), /no package of nest for linux-arm64.*nest\.path/);
  assert.deepEqual(urls, []);
});

// `serveBroken` gets the files of the new release and the url of the package.
async function expectFailure(serveBroken, message) {
  await installFirst();
  const current = await installed(dir);
  const before = fs.readdirSync(dir, { recursive: true });
  const files = release("v1.0.1", Buffer.from("new"));
  serve(files);
  const newest = await latestRelease("linux-x64");
  serveBroken(files, newest.url);
  await assert.rejects(install(newest, dir), message);
  assert.deepEqual(fs.readdirSync(dir, { recursive: true }), before);
  assert.deepEqual(await installed(dir), current);
  assert.equal(fs.readFileSync(current.file, "utf8"), "old");
}

test("wrong digest", () =>
  expectFailure((files, url) => serve({ ...files, [url]: Buffer.from("something else") }), /wrong SHA-256/));

test("no network", () =>
  expectFailure(() => {
    globalThis.fetch = async () => {
      throw new TypeError("fetch failed", { cause: new Error("offline") });
    };
  }, /can't download .*: offline/));

test("interrupted download", () =>
  expectFailure((files, url) => {
    const body = new ReadableStream({
      start: (controller) => controller.enqueue(files[url].subarray(0, 50)),
      pull: (controller) => controller.error(new Error("interrupted")),
    });
    globalThis.fetch = async () => new Response(body);
  }, /can't download .*: interrupted/));

test("the package is gone", () => expectFailure(() => serve({}), /status 404/));

test("releases that can't be trusted", async () => {
  const latest = "https://api.github.com/repos/idea-lism/nest/releases/latest";
  const urls = serve({ [latest]: JSON.stringify({ tag_name: "v1.0.0/../..", assets: [] }) });
  await assert.rejects(latestRelease("linux-x64"), /unexpected name of a release/);
  serve({ [latest]: JSON.stringify({ tag_name: "v1.0.0", assets: [{ name: "nest-v1.0.0-linux-x86_64.tar.gz" }] }) });
  await assert.rejects(latestRelease("linux-x64"), /with a SHA-256/);
  assert.ok(!urls.some(isTarball));
});
