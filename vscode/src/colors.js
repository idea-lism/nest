// The colors of a text, see specs/vscode.md

const LEGEND = ["comment", "string", "number", "keyword", "type", "operator"]; // types of semantic tokens

// The first row with a word of the name wins.
const ROWS = [
  ["comment", ["comment"]],
  ["string", ["str", "string", "char", "quote"]],
  ["number", ["num", "number", "int", "float", "digit"]],
  ["keyword", ["kw", "keyword"]],
  ["type", ["type"]],
  ["operator", ["op", "operator"]],
];

const LITERAL = "lit."; // in front of the text of a literal

function colorOf(name) {
  if (name.startsWith(LITERAL)) {
    return /^[\p{L}_]/u.test(name.slice(LITERAL.length)) ? "keyword" : "operator";
  }
  const words = name.split("_");
  return ROWS.find(([, row]) => row.some((word) => words.includes(word)))?.[0];
}

// Semantic tokens as VS Code encodes them: 5 numbers each, positions relative to the previous token. None goes over
// the end of a line. `terms`: from a parser, a scope before what is inside
function colorize(text, terms) {
  const colors = new Uint8Array(text.length); // index in LEGEND + 1, 0 = none
  for (const { name, start, end } of terms) {
    const color = colorOf(name);
    if (color) {
      colors.fill(LEGEND.indexOf(color) + 1, start, end);
    }
  }
  const data = [];
  let lines = 0; // since the last token
  let from = 0; // of the last token, or of the line
  for (let at = 0; at < text.length; ) {
    const start = at;
    const c = text[at++];
    if (c === "\n" || c === "\r") {
      at += c === "\r" && text[at] === "\n";
      lines++;
      from = at;
    } else if (colors[start]) {
      while (at < text.length && colors[at] === colors[start] && text[at] !== "\n" && text[at] !== "\r") {
        at++;
      }
      data.push(lines, start - from, at - start, colors[start] - 1, 0);
      lines = 0;
      from = start;
    }
  }
  return new Uint32Array(data);
}

module.exports = { LEGEND, colorOf, colorize };
