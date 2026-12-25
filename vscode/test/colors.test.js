const assert = require("node:assert/strict");
const { test } = require("node:test");
const { LEGEND, colorOf, colorize } = require("../src/colors.js");

test("names", () => {
  const names = {
    comment: ["comment", "line_comment", "comment_str"],
    string: ["str", "str_num", "char", "open_quote"],
    number: ["number", "float_type"],
    keyword: ["kw_if", "keyword", "lit.if", "lit._x", "lit.é"],
    type: ["type", "type_name"],
    operator: ["op", "add_op", "lit.+", "lit.1", "lit."],
  };
  for (const [color, list] of Object.entries(names)) {
    list.forEach((name) => assert.equal(colorOf(name), color, name));
  }
  ["name", "strings", "integer", "opening", "x"].forEach((name) => assert.equal(colorOf(name), undefined, name));
});

// The parts that have a color, one line each
function show(text, terms) {
  const data = colorize(text, terms);
  const lines = text.split(/\r\n|\r|\n/);
  const parts = [];
  let line = 0;
  let from = 0;
  for (let i = 0; i < data.length; i += 5) {
    from = data[i] ? data[i + 1] : from + data[i + 1];
    line += data[i];
    parts.push([line, lines[line].slice(from, from + data[i + 2]), LEGEND[data[i + 3]]]);
  }
  return parts;
}

test("nested scopes, and lines", () => {
  const text = "ab {1\r\n2 x\n\n if}\r+y";
  const at = (part) => ({ start: text.indexOf(part), end: text.indexOf(part) + part.length });
  const terms = [
    { name: "name", ...at("ab") },
    { name: "string", ...at("{1\r\n2 x\n\n if}\r+") }, // a scope that goes on over lines
    { name: "inner", ...at("1\r\n2 x\n\n if") }, // no color of its own
    { name: "num", ...at("1\r\n2") },
    { name: "name", ...at("x") },
    { name: "lit.if", ...at("if") },
    { name: "op", ...at("+") },
  ];
  assert.deepEqual(show(text, terms), [
    [0, "{", "string"],
    [0, "1", "number"],
    [1, "2", "number"],
    [1, " x", "string"],
    [3, " ", "string"],
    [3, "if", "keyword"],
    [3, "}", "string"],
    [4, "+", "operator"],
  ]);
  assert.deepEqual(show("", []), []);
});
