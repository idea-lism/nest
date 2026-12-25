// Test helper: releases of nest as GitHub shows them, by replacing fetch()
const fs = require("node:fs");
const path = require("node:path");
const { gzipSync } = require("node:zlib");

const RELEASES = "https://github.com/idea-lism/nest/releases";
const PLATFORMS = { "macos-arm64": "nest", "linux-x86_64": "nest", "windows-x86_64": "nest.exe" };

function tarEntry(name, content) {
  const header = Buffer.alloc(512);
  header.write(name, 0);
  header.write("0000755\0", 100);
  header.write(`${content.length.toString(8).padStart(11, "0")}\0`, 124);
  return Buffer.concat([header, content, Buffer.alloc((512 - (content.length % 512)) % 512)]);
}

// Returns { url: bytes, or { redirect } }. `program`: a Buffer
function release(tag, program) {
  const files = { [`${RELEASES}/latest`]: { redirect: `${RELEASES}/tag/${tag}` } };
  for (const [platform, name] of Object.entries(PLATFORMS)) {
    const folder = `nest-${tag}-${platform}`;
    files[`${RELEASES}/download/${tag}/${folder}.tar.gz`] = gzipSync(
      Buffer.concat([
        tarEntry(`${folder}/`, Buffer.alloc(0)),
        tarEntry(`${folder}/README.md`, Buffer.from("nest")),
        tarEntry(`${folder}/${name}`, program),
        Buffer.alloc(1024),
      ]),
    );
  }
  return files;
}

// Where a test can install to
function newDir() {
  const build = path.join(__dirname, "../../build/vscode");
  fs.mkdirSync(build, { recursive: true });
  return fs.mkdtempSync(build + path.sep);
}

// Returns the urls that were asked for.
function serve(files) {
  const urls = [];
  globalThis.fetch = async (url) => {
    urls.push(url);
    const file = files[url];
    const response = file ? new Response(file.redirect ? "" : file) : new Response("not found", { status: 404 });
    return Object.defineProperty(response, "url", { value: file?.redirect ?? url });
  };
  return urls;
}

module.exports = { RELEASES, newDir, release, serve };
