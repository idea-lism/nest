// The workbench of specs/vscode.md: a grammar, and a text in the colors of its terms
const path = require("node:path");
const vscode = require("vscode");
const { LEGEND } = require("./colors.js");
const { compile, startParser } = require("./compile.js");

const LANGUAGE = "nest-text";
const TIME_LIMIT = 2000; // ms for one text

const diagnostics = vscode.languages.createDiagnosticCollection(LANGUAGE);
const colorsChanged = new vscode.EventEmitter();
const status = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left);

// undefined, or { grammar, text, language, parser, compiling, grammarProblem, textProblem }
// language: of the text before. parser: the last good one. compiling: an AbortController
let bench;

const isSame = (a, b) => a.uri.toString() === b.uri.toString();

function showStatus() {
  const { grammar, parser, compiling, grammarProblem, textProblem } = bench;
  const name = path.basename(grammar.uri.path);
  if (grammarProblem) {
    status.text = `$(warning) ${parser ? "Old parser" : "No parser yet"}, ${name}:${grammarProblem}`;
  } else if (textProblem) {
    status.text = `$(warning) ${name}: ${textProblem}`;
  } else {
    status.text = `${compiling ? "$(sync~spin)" : "$(check)"} ${name}`;
  }
  status.show();
}

// --- The grammar ---

// `nest s` has checked the current text of a grammar. error: the first one, undefined if it is valid
async function grammarChecked(grammar, error, nest) {
  if (!bench || !isSame(bench.grammar, grammar)) {
    return;
  }
  const current = bench;
  current.compiling?.abort();
  current.compiling = undefined;
  current.grammarProblem = error;
  if (error) {
    showStatus();
    return;
  }
  const compiling = new AbortController();
  current.compiling = compiling;
  showStatus();
  let parser;
  let problem;
  try {
    parser = startParser(await compile(nest, grammar.getText(), compiling.signal), TIME_LIMIT);
    await parser.parse(""); // does it load, with its %example lines as hooks
  } catch (e) {
    problem = ` ${e.message}`;
  }
  if (compiling.signal.aborted || problem) {
    parser?.stop();
  }
  if (compiling.signal.aborted) {
    return; // by a newer change, or the workbench is closed
  }
  current.compiling = undefined;
  current.grammarProblem = problem;
  if (!problem) {
    current.parser?.stop();
    current.parser = parser;
    current.textProblem = undefined;
    colorsChanged.fire();
  }
  showStatus();
}

// --- The text ---

async function provideDocumentSemanticTokens(document) {
  const current = bench;
  if (!current?.parser || !isSame(current.text, document)) {
    return;
  }
  const { parser } = current;
  const { version } = document;
  let result;
  let problem;
  try {
    result = await parser.parse(document.getText());
  } catch (error) {
    problem = error.message;
  }
  // Otherwise VS Code asks again soon, and moves the colors until then.
  if (bench === current && current.parser === parser && document.version === version) {
    current.textProblem = problem;
    showStatus();
    diagnostics.set(
      document.uri,
      (result?.errors ?? []).map(({ start, end, message }) => {
        const range = new vscode.Range(document.positionAt(start), document.positionAt(end));
        return new vscode.Diagnostic(range, message, vscode.DiagnosticSeverity.Error);
      }),
    );
  }
  return result && new vscode.SemanticTokens(result.tokens);
}

// --- Open and close ---

async function chooseText() {
  const FILE = "Open a File...";
  const answer = await vscode.window.showQuickPick([FILE, "New Text"], { placeHolder: "A text to try the grammar on" });
  if (answer !== FILE) {
    return answer && vscode.workspace.openTextDocument({ content: "" });
  }
  const uris = await vscode.window.showOpenDialog({ openLabel: "Open in Workbench" });
  return uris && vscode.workspace.openTextDocument(uris[0]);
}

// Returns if it is open.
async function openWorkbench(grammar) {
  const chosen = await chooseText();
  if (!chosen) {
    return false;
  }
  if (isSame(chosen, grammar)) {
    vscode.window.showErrorMessage("The text can't be the grammar itself.");
    return false;
  }
  await closeWorkbench();
  const language = chosen.languageId;
  const text = await vscode.languages.setTextDocumentLanguage(chosen, LANGUAGE);
  bench = { grammar, text, language };
  showStatus();
  await vscode.window.showTextDocument(text, { viewColumn: vscode.ViewColumn.Beside });
  return true;
}

async function closeWorkbench(isTextClosed = false) {
  const closed = bench;
  if (!closed) {
    return;
  }
  bench = undefined;
  closed.compiling?.abort();
  closed.parser?.stop();
  status.hide();
  diagnostics.clear();
  if (!isTextClosed) {
    await vscode.languages.setTextDocumentLanguage(closed.text, closed.language);
  }
}

// If the user changes its language, a document is closed too.
function didClose(document) {
  if (bench && isSame(document, bench.text)) {
    closeWorkbench(true);
  } else if (bench && isSame(document, bench.grammar)) {
    closeWorkbench();
  }
}

function activateWorkbench() {
  return [
    diagnostics,
    colorsChanged,
    status,
    vscode.workspace.onDidCloseTextDocument(didClose),
    vscode.languages.registerDocumentSemanticTokensProvider(
      { language: LANGUAGE },
      { onDidChangeSemanticTokens: colorsChanged.event, provideDocumentSemanticTokens },
      new vscode.SemanticTokensLegend(LEGEND),
    ),
  ];
}

module.exports = { activateWorkbench, openWorkbench, closeWorkbench, grammarChecked };
