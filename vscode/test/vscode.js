// Test helper: a small stand-in for VS Code, and the extension in it
const assert = require("node:assert/strict");
const { EventEmitter } = require("node:events");
const fs = require("node:fs");
const Module = require("node:module");
const path = require("node:path");
const { beforeEach, afterEach } = require("node:test");
const { newDir, serve } = require("./releases.js");

const NEST = path.resolve(process.env.NEST ?? path.join(__dirname, "../../build/debug/nest"));

const events = new EventEmitter();
const on = (name) => (listener) => events.on(name, listener);

// What a test sets and reads
const state = {
  dir: undefined, // for copies of nest
  documents: [], // open ones
  shown: new Map(), // diagnostics by uri
  settings: {},
  answers: {}, // to messages, by a word in them
  picked: undefined, // in the quick pick
  chosenFile: undefined, // in the open dialog
  activeDocument: undefined,
  status: undefined, // text of the status bar, undefined while it is hidden
  provider: undefined, // of semantic tokens
  definitionProvider: undefined,
};

class Position {
  constructor(line, character) {
    Object.assign(this, { line, character });
  }
}

class Range {
  constructor(...args) {
    const [start, end] = args.length === 2 ? args : [new Position(args[0], args[1]), new Position(args[2], args[3])];
    Object.assign(this, { start, end });
  }
  get numbers() {
    return [this.start.line, this.start.character, this.end.line, this.end.character];
  }
}

class Location {
  constructor(uri, range) {
    Object.assign(this, { uri, range });
  }
}

class Diagnostic {
  constructor(range, message, severity) {
    Object.assign(this, { range, message, severity });
  }
}

function showMessage(message, ...buttons) {
  const answer = Object.entries(state.answers).find(([word]) => message.includes(word))?.[1];
  assert.ok(!answer || buttons.includes(answer));
  setImmediate(() => events.emit("message", message));
  return Promise.resolve(answer);
}

const statusBarItem = {
  show() {
    state.status = this.text;
    events.emit("status", this.text);
  },
  hide() {
    state.status = undefined;
  },
};

const vscode = {
  Position,
  Range,
  Location,
  Diagnostic,
  DiagnosticSeverity: { Error: 0, Warning: 1 },
  StatusBarAlignment: { Left: 1 },
  ViewColumn: { Beside: -2 },
  EventEmitter: class {
    #emitter = new EventEmitter();
    event = (listener) => this.#emitter.on("event", listener);
    fire = () => this.#emitter.emit("event");
  },
  SemanticTokens: class {
    constructor(data) {
      this.data = data;
    }
  },
  SemanticTokensLegend: class {
    constructor(types) {
      this.types = types;
    }
  },
  languages: {
    createDiagnosticCollection(name) {
      const own = new Map();
      return {
        set(uri, diagnostics) {
          own.set(uri.toString(), diagnostics);
          state.shown.set(uri.toString(), diagnostics);
          events.emit(name === "nest" ? "diagnostics" : "text diagnostics", diagnostics);
        },
        has: (uri) => own.has(uri.toString()),
        get: (uri) => own.get(uri.toString()),
        delete(uri) {
          own.delete(uri.toString());
          state.shown.delete(uri.toString());
        },
        clear() {
          own.forEach((_, uri) => state.shown.delete(uri));
          own.clear();
        },
      };
    },
    // Like VS Code: the document is closed, and opened again
    async setTextDocumentLanguage(document, languageId) {
      events.emit("close", document);
      document.languageId = languageId;
      events.emit("open", document);
      return document;
    },
    registerDefinitionProvider: (selector, provider) => (state.definitionProvider = provider),
    registerDocumentSemanticTokensProvider(selector, provider, legend) {
      state.provider = { ...provider, selector, legend };
      provider.onDidChangeSemanticTokens(() => events.emit("colors"));
    },
  },
  window: {
    get activeTextEditor() {
      return state.activeDocument && { document: state.activeDocument };
    },
    createOutputChannel: () => ({ appendLine: (line) => events.emit("log", line) }),
    createStatusBarItem: () => ({ ...statusBarItem }),
    showErrorMessage: showMessage,
    showInformationMessage: showMessage,
    showQuickPick: async () => state.picked,
    showOpenDialog: async () => state.chosenFile && [state.chosenFile],
    showTextDocument: async (document, options) => events.emit("shown", document, options),
  },
  workspace: {
    get textDocuments() {
      return state.documents;
    },
    async openTextDocument(options) {
      const document = options.path
        ? newDocument("the file", "plaintext", options.path)
        : newDocument(options.content, "plaintext", "untitled:1");
      state.documents.push(document);
      return document;
    },
    getConfiguration: () => ({ get: () => state.settings.path }),
    onDidOpenTextDocument: on("open"),
    onDidChangeTextDocument: on("change"),
    onDidCloseTextDocument: on("close"),
    onDidChangeConfiguration: on("configuration"),
  },
  commands: {
    executeCommand: (...command) => events.emit("command", command),
    registerCommand: (name, run) => (state.commands[name] = run),
  },
};

const load = Module._load;
Module._load = (name, ...rest) => (name === "vscode" ? vscode : load(name, ...rest));

function newDocument(text, languageId = "nest", uri = "file:///a%20b.nest") {
  return {
    uri: { path: uri, toString: () => uri },
    languageId,
    version: 1,
    text,
    getText() {
      return this.text;
    },
    positionAt(offset) {
      const lines = this.text.slice(0, offset).split("\n");
      return new Position(lines.length - 1, lines.at(-1).length);
    },
  };
}

// Replaces the first `old` in the text, as an edit of the user.
function edit(document, old, text) {
  const at = document.text.indexOf(old);
  assert.ok(at >= 0);
  const range = new Range(document.positionAt(at), document.positionAt(at + old.length));
  document.text = document.text.replace(old, () => text);
  document.version++;
  events.emit("change", { document, contentChanges: [{ range, rangeOffset: at, text }] });
}

let extension;

function activate() {
  extension = require("../src/extension.js");
  extension.activate({ globalStorageUri: { fsPath: state.dir }, subscriptions: [] });
}

beforeEach(() => {
  Object.assign(state, {
    dir: newDir(),
    documents: [],
    shown: new Map(),
    settings: { path: "" },
    answers: {},
    commands: {},
    picked: undefined,
    chosenFile: undefined,
    activeDocument: undefined,
    status: undefined,
  });
  serve({});
  for (const name of ["extension.js", "workbench.js"]) {
    delete require.cache[path.join(__dirname, "../src", name)];
  }
});

afterEach(async () => {
  await extension.deactivate();
  events.removeAllListeners();
  fs.rmSync(state.dir, { recursive: true });
});

module.exports = { NEST, activate, edit, events, newDocument, state };
