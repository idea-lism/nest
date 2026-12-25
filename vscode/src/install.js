// specs/vscode.md: the extension's own copy of nest, from its releases on GitHub
const { createHash } = require("node:crypto");
const fs = require("node:fs/promises");
const path = require("node:path");
const { gunzipSync } = require("node:zlib");

const REPOSITORY = "idea-lism/nest";

// By process.platform and process.arch
const PACKAGES = {
  "darwin-arm64": { name: "macos-arm64", program: "nest" },
  "linux-x64": { name: "linux-x86_64", program: "nest" },
  "win32-x64": { name: "windows-x86_64", program: "nest.exe" },
};

async function download(url) {
  let response;
  let bytes;
  try {
    response = await fetch(url);
    bytes = Buffer.from(await response.arrayBuffer());
  } catch (error) {
    throw new Error(`can't download ${url}: ${error.cause?.message ?? error.message}`);
  }
  if (!response.ok) {
    throw new Error(`can't download ${url}: status ${response.status}`);
  }
  return bytes;
}

// The newest release, as install() needs it
async function latestRelease(platform) {
  const { name, program } = PACKAGES[platform] ?? {};
  if (!name) {
    throw new Error(`there is no package of nest for ${platform}. Build it, and set nest.path`);
  }
  const release = JSON.parse(await download(`https://api.github.com/repos/${REPOSITORY}/releases/latest`));
  const tag = release.tag_name;
  if (!/^v\d+\.\d+\.\d+$/.test(tag)) {
    throw new Error(`unexpected name of a release: ${tag}`);
  }
  const folder = `nest-${tag}-${name}`;
  const digest = release.assets.find((asset) => asset.name === `${folder}.tar.gz`)?.digest;
  if (!/^sha256:[0-9a-f]{64}$/.test(digest)) {
    throw new Error(`GitHub has no package ${folder} with a SHA-256`);
  }
  return {
    tag,
    digest,
    url: `https://github.com/${REPOSITORY}/releases/download/${tag}/${folder}.tar.gz`,
    entry: `${folder}/${program}`,
  };
}

// The content of a file in a tar archive
function untar(archive, name) {
  for (let at = 0; archive[at]; ) {
    const field = (start, end) => archive.toString("latin1", at + start, at + end).replace(/\0.*$/s, "");
    const size = parseInt(field(124, 136), 8);
    const content = at + 512;
    if (field(0, 100) === name) {
      return archive.subarray(content, content + size);
    }
    at = content + Math.ceil(size / 512) * 512;
  }
  throw new Error(`there is no ${name} in the package`);
}

// { tag, file } of the copy in use, undefined if there is none
async function installed(dir) {
  try {
    return JSON.parse(await fs.readFile(path.join(dir, "current.json"), "utf8"));
  } catch (error) {
    if (error.code !== "ENOENT") {
      throw error;
    }
  }
}

// Returns the new { tag, file }. The old copy stays, and is in use until the last step.
async function install(release, dir) {
  const bytes = await download(release.url);
  const digest = `sha256:${createHash("sha256").update(bytes).digest("hex")}`;
  if (digest !== release.digest) {
    throw new Error(`wrong SHA-256 of ${release.url}: ${digest} instead of ${release.digest}`);
  }
  const program = untar(gunzipSync(bytes), release.entry);
  await fs.mkdir(dir, { recursive: true });
  const folder = await fs.mkdtemp(path.join(dir, `${release.tag}-`));
  try {
    const current = { tag: release.tag, file: path.join(folder, path.basename(release.entry)) };
    await fs.writeFile(current.file, program, { mode: 0o755 });
    await fs.writeFile(path.join(folder, "current.json"), JSON.stringify(current));
    await fs.rename(path.join(folder, "current.json"), path.join(dir, "current.json"));
    return current;
  } catch (error) {
    await fs.rm(folder, { recursive: true });
    throw error;
  }
}

function uninstall({ file }) {
  return fs.rm(path.dirname(file), { recursive: true, force: true });
}

module.exports = { latestRelease, installed, install, uninstall };
