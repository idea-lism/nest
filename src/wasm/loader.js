// GRAMMAR, RUNTIME and GENERATED stand above, by src/wasm_gen.c. See specs/wasm.md.

const { tokens: TOKENS, scopes: SCOPES, rules: RULES } = GRAMMAR;
const MAIN = RULES.findIndex(({ name }) => name === "main");
const TERMS = [null, ...TOKENS, ...SCOPES]; // names by id
const IGNORED = new Set(GRAMMAR.ignored.map((name) => TOKENS.indexOf(name) + 1));
const ERROR_KINDS = ["rejected", "skipped", "unclosed"]; // TreeErrorKind of src/tree.h

// --- Texts: the runtime counts codepoints, JS counts UTF-16 units ---

class Source {
  constructor(text) {
    this.text = text.toWellFormed(); // half a surrogate pair is no codepoint
    this.pairs = Array.from(this.text.matchAll(/[\ud800-\udbff]/g), ({ index }) => index);
  }

  // How many surrogate pairs begin before a position, in units or in codepoints
  #pairsBefore(position, isCodepoint) {
    let low = 0;
    let high = this.pairs.length;
    while (low < high) {
      const mid = (low + high) >> 1;
      if (this.pairs[mid] - (isCodepoint ? mid : 0) < position) {
        low = mid + 1;
      } else {
        high = mid;
      }
    }
    return low;
  }

  toUnits(codepoints) {
    return codepoints + this.#pairsBefore(codepoints, true);
  }

  toCodepoints(units) {
    return units - this.#pairsBefore(units, false);
  }
}

// What differs, in units: { start, oldEnd, newEnd }. The ends split no surrogate pair, and toCodepoints() rounds down.
function difference(old, text) {
  const isLow = (unit) => unit >= 0xdc00 && unit < 0xe000;
  let start = 0;
  const size = Math.min(old.length, text.length);
  while (start < size && old.charCodeAt(start) === text.charCodeAt(start)) {
    start++;
  }
  let rest = 0;
  while (
    rest < size - start &&
    old.charCodeAt(old.length - 1 - rest) === text.charCodeAt(text.length - 1 - rest)
  ) {
    rest++;
  }
  rest -= rest > 0 && isLow(old.charCodeAt(old.length - rest));
  return { start, oldEnd: old.length - rest, newEnd: text.length - rest };
}

// --- The tree, see specs/tree.md ---

// Kinds of what is read, besides the index of a rule
const TOKEN = -1;
const LIST = -2;

// Numbers at at.at, which moves on

function readVarint(bytes, at) {
  let value = 0;
  for (let shift = 0; ; shift += 7) {
    const byte = bytes[at.at++];
    value |= (byte & 127) << shift;
    if (byte < 128) {
      return value;
    }
  }
}

function readBackwardVarint(bytes, at) {
  let value = 0;
  for (let shift = 0; ; shift += 7) {
    const byte = bytes[--at.at];
    value |= (byte & 127) << shift;
    if (byte < 128) {
      return value;
    }
  }
}

function readBytes(bytes, at, size) {
  let value = 0;
  for (let i = 0; i < size; i++) {
    value |= bytes[at.at++] << (8 * i);
  }
  return value >>> 0;
}

// The child at { at, pos }, which moves on to the next one. Its own children are from at to limit.
function take(bytes, cursor, kind) {
  const start = (cursor.pos + readVarint(bytes, cursor)) | 0; // the gap can be negative
  const child = { kind, start, end: 0, at: 0, limit: 0, failed: false };
  if (kind === TOKEN) {
    child.end = start + readVarint(bytes, cursor);
  } else {
    const number = readBytes(bytes, cursor, 4);
    if (kind !== LIST && RULES[kind].isScope) {
      child.at = number; // it is somewhere else
      const length = readVarint(bytes, child);
      child.end = start + (length >>> 1);
      child.failed = (length & 1) === 1;
    } else {
      child.at = cursor.at;
      cursor.at += number;
      const end = { at: cursor.at };
      child.end = start + readBackwardVarint(bytes, end);
      child.limit = end.at;
    }
  }
  cursor.pos = child.end;
  return child;
}

