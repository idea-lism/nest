// Test helper: releases of nest as GitHub shows them, by replacing fetch()
const { createHash } = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const { gzipSync } = require("node:zlib");

const PLATFORMS = { "macos-arm64": "nest", "linux-x86_64": "nest", "windows-x86_64": "nest.exe" };

function tarEntry(name, content) {
  const header = Buffer.alloc(512);
  header.write(name, 0);
  header.write("0000755\0", 100);
  header.write(`${content.length.toString(8).padStart(11, "0")}\0`, 124);
  return Buffer.concat([header, content, Buffer.alloc((512 - (content.length % 512)) % 512)]);
}

// Returns { url: bytes }. `program`: a Buffer
function release(tag, program) {
  const files = {};
  const assets = [];
  for (const [platform, name] of Object.entries(PLATFORMS)) {
    const folder = `nest-${tag}-${platform}`;
    const bytes = gzipSync(
      Buffer.concat([
        tarEntry(`${folder}/`, Buffer.alloc(0)),
        tarEntry(`${folder}/README.md`, Buffer.from("nest")),
        tarEntry(`${folder}/${name}`, program),
        Buffer.alloc(1024),
      ]),
    );
    files[`https://github.com/idea-lism/nest/releases/download/${tag}/${folder}.tar.gz`] = bytes;
    const digest = `sha256:${createHash("sha256").update(bytes).digest("hex")}`;
    assets.push({ name: `${folder}.tar.gz`, digest });
  }
  files["https://api.github.com/repos/idea-lism/nest/releases/latest"] = JSON.stringify({ tag_name: tag, assets });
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
    return url in files ? new Response(files[url]) : new Response("not found", { status: 404 });
  };
  return urls;
}

module.exports = { newDir, release, serve };
