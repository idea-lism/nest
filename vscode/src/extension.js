// specs/vscode.md
const path = require("node:path");
const vscode = require("vscode");
const { latestRelease, installed, install, uninstall } = require("./install.js");
const { startServer } = require("./server.js");
const { activateWorkbench, closeWorkbench, grammarChecked, openWorkbench } = require("./workbench.js");

const OPEN_SETTINGS = "Open Settings";

const diagnostics = vscode.languages.createDiagnosticCollection("nest");
let dir; // of our own copies of nest
let log;
let server; // undefined while there is none
let setUpCount = 0;

// --- Documents ---

const isGrammar = (document) => document.languageId === "nest";

function didOpen(document) {
  if (isGrammar(document)) {
    server?.notify("textDocument/didOpen", {
      textDocument: {
        uri: document.uri.toString(),
        languageId: "nest",
        version: document.version,
        text: document.getText(),
      },
    });
  }
}

function didChange({ document, contentChanges }) {
  if (isGrammar(document)) {
    server?.notify("textDocument/didChange", {
      textDocument: { uri: document.uri.toString(), version: document.version },
      contentChanges: contentChanges.map(({ range, text }) => ({ range: { start: range.start, end: range.end }, text })),
    });
  }
}

function didClose(document) {
  if (isGrammar(document)) {
    server?.notify("textDocument/didClose", { textDocument: { uri: document.uri.toString() } });
    diagnostics.delete(document.uri);
  }
}

function showDiagnostics(params) {
  const document = vscode.workspace.textDocuments.find((d) => d.uri.toString() === params.uri);
  if (!document || document.version !== params.version) {
    return; // it is closed, or the next ones are on their way
  }
  diagnostics.set(
    document.uri,
    params.diagnostics.map(({ range: { start, end }, severity, source, message }) => {
      const range = new vscode.Range(start.line, start.character, end.line, end.character);
      const diagnostic = new vscode.Diagnostic(range, message, severity - 1); // LSP counts from 1
      diagnostic.source = source;
      return diagnostic;
    }),
  );
  updateWorkbench(document);
}

// Where the name at `position` leads. If there are several places, VS Code lets the user choose.
async function provideDefinition(document, { line, character }) {
  const locations = await server?.request("textDocument/definition", {
    textDocument: { uri: document.uri.toString() },
    position: { line, character },
  });
  return locations?.map(
    ({ range: { start, end } }) =>
      new vscode.Location(document.uri, new vscode.Range(start.line, start.character, end.line, end.character)),
  );
}

// --- The workbench ---

function updateWorkbench(grammar) {
  if (!server || !diagnostics.has(grammar.uri)) {
    return; // nest s will tell
  }
  const error = diagnostics.get(grammar.uri).find(({ severity }) => severity === vscode.DiagnosticSeverity.Error);
  const position = error?.range.start;
  const problem = error && `${position.line + 1}:${position.character + 1}: ${error.message}`;
  grammarChecked(grammar, problem, server.file);
}

async function openCommand() {
  const grammar = vscode.window.activeTextEditor?.document;
  if (!grammar || !isGrammar(grammar)) {
    vscode.window.showErrorMessage("Open a .nest file first: the workbench is for its grammar.");
    return;
  }
  if (!server) {
    await setUp(); // it may ask to download nest
  }
  if (server && (await openWorkbench(grammar))) {
    updateWorkbench(grammar);
  }
}

// --- The server ---

async function stop() {
  const stopping = server?.stop();
  server = undefined;
  diagnostics.clear();
  await stopping;
}

function start(file) {
  server = startServer(file, {
    onDiagnostics: showDiagnostics,
    async onExit(reason) {
      server = undefined;
      diagnostics.clear();
      if (await vscode.window.showErrorMessage(`nest s has stopped: ${reason}`, "Restart")) {
        setUp();
      }
    },
  });
  vscode.workspace.textDocuments.forEach(didOpen);
}

// --- Which nest ---

async function showError(message) {
  if (await vscode.window.showErrorMessage(message, OPEN_SETTINGS)) {
    openSettings();
  }
}

function openSettings() {
  vscode.commands.executeCommand("workbench.action.openSettings", "nest.path");
}

// Asks first. isOutdated(): another setUp() has begun.
async function offer(release, current, isOutdated) {
  const answer = current
    ? await vscode.window.showInformationMessage(`nest ${release.tag} is available. You have ${current.tag}.`, "Update")
    : await vscode.window.showInformationMessage(
        `To find errors in .nest files, this extension needs the program nest. Download nest ${release.tag} from GitHub?`,
        "Download",
        OPEN_SETTINGS,
      );
  if (answer === OPEN_SETTINGS) {
    openSettings();
  }
  if (!answer || answer === OPEN_SETTINGS || isOutdated()) {
    return;
  }
  const { file } = await install(release, dir);
  if (isOutdated()) {
    return;
  }
  await stop();
  start(file);
  if (current) {
    await uninstall(current).catch((error) => log.appendLine(error.message)); // Windows: in use by another window
  }
}

async function setUp() {
  const count = ++setUpCount;
  const isOutdated = () => count !== setUpCount;
  await stop();
  if (isOutdated()) {
    return;
  }
  const file = vscode.workspace.getConfiguration("nest").get("path");
  if (file) {
    // A relative one could be a program of the workspace.
    return path.isAbsolute(file) ? start(file) : showError(`nest.path must be an absolute path: ${file}`);
  }
  const current = await installed(dir);
  if (isOutdated()) {
    return;
  }
  if (current) {
    start(current.file);
  }
  let release;
  try {
    release = await latestRelease(`${process.platform}-${process.arch}`);
  } catch (error) {
    log.appendLine(error.message);
    return current ? undefined : showError(`No nest to find errors with: ${error.message}.`);
  }
  if (release.tag !== current?.tag && !isOutdated()) {
    await offer(release, current, isOutdated).catch((error) => showError(`nest is not installed: ${error.message}.`));
  }
}

function activate(context) {
  dir = context.globalStorageUri.fsPath;
  log = vscode.window.createOutputChannel("Nest");
  context.subscriptions.push(
    log,
    diagnostics,
    ...activateWorkbench(),
    vscode.commands.registerCommand("nest.openWorkbench", openCommand),
    vscode.languages.registerDefinitionProvider({ language: "nest" }, { provideDefinition }),
    vscode.workspace.onDidOpenTextDocument(didOpen),
    vscode.workspace.onDidChangeTextDocument(didChange),
    vscode.workspace.onDidCloseTextDocument(didClose),
    vscode.workspace.onDidChangeConfiguration((event) => event.affectsConfiguration("nest.path") && setUp()),
  );
  setUp();
}

module.exports = { activate, deactivate: () => Promise.all([stop(), closeWorkbench()]) };