// Fills in the fields and tags of a rule. A field is a child of take(), or a list with { kind, otherKind, isOther }.
function readUnits(bytes, units, choices, cursor, parts) {
  for (const unit of units) {
    if (unit.branches) {
      const branch = unit.branches[(choices >>> unit.bit) & ((1 << unit.bitsize) - 1)];
      if (branch.tag) {
        parts.tags[branch.tag] = true;
      }
      readUnits(bytes, branch.units, choices, cursor, parts);
      continue;
    }
    if (unit.bit !== undefined && !((choices >>> unit.bit) & 1)) {
      continue;
    }
    const { child, elements, separators } = unit;
    const value = take(bytes, cursor, elements ? LIST : child.rule);
    const { field } = elements ?? child;
    if (field) {
      parts.fields[field] = elements
        ? { ...value, kind: elements.rule, otherKind: separators?.rule, isOther: false }
        : value;
    }
    if (separators?.field) {
      parts.fields[separators.field] = { ...value, kind: separators.rule, otherKind: elements.rule, isOther: true };
    }
  }
}

function readParts(bytes, content) {
  const { units, tags, choiceBytesize } = RULES[content.kind];
  const parts = { fields: Object.create(null), tags: Object.create(null) };
  tags.forEach((tag) => (parts.tags[tag] = false));
  if (!content.failed) {
    const cursor = { at: content.at, pos: content.start };
    const choices = readBytes(bytes, cursor, choiceBytesize);
    readUnits(bytes, units, choices, cursor, parts);
  }
  return parts;
}

// Names of fields can be anything but begin with $, so all else has $ or #.
class Node {
  #tree; // { bytes, source }
  #content; // from take()
  #parts; // from readParts(), at the first use of a field

  constructor(tree, content) {
    this.#tree = tree;
    this.#content = content;
  }

  get $start() {
    return this.#tree.source.toUnits(this.#content.start);
  }

  get $end() {
    return this.#tree.source.toUnits(this.#content.end);
  }

  get $text() {
    return this.#tree.source.text.slice(this.$start, this.$end);
  }

  get $failed() {
    return this.#content.failed;
  }

  static #partsOf(node) {
    return (node.#parts ??= readParts(node.#tree.bytes, node.#content));
  }

