// Messages of a client in, what `nest s` answers out.
#include "../src/darray.h"
#include "../src/json.h"
#include "../src/ustr.h"
#include "rand.h"
#include "sh.h"

#define RUN(name)                                                                                                      \
  do {                                                                                                                 \
    printf("  %s ... ", #name);                                                                                        \
    fflush(stdout);                                                                                                    \
    name();                                                                                                            \
    printf("ok\n");                                                                                                    \
  } while (0)

#define DIR BUILD_DIR "/server_out"

// --- A session: messages are collected, sent at once, and the answers read in order ---

typedef struct {
  char* in;  // darray
  char* out; // ustr
  const char* next;
} Session;

static void _add_message(Session* s, const char* content, size_t size) {
  json_add(&s->in, "Content-Length: %zu\r\n\r\n%.*s", size, (int)size, content);
}

static void _add(Session* s, const char* content) { _add_message(s, content, strlen(content)); }

#define INITIALIZE "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}"
#define SHUTDOWN "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"shutdown\"}"
#define EXIT "{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}"

static Session _new_session(void) {
  Session s = {.in = darray_new(sizeof(char), 0)};
  _add(&s, INITIALIZE);
  return s;
}

// Returns the exit code. What it said on stderr is in `output`.
static int _run_input(const char* in, size_t size) {
  FILE* f = fopen(DIR "/in", "wb");
  assert(f && fwrite(in, 1, size, f) == size);
  fclose(f);
  return _sh(BUILD_DIR "/nest s < " DIR "/in 2>&1 > " DIR "/out");
}

static Json _next_message(Session* s) {
  size_t size;
  int header_size = 0;
  assert(sscanf(s->next, "Content-Length: %zu%n", &size, &header_size) == 1);
  s->next += header_size;
  assert(memcmp(s->next, "\r\n\r\n", 4) == 0);
  char* text = ustr_new(size, s->next + 4);
  Json message = json_parse(text);
  assert(message);
  s->next += 4 + size;
  ustr_del(s->out); // the previous message
  s->out = text;
  return message;
}

static void _expect_json(Json actual, const char* expected) {
  int size = actual ? (int)(json_end(actual) - actual) : 0;
  if ((size_t)size != strlen(expected) || memcmp(actual, expected, (size_t)size) != 0) {
    printf("\nexpected %s\nactual   %.*s\n", expected, size, actual);
    exit(1);
  }
}

static char* _read_answers(void) {
  FILE* f = fopen(DIR "/out", "rb");
  assert(f);
  char* text = ustr_from_file(f);
  assert(text);
  fclose(f);
  return text;
}

// Sends all, and checks the first answer. Returns all answers, to free.
static char* _run(Session* s) {
  _add(s, SHUTDOWN);
  _add(s, EXIT);
  int exit_code = _run_input(s->in, darray_size(s->in));
  if (exit_code != 0 || output[0]) {
    printf("\nexit code %d: %s\n", exit_code, output);
    exit(1);
  }
  char* answers = _read_answers();
  s->next = answers;
  Json sync = json_get(json_get(json_get(_next_message(s), "result"), "capabilities"), "textDocumentSync");
  _expect_json(sync, "{\"openClose\":true,\"change\":2}");
  return answers;
}

static void _end(Session* s, char* answers) {
  _expect_json(json_get(_next_message(s), "result"), "null"); // of `shutdown`
  assert(!*s->next);
  ustr_del(s->out);
  ustr_del(answers);
  darray_del(s->in);
}

static void _open(Session* s, const char* uri, int32_t version, const char* text, size_t size) {
  char* m = darray_new(sizeof(char), 0);
  json_add(&m,
           "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"%s\","
           "\"languageId\":\"nest\",\"version\":%d,\"text\":",
           uri, version);
  json_add_string(&m, text, size);
  json_add(&m, "}}}");
  _add_message(s, m, darray_size(m));
  darray_del(m);
}

static void _close(Session* s, const char* uri) {
  char* m = darray_new(sizeof(char), 0);
  json_add(&m,
           "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didClose\",\"params\":{\"textDocument\":{\"uri\":\"%s\"}}}",
           uri);
  _add_message(s, m, darray_size(m));
  darray_del(m);
}

// `changes` is JSON.
static void _change(Session* s, const char* uri, int32_t version, const char* changes) {
  char* m = darray_new(sizeof(char), 0);
  json_add(&m,
           "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"%s\","
           "\"version\":%d},\"contentChanges\":[%s]}}",
           uri, version, changes);
  _add_message(s, m, darray_size(m));
  darray_del(m);
}

#define RANGE(l1, c1, l2, c2)                                                                                          \
  "{\"start\":{\"line\":" #l1 ",\"character\":" #c1 "},\"end\":{\"line\":" #l2 ",\"character\":" #c2 "}}"
#define CHANGE(range, text) "{\"range\":" range ",\"text\":\"" text "\"}"
#define DIAGNOSTIC(range, severity, message)                                                                           \
  "{\"range\":" range ",\"severity\":" #severity ",\"source\":\"nest\",\"message\":\"" message "\"}"

static void _expect_diagnostics(Session* s, const char* uri, int32_t version, const char* expected) {
  Json message = _next_message(s);
  _expect_json(json_get(message, "method"), "\"textDocument/publishDiagnostics\"");
  Json params = json_get(message, "params");
  char* actual_uri = json_string(json_get(params, "uri"));
  assert(darray_size(actual_uri) == strlen(uri) && memcmp(actual_uri, uri, strlen(uri)) == 0);
  darray_del(actual_uri);
  int32_t actual_version;
  assert(json_int(json_get(params, "version"), &actual_version) && actual_version == version);
  _expect_json(json_get(params, "diagnostics"), expected);
}

// The diagnostics of a text on its own
static void _expect(const char* text, const char* expected) {
  Session s = _new_session();
  _open(&s, "u", 7, text, strlen(text));
  char* answers = _run(&s);
  _expect_diagnostics(&s, "u", 7, expected);
  _end(&s, answers);
}

// --- Tests ---

#define GRAMMAR(token, rule) "[[vpa]]\nmain = {\n  " token "\n  EOF .end\n}\n[[ll]]\nmain = " rule "\n"

static void test_diagnostics(void) {
  _expect(GRAMMAR("/a/ @a", "@a"), "[]");
  // 3 errors in 3 lines, one of them only the first check finds
  _expect("[[vpa]]\nmain = {\n  /a/ @a ^\n  /b/ @b ^\n  EOF .end\n}\n[[ll]]\nmain = @a @b >\n",
          "[" DIAGNOSTIC(RANGE(2, 9, 2, 9), 1, "unexpected '^'") "," DIAGNOSTIC(
              RANGE(3, 9, 3, 10), 1,
              "token error") "," DIAGNOSTIC(RANGE(7, 13, 7, 14), 1,
                                            "[ll]: syntax error at \\\">\\\" (ll opened at 7:1)") "]");
  // post_process, where the generated parser finds nothing
  _expect(GRAMMAR("/a/ @a", "@a x"), "[" DIAGNOSTIC(RANGE(6, 10, 6, 10), 1, "undefined rule x") "]");
  _expect("[[vpa]]\nmain = {\n  /a/ &t @a\n  EOF .end\n}\nt = {\n  /a/ &t\n  /b/ .end\n}\n[[ll]]\nmain = @a\n",
          "[" DIAGNOSTIC(RANGE(5, 0, 5, 0), 2,
                         "the trial of scope t can start itself again, nested ones may take exponential time") "]");
}

static void test_positions(void) {
  // UTF-16 code units
  _expect(GRAMMAR("'😀é' @a ^", "@a"), "[" DIAGNOSTIC(RANGE(2, 11, 2, 11), 1, "unexpected '^'") "]");
  _expect("[[vpa]]\r\nmain = {\r\n  /a/ @a ^\r\n  EOF .end\r\n}\r\n[[ll]]\r\nmain = @a\r\n",
          "[" DIAGNOSTIC(RANGE(2, 9, 2, 9), 1, "unexpected '^'") "]");
  // a lone \r ends a line for the client
  _expect("# a\r# b\n[[vpa]]\nmain = {\n  /a/ @a ^\n  EOF .end\n}\n[[ll]]\nmain = @a\n",
          "[" DIAGNOSTIC(RANGE(4, 9, 4, 9), 1, "unexpected '^'") "]");
}

static void test_changes(void) {
  Session s = _new_session();
  const char* text = GRAMMAR("'a😀b' @a", "@a");
  _open(&s, "file:///%C3%A9.nest", 1, text, strlen(text));
  _open(&s, "other", 1, "", 0);
  // the opening quote is outside of the edit: ' ends the string, \" does not
  _change(&s, "file:///%C3%A9.nest", 2, CHANGE(RANGE(2, 6, 2, 6), "\\\""));
  _change(&s, "file:///%C3%A9.nest", 3, CHANGE(RANGE(2, 6, 2, 9), "' ^"));
  _change(&s, "file:///%C3%A9.nest", 4, CHANGE(RANGE(2, 6, 2, 9), "b'"));
  // several in one message, each one in the text that the previous one made
  _change(
      &s, "file:///%C3%A9.nest", 5,
      CHANGE(RANGE(0, 0, 0, 0), "# 😀\\r\\n") "," CHANGE(RANGE(0, 4, 1, 0), "") "," CHANGE(RANGE(0, 4, 0, 4), "\\n^"));
  // behind the end of a line, and of the text. A whole text.
  _change(&s, "file:///%C3%A9.nest", 6, CHANGE(RANGE(1, 0, 1, 1), "") "," CHANGE(RANGE(7, 99, 99, 0), " ^"));
  _change(&s, "file:///%C3%A9.nest", 7, "{\"text\":\"\"}");
  _change(&s, "file:///%C3%A9.nest", 8, "");
  _close(&s, "file:///%C3%A9.nest");
  _change(&s, "other", 2, "");
  _open(&s, "file:///%C3%A9.nest", 1, text, strlen(text)); // again
  char* answers = _run(&s);
  const char* uri = "file:///%C3%A9.nest";
#define MISSING_VPA "[" DIAGNOSTIC(RANGE(0, 0, 0, 0), 1, "expected a [[vpa]] line") "]"
  _expect_diagnostics(&s, uri, 1, "[]");
  _expect_diagnostics(&s, "other", 1, MISSING_VPA);
  _expect_diagnostics(&s, uri, 2, "[]");
  _expect_diagnostics(&s, uri, 3, "[" DIAGNOSTIC(RANGE(2, 8, 2, 8), 1, "unexpected '^'") "]");
  _expect_diagnostics(&s, uri, 4, "[]");
  _expect_diagnostics(&s, uri, 5, "[" DIAGNOSTIC(RANGE(1, 0, 1, 0), 1, "unexpected '^'") "]");
  _expect_diagnostics(&s, uri, 6, "[" DIAGNOSTIC(RANGE(7, 10, 7, 10), 1, "unexpected '^'") "]");
  _expect_diagnostics(&s, uri, 7, MISSING_VPA);
  _expect_diagnostics(&s, uri, 8, MISSING_VPA);
  Json params = json_get(_next_message(&s), "params");
  _expect_json(json_get(params, "diagnostics"), "[]"); // closed
  assert(!json_get(params, "version"));
  _expect_diagnostics(&s, "other", 2, MISSING_VPA);
  _expect_diagnostics(&s, uri, 1, "[]");
  _end(&s, answers);
}

// Behind the end of a line that ends with a lone \r, and of the last line, which has no line break
static void test_line_ends(void) {
  Session s = _new_session();
  _open(&s, "u", 1, "a\rb", 3);
  _change(&s, "u", 2,
          CHANGE(RANGE(0, 0, 0, 99), "#") "," CHANGE(
              RANGE(1, 0, 1, 99), "#\\n[[vpa]]\\nmain = {\\n  /a/ @a ^\\n  EOF .end\\n}\\n[[ll]]\\nmain = @a\\n"));
  char* answers = _run(&s);
  _expect_json(json_get(json_get(_next_message(&s), "params"), "version"), "1");
  _expect_diagnostics(&s, "u", 2, "[" DIAGNOSTIC(RANGE(4, 9, 4, 9), 1, "unexpected '^'") "]");
  _end(&s, answers);
}

// --- Definitions ---

static void _ask_definition(Session* s, const char* uri, const char* position) {
  char* m = darray_new(sizeof(char), 0);
  json_add(&m,
           "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":"
           "\"%s\"},\"position\":%s}}",
           uri, position);
  _add_message(s, m, darray_size(m));
  darray_del(m);
}

typedef struct {
  const char* name;    // in the text, with what is around it. ^ stands in front of the clicked character
  const char* targets; // "line:first-last", from 0, joined by spaces
} Click;

static void _add_targets(char** out, Json locations) {
  for (Json l = json_first(locations); l; l = json_next(l)) {
    Json range = json_get(l, "range");
    int32_t line, first, end_line, last;
    assert(json_int(json_get(json_get(range, "start"), "line"), &line));
    assert(json_int(json_get(json_get(range, "start"), "character"), &first));
    assert(json_int(json_get(json_get(range, "end"), "line"), &end_line) && end_line == line);
    assert(json_int(json_get(json_get(range, "end"), "character"), &last));
    json_add(out, "%s%d:%d-%d", darray_size(*out) ? " " : "", line, first, last);
  }
}

// `text` is ASCII, with \n.
static void _expect_definitions(const char* text, const Click* clicks, size_t size) {
  Session s = _new_session();
  _open(&s, "u", 1, text, strlen(text));
  for (size_t i = 0; i < size; i++) {
    const char* mark = strchr(clicks[i].name, '^');
    char name[64];
    snprintf(name, sizeof(name), "%.*s%s", (int)(mark - clicks[i].name), clicks[i].name, mark + 1);
    const char* found = strstr(text, name);
    assert(found && !strstr(found + 1, name));
    const char* at = found + (mark - clicks[i].name);
    int32_t line = 0;
    const char* line_start = text;
    for (const char* c = text; c < at; c++) {
      if (*c == '\n') {
        line++;
        line_start = c + 1;
      }
    }
    char position[64];
    snprintf(position, sizeof(position), "{\"line\":%d,\"character\":%d}", line, (int)(at - line_start));
    _ask_definition(&s, "u", position);
  }
  char* answers = _run(&s);
  _next_message(&s); // diagnostics
  for (size_t i = 0; i < size; i++) {
    char* actual = darray_new(sizeof(char), 0);
    _add_targets(&actual, json_get(_next_message(&s), "result"));
    darray_push(actual, '\0');
    if (strcmp(actual, clicks[i].targets) != 0) {
      printf("\n%s\nexpected %s\nactual   %s\n", clicks[i].name, clicks[i].targets, actual);
      exit(1);
    }
    darray_del(actual);
  }
  _end(&s, answers);
}

#define EXPECT_DEFINITIONS(text, ...)                                                                                  \
  _expect_definitions(text, (Click[]){__VA_ARGS__}, sizeof((Click[]){__VA_ARGS__}) / sizeof(Click))

static void test_definitions(void) {
  EXPECT_DEFINITIONS(
      "[[vpa]]\n"                       // 0
      "%ignore @sp # @a\n"              // 1
      "%define ID /[a-z]+/\n"           // 2
      "%effect .h = @a | .end\n"        // 3
      "%example 'x' .h = @a\n"          // 4
      "main = {\n"                      // 5
      "  /\\{ID}1/ @a\n"                // 6
      "  ID @only\n"                    // 7
      "  *mod\n"                        // 8
      "  sub &other .user\n"            // 9
      "  /x/ .h\n"                      // 10
      "  EOF .end\n"                    // 11
      "}\n"                             // 12
      "*mod = @{\n"                     // 13
      "  \"\\\"+\"\n"                   // 14
      "}\n"                             // 15
      "sub = \"(\" .begin {\n"          // 16
      "  / / @sp\n"                     // 17
      "  /z/ @a .end\n"                 // 18
      "}\n"                             // 19
      "other = { /o/ @sp }\n"           // 20
      "[[ll]]\n"                        // 21
      "main = @a rule* [ @only : sub\n" // 22
      "  '\"\\{2b}' ]\n"                // 23
      "sub = rule+<@only>\n"            // 24
      "rule = sub @a? @none\n",         // 25
      // tokens: where the lexer emits them, not %ignore and %example
      {"= ^@a rule", "3:13-15 6:11-13 18:6-8"}, {"[ @onl^y", "7:5-10"}, {"<@only^>", "7:5-10"},
      {"1/ ^@a", "3:13-15 18:6-8"}, {"%ignore @^sp", "17:6-9 20:14-17"}, {"'x' .h = ^@a", "3:13-15 6:11-13 18:6-8"},
      {"^@none", ""}, {"# @^a", ""}, {"'\"^\\{2b}'", "14:2-7"}, {"\"^\\\"+\"", ""},
      // rules, and the other part of a scope
      {"@a ^rule*", "25:0-4"}, {"= ^sub @a?", "24:0-3"}, {"^sub = \"", "24:0-3"}, {"^sub = rule", "16:0-3"},
      {"rul^e = sub", ""}, {"^other = ", ""}, {": s^ub", ""}, {"^main = {", "22:0-4"}, {"^main = @a", "5:0-4"},
      // names of the lexer
      {"/^\\{ID}1", "2:8-10"}, {"\\{I^D}1", "2:8-10"}, {"  ^ID @only", "2:8-10"}, {"define ^ID", ""},
      {"  ^*mod\n", "13:0-4"}, {"^*mod =", ""}, {"  s^ub &", "16:0-3"}, {"&^other", "20:0-5"}, {"/x/ .^h", "3:8-10"},
      {"'x' .^h", "3:8-10"}, {".us^er", ""}, {"EOF .^end", ""}, {"^EOF", ""});
  // errors in each section
  EXPECT_DEFINITIONS(
      "[[vpa]]\nmain = {\n  /a/ @a ^^\n  s @b @\n  EOF .end\n}\ns = '(' .begin {\n  /b/ @b )\n}\n[[ll]]\n"
      "main = > @a\ns = @b s s2 = \n",
      {"> ^@a", "2:6-8"}, {"= ^@b s", "3:4-6 7:6-8"}, {"  ^s @b", "6:0-1"}, {"@b ^s", "11:0-1"}, {"^s = '", "11:0-1"});
  EXPECT_DEFINITIONS("[[vpa]]\nmain = {\n  'a^' @a", {"@^a", ""}); // not closed
}

// --- Random changes: the same diagnostics and definitions as opening the final text ---

typedef struct {
  int32_t* cps; // darray
} Text;

static void _splice(Text* t, size_t start, size_t end, const int32_t* cps, size_t size) {
  size_t old_size = darray_size(t->cps);
  int32_t* new_cps = darray_new(sizeof(int32_t), old_size - (end - start) + size);
  memcpy(new_cps, t->cps, start * sizeof(int32_t));
  memcpy(new_cps + start, cps, size * sizeof(int32_t));
  memcpy(new_cps + start + size, t->cps + end, (old_size - end) * sizeof(int32_t));
  darray_del(t->cps);
  t->cps = new_cps;
}

static char* _encode(const int32_t* cps, size_t size) {
  char* bytes = darray_new(sizeof(char), size * 4);
  size_t bytesize = 0;
  for (size_t i = 0; i < size; i++) {
    bytesize += (size_t)ustr_encode_utf8(bytes + bytesize, cps[i]);
  }
  return darray_grow(bytes, bytesize);
}

static int32_t* _decode(const char* s) {
  char* text = ustr_new(strlen(s), s);
  int32_t* cps = darray_new(sizeof(int32_t), (size_t)ustr_size(text));
  UstrIter it;
  ustr_iter_init(&it, text, 0);
  for (size_t i = 0; i < darray_size(cps); i++) {
    cps[i] = ustr_iter_next(&it);
  }
  ustr_del(text);
  return cps;
}

static bool _is_inside_crlf(const Text* t, size_t at) {
  return at > 0 && at < darray_size(t->cps) && t->cps[at - 1] == '\r' && t->cps[at] == '\n';
}

static void _add_position(char** out, const Text* t, size_t at) {
  int32_t line = 0;
  size_t line_start = 0;
  for (size_t i = 1; i <= at; i++) {
    if (t->cps[i - 1] == '\n' || (t->cps[i - 1] == '\r' && !_is_inside_crlf(t, i))) {
      line++;
      line_start = i;
    }
  }
  int32_t character = 0;
  for (size_t i = line_start; i < at; i++) {
    character += t->cps[i] > 0xffff ? 2 : 1;
  }
  json_add(out, "{\"line\":%d,\"character\":%d}", line, character);
}

// A client has no position between \r and \n.
static size_t _random_place(uint32_t* seed, const Text* t, size_t from, uint32_t distance) {
  size_t rest = darray_size(t->cps) - from;
  size_t at = from + _rand(seed, rest < distance ? (uint32_t)rest + 1 : distance);
  return at - _is_inside_crlf(t, at);
}

static void _random_change(uint32_t* seed, Text* t, char** changes) {
  static const char* pieces[] = {
      "'",  "\"", "\\", "/",        "\n",        "\r\n", "\r",     "{",          "}",      "[",
      "]",  "😀", "é",  "a",        " ",         "^",    "#",      "|",          "=",      "*",
      "@a", ",",  ":",  "[[ll]]\n", "[[vpa]]\n", " @b",  " 'x'\n", "main = {\n", ".begin", "",
  };
  size_t start = _random_place(seed, t, 0, UINT32_MAX);
  size_t end = _rand(seed, 2) ? start : _random_place(seed, t, start, 12);
  end = end < start ? start : end;
  int32_t* piece = _decode(pieces[_rand(seed, sizeof(pieces) / sizeof(pieces[0]))]);
  json_add(changes, "%s{\"range\":{\"start\":", darray_size(*changes) ? "," : "");
  _add_position(changes, t, start);
  json_add(changes, ",\"end\":");
  _add_position(changes, t, end);
  json_add(changes, "},\"text\":");
  char* bytes = _encode(piece, darray_size(piece));
  json_add_string(changes, bytes, darray_size(bytes));
  json_add(changes, "}");
  _splice(t, start, end, piece, darray_size(piece));
  darray_del(bytes);
  darray_del(piece);
}

// `size` messages. After each `period`, the first text comes back as a whole.
// `found_size`: how many names had a definition
static void _expect_same_as_opened(uint32_t seed, const char* first, int32_t size, int32_t period,
                                   int32_t* found_size) {
  Session s = _new_session();
  Text t = {_decode(first)};
  _open(&s, "edited", 0, first, strlen(first));
  for (int32_t i = 1; i <= size; i++) {
    char* changes = darray_new(sizeof(char), 0);
    if (i % period == 0) {
      darray_del(t.cps);
      t.cps = _decode(first);
      json_add(&changes, "{\"text\":");
      json_add_string(&changes, first, strlen(first));
      json_add(&changes, "}");
    }
    for (uint32_t j = _rand(&seed, 3) + 1; j; j--) {
      _random_change(&seed, &t, &changes);
    }
    json_add(&changes, "%c", 0);
    _change(&s, "edited", i, changes);
    char* position = darray_new(sizeof(char), 0);
    _add_position(&position, &t, _random_place(&seed, &t, 0, UINT32_MAX));
    json_add(&position, "%c", 0);
    _ask_definition(&s, "edited", position);
    darray_del(changes);
    char* text = _encode(t.cps, darray_size(t.cps));
    _open(&s, "opened", i, text, darray_size(text));
    _ask_definition(&s, "opened", position);
    darray_del(position);
    _close(&s, "opened");
    darray_del(text);
  }
  char* answers = _run(&s);
  _next_message(&s);
  for (int32_t i = 1; i <= size; i++) {
    Json actual = json_get(json_get(_next_message(&s), "params"), "diagnostics");
    size_t actual_size = (size_t)(json_end(actual) - actual);
    char* diagnostics = darray_new(sizeof(char), actual_size + 1);
    memcpy(diagnostics, actual, actual_size);
    char* targets = darray_new(sizeof(char), 0);
    _add_targets(&targets, json_get(_next_message(&s), "result"));
    _expect_diagnostics(&s, "opened", i, diagnostics);
    darray_del(diagnostics);
    char* expected = darray_new(sizeof(char), 0);
    _add_targets(&expected, json_get(_next_message(&s), "result"));
    size_t expected_size = darray_size(expected);
    assert(darray_size(targets) == expected_size && memcmp(targets, expected, expected_size) == 0);
    *found_size += expected_size > 0;
    darray_del(targets);
    darray_del(expected);
    _next_message(&s); // closed
  }
  darray_del(t.cps);
  _end(&s, answers);
}

static void test_random_changes(void) {
  const char* small = "# 😀 é\r\n[[vpa]]\n%define ID /[a-z]\\w*/\nmain = {\r\n  'a\"😀\\'' @a # \"\n  \"b'\" @b\r\n"
                      "  /[^a-z\\/]+(x|\\{ID})/ @c\r  s\n  EOF .end\n}\ns = \"(\" .begin {\n  '!' @a\n  ')' .end\n}\n"
                      "[[ll]]\nmain = [\n  @a : one\n  @b '=' ?\n  s\n]*\ns = @a+<@c>\n";
  int32_t found_size = 0;
  for (uint32_t seed = 1; seed <= 20; seed++) {
    _expect_same_as_opened(seed, small, 60, 7, &found_size);
  }
  _expect_same_as_opened(99, small, 400, 1000, &found_size); // the tree is replaced many times
  FILE* f = fopen("specs/bootstrap.nest", "rb");
  assert(f);
  char* large = ustr_from_file(f);
  fclose(f);
  _expect_same_as_opened(5, large, 60, 4, &found_size);
  assert(found_size > 100);
  ustr_del(large);
}

// --- Protocol ---

static void test_requests(void) {
  Session s = {.in = darray_new(sizeof(char), 0)};
  _add(&s, "{\"jsonrpc\":\"2.0\",\"id\":\"a\\\"b\",\"method\":\"x\"}");
  _add(&s, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\"}"); // dropped
  _add(&s, INITIALIZE);
  _add(&s, INITIALIZE);
  _add(&s, "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}");
  json_add(&s.in, "content-type: x\r\nCONTENT-LENGTH:  %zu\r\n\r\n%s", strlen("{\"id\":3,\"method\":\"x/y\"}"),
           "{\"id\":3,\"method\":\"x/y\"}");
  _add(&s, SHUTDOWN);
  _add(&s, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\"}"); // dropped
  _add(&s, SHUTDOWN);
  _add(&s, EXIT);
  assert(_run_input(s.in, darray_size(s.in)) == 0 && !output[0]);
  char* answers = _read_answers();
  s.next = answers;
  Json m = _next_message(&s);
  _expect_json(json_get(m, "id"), "\"a\\\"b\"");
  _expect_json(json_get(json_get(m, "error"), "code"), "-32002");
  assert(json_get(_next_message(&s), "result"));
  _expect_json(json_get(json_get(_next_message(&s), "error"), "code"), "-32600");
  m = _next_message(&s);
  _expect_json(json_get(m, "id"), "3");
  _expect_json(json_get(json_get(m, "error"), "code"), "-32601");
  _expect_json(json_get(_next_message(&s), "result"), "null");
  _expect_json(json_get(json_get(_next_message(&s), "error"), "code"), "-32600");
  assert(!*s.next);
  ustr_del(s.out);
  ustr_del(answers);
  darray_del(s.in);
}

static void _expect_malformed(const char* in, size_t size, const char* message) {
  int exit_code = _run_input(in, size);
  if (exit_code != 1 || !strstr(output, message)) {
    printf("\n%.*s\nexpected %s\nactual (%d) %s\n", (int)size, in, message, exit_code, output);
    exit(1);
  }
}

static void test_malformed(void) {
#define EXPECT_MALFORMED(in, message) _expect_malformed(in, sizeof(in) - 1, message)
  EXPECT_MALFORMED("", "end of input");
  EXPECT_MALFORMED("\r\n", "Content-Length");
  EXPECT_MALFORMED("Content-Length: 5\n\n[1,2]", "malformed header");
  EXPECT_MALFORMED("Content-Length: x\r\n\r\n", "malformed header");
  EXPECT_MALFORMED("Content-Length: 5 x\r\n\r\n[1,2]", "malformed header");
  EXPECT_MALFORMED("Content-Length: -1\r\n\r\n", "Content-Length");
  EXPECT_MALFORMED("Content-Length: 99999999999\r\n\r\n", "Content-Length");
  EXPECT_MALFORMED("Content-Length: 2000000000\r\n\r\n{}", "end of input");
  EXPECT_MALFORMED("Content-Length: 1\r\n\r\n\xff", "invalid UTF-8");
  EXPECT_MALFORMED("Content-Length: 1\r\n\r\n{", "malformed JSON");
  EXPECT_MALFORMED("Content-Length: 5\r\n\r\n[1,2]", "no method");

#define PARAMS(method, params) "{\"method\":\"textDocument/" method "\",\"params\":" params "}"
#define DOCUMENT "\"textDocument\":{\"uri\":\"u\",\"version\":1,\"text\":\"\"}"
#define CHANGES(changes) PARAMS("didChange", "{" DOCUMENT ",\"contentChanges\":[" changes "]}")
  const char* cases[][2] = {
      {"{\"method\":\"textDocument/didOpen\"}", "no uri"},
      {PARAMS("didOpen", "{\"textDocument\":{\"uri\":\"v\",\"version\":\"1\",\"text\":\"\"}}"), "no version"},
      {PARAMS("didOpen", "{\"textDocument\":{\"uri\":\"v\",\"version\":1}}"), "no text"},
      {PARAMS("didOpen", "{" DOCUMENT "}"), "already open"},
      {PARAMS("didClose", "{\"textDocument\":{\"uri\":\"v\"}}"), "not open"},
      {"{\"id\":3,\"method\":\"textDocument/definition\",\"params\":{" DOCUMENT "}}", "malformed position"},
      {CHANGES("{}"), "no text"},
      {CHANGES("{\"range\":null,\"text\":\"\"}"), "malformed position"},
      {CHANGES("{\"range\":{\"start\":{\"line\":0}},\"text\":\"\"}"), "malformed position"},
      {CHANGES(CHANGE(RANGE(-1, 0, 0, 0), "")), "malformed position"},
      {CHANGES(CHANGE(RANGE(0, -1, 0, 0), "")), "malformed position"},
      {CHANGES("{\"text\":\"ab\"}," CHANGE(RANGE(0, 2, 0, 1), "")), "ends before its start"},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    Session s = _new_session();
    _open(&s, "u", 0, "", 0);
    _add(&s, cases[i][0]);
    _expect_malformed(s.in, darray_size(s.in), cases[i][1]);
    darray_del(s.in);
  }

  Session s = _new_session();
  _add(&s, EXIT); // without shutdown
  assert(_run_input(s.in, darray_size(s.in)) == 1);
  darray_del(s.in);
  assert(_sh(BUILD_DIR "/nest s < " DIR "/in >&-") == 1 && strstr(output, "stdout is closed"));
}

int main(void) {
  printf("test_server:\n");
  _expect_ok("rm -rf " DIR " && mkdir -p " DIR);
  RUN(test_diagnostics);
  RUN(test_positions);
  RUN(test_changes);
  RUN(test_line_ends);
  RUN(test_definitions);
  RUN(test_random_changes);
  RUN(test_requests);
  RUN(test_malformed);
  printf("all ok\n");
  return 0;
}