  static tags(node) {
    return { ...Node.#partsOf(node).tags };
  }

  static field(node, name) {
    const child = Node.#partsOf(node).fields[name];
    return child ? newNode(node.#tree, child) : null;
  }

  static list(node, name) {
    return new List(node.#tree, Node.#partsOf(node).fields[name]);
  }
}

class List {
  #tree;
  #content;

  constructor(tree, content) {
    this.#tree = tree;
    this.#content = content;
  }

  *[Symbol.iterator]() {
    const tree = this.#tree;
    const content = this.#content;
    if (!content) {
      return;
    }
    if (!("otherKind" in content)) {
      yield newNode(tree, content); // the name is not repeated in this branch
      return;
    }
    const { kind, otherKind, isOther, limit } = content;
    const cursor = { at: content.at, pos: content.start };
    for (let isSkipped = isOther; cursor.at !== limit; isSkipped = otherKind !== undefined && !isSkipped) {
      const child = take(tree.bytes, cursor, isSkipped ? otherKind : kind);
      if (!isSkipped) {
        yield newNode(tree, child);
      }
    }
  }
}

const CLASSES = RULES.map(({ fields, tags }) => {
  const RuleNode = class extends Node {};
  const define = (name, get) => Object.defineProperty(RuleNode.prototype, name, { get, configurable: true });
  for (const { name, isList } of fields) {
    define(name, isList ? function () { return Node.list(this, name); } : function () { return Node.field(this, name); });
  }
  if (tags.length) {
    define("$is", function () { return Node.tags(this); });
  }
  return RuleNode;
});

const newNode = (tree, content) => new (CLASSES[content.kind] ?? Node)(tree, content);

// --- Hooks ---

export const exampleHooks = Object.fromEntries(
  GRAMMAR.hooks
    .filter(({ lacksExample }) => !lacksExample)
    .map(({ name, examples }) => {
      const results = new Map(examples);
      return [name, (start, end, text) => results.get(text) ?? 0];
    }),
);

function checkOptions(hooks, save, load) {
  for (const { name } of GRAMMAR.hooks) {
    if (typeof hooks[name] !== "function" || hooks[name] === Object.prototype[name]) {
      throw new TypeError(`hook .${name} is missing. exampleHooks has it only if there is an %example`);
    }
  }
  if (!save !== !load) {
    throw new TypeError("save and load need each other");
  }
}

// --- Wasm ---

const compile = (base64) => WebAssembly.compile(Uint8Array.from(atob(base64), (c) => c.charCodeAt(0)));

let modules; // a promise of both

// Returns the exports of the runtime.
async function connect(callbacks) {
  modules ??= Promise.all([compile(RUNTIME), compile(GENERATED)]);
  const [runtimeModule, generatedModule] = await modules;
  let generated;
  // The memory belongs to the runtime, so that one comes first, and gets the generated functions later.
  const env = { ...callbacks };
  for (const { name } of WebAssembly.Module.exports(generatedModule)) {
    env[name] = (a, b, c) => generated[name](a, b, c);
  }
  const runtime = await WebAssembly.instantiate(runtimeModule, { env });
  generated = (await WebAssembly.instantiate(generatedModule, { env: runtime.exports })).exports;
  return runtime.exports;
}

function readString(memory, address) {
  const bytes = new Uint8Array(memory.buffer, Number(address));
  return new TextDecoder().decode(bytes.subarray(0, bytes.indexOf(0)));
}

// --- The parser ---

// Of a token or scope: > 0, or of a rule: < 0. null if it is 0.
const symbolName = (symbol) => (symbol < 0 ? RULES[-symbol - 1].name : TERMS[symbol]);

// As in the grammar, but control characters as in `nest p`
function showSymbol(symbol) {
  const name = symbolName(symbol).replace(/[\0-\x1f\x7f]/g, (c) => `\\x${c.charCodeAt(0).toString(16).padStart(2, "0")}`);
  if (symbol < 0 || symbol > TOKENS.length) {
    return name;
  }
  return name.startsWith("lit.") ? `"${name.slice(4)}"` : `@${name}`;
}

function errorMessage(kind, scope, term, rule, expected) {
  if (kind === "skipped") {
    return "token error";
  }
  if (kind === "unclosed") {
    return `unclosed ${scope}`;
  }
  const place = rule ? `${scope} > ${rule}` : scope;
  const problem = term ? `syntax error at ${showSymbol(term)}` : "ends too early";
  return `[${place}]: ${problem}${expected ? `, expected ${showSymbol(expected)}` : ""}`;
}

export async function open({ hooks = {}, save, load } = {}) {
  checkOptions(hooks, save, load);
  let source; // of the text that is being parsed
  let failure; // { cause }, once there was one
  let bytes; // of the tree. undefined after they may have moved

  // Hooks may read older versions.
  function call(hook) {
    bytes = undefined;
    return hook();
  }
  const runtime = await connect({
    hook(hookId, start, end) {
      const { name } = GRAMMAR.hooks[hookId - GRAMMAR.firstHookId];
      const from = source.toUnits(start);
      const to = source.toUnits(end);
      return call(() => hooks[name](from, to, source.text.slice(from, to)));
    },
    save: () => (save ? call(() => save()) : 0),
    load: (data, state) => load && call(() => load(state)),
    fatal(message) {
      throw new Error(readString(runtime.memory, message).trim());
    },
  });
  const { memory } = runtime;
  const treeAt = Number(runtime.init(TOKENS.length, TERMS.indexOf("main", TOKENS.length + 1), RULES.length));
  IGNORED.forEach((id) => runtime.ignore(id));

  function treeBytes() {
    bytes ??= new Uint8Array(memory.buffer, Number(new BigUint64Array(memory.buffer, treeAt, 1)[0]));
    return bytes;
  }

  function readErrors(at, size) {
    const errors = [];
    const numbers = new Int32Array(memory.buffer, at, size * 8); // TreeError of src/tree.h
    for (let i = 0; i < numbers.length; i += 8) {
      const [kindId, scopeId, scopeStart, term, ruleId, expected, start, end] = numbers.subarray(i, i + 8);
      const kind = ERROR_KINDS[kindId];
      const scope = TERMS[scopeId];
      const rule = symbolName(-ruleId);
      errors.push({
        kind,
        scope,
        scopeStart: source.toUnits(scopeStart),
        term: symbolName(term),
        rule,
        expected: symbolName(expected),
        start: source.toUnits(start),
        end: source.toUnits(end),
        message: errorMessage(kind, scope, term, rule, expected),
      });
    }
    return errors;
  }

  function readTerms(at, size) {
    const terms = [];
    const numbers = new Int32Array(memory.buffer, at, size * 3);
    for (let i = 0; i < numbers.length; i += 3) {
      const id = numbers[i];
      terms.push({
        name: TERMS[id],
        isScope: id > TOKENS.length,
        isIgnored: IGNORED.has(id),
        start: source.toUnits(numbers[i + 1]),
        end: source.toUnits(numbers[i + 2]),
      });
    }
    return terms;
  }

  // Returns { version, errors, terms }. parse: a function of the runtime
  function run(newSource, parse, ...args) {
    if (source) {
      throw new Error("a hook can't use its own parser");
    }
    if (failure) {
      throw new Error("the parser is dead since an earlier error", failure);
    }
    const utf8 = new TextEncoder().encode(newSource.text);
    const at = runtime.malloc(BigInt(utf8.length));
    bytes = undefined;
    if (!at) {
      throw new RangeError("the text is too large");
    }
    new Uint8Array(memory.buffer).set(utf8, Number(at));
    source = newSource;
    try {
      const result = Number(parse(at, BigInt(utf8.length), ...args));
      const [version, errorsAt, errorSize, termsAt, termSize] = Array.from(
        new BigInt64Array(memory.buffer, result, 5),
        Number,
      );
      return { version, errors: readErrors(errorsAt, errorSize), terms: readTerms(termsAt, termSize) };
    } catch (cause) {
      failure = { cause };
      throw cause;
    } finally {
      source = undefined;
      bytes = undefined;
      if (!failure) {
        runtime.free(at);
      }
    }
  }

  const known = new WeakMap(); // { at, source } by version

  function newVersion(newSource, { version: at, errors }) {
    const tree = {
      source: newSource,
      get bytes() {
        return treeBytes();
      },
    };
    const version = {
      text: newSource.text,
      errors,
      get root() {
        return newNode(tree, take(tree.bytes, { at, pos: 0 }, MAIN));
      },
    };
    known.set(version, { at, source: newSource });
    return version;
  }

  return {
    parse(text) {
      const newSource = new Source(text);
      return newVersion(newSource, run(newSource, runtime.parse));
    },
    edit(version, text) {
      const old = known.get(version);
      if (!old) {
        throw new TypeError("not a version of this parser");
      }
      const newSource = new Source(text);
      const { start, oldEnd, newEnd } = difference(old.source.text, newSource.text);
      const from = old.source.toCodepoints(start);
      const insertedSize = newSource.toCodepoints(newEnd) - from;
      return newVersion(
        newSource,
        run(newSource, runtime.edit, old.at, from, old.source.toCodepoints(oldEnd), insertedSize),
      );
    },
    tokens(text) {
      const { terms, errors } = run(new Source(text), runtime.tokens);
      return { terms, errors };
    },
  };
}
