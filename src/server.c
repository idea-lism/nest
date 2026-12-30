#include "server.h"
#include "darray.h"
#include "definition.h"
#include "jit.h"
#include "json.h"
#include "post_process.h"
#include "print.h"
#include "ustr.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A tree of this many times its first size is replaced.
#define MAX_TREE_GROWTH 8

// Error codes of LSP
#define SERVER_NOT_INITIALIZED (-32002)
#define INVALID_REQUEST (-32600)
#define METHOD_NOT_FOUND (-32601)

// Results of .str_check_end
#define PLAIN_CHAR 1
#define END 2

typedef struct {
  char* uri;  // darray, no NUL at the end
  char* text; // ustr
  int32_t version;
  Tree* tree;
  uint32_t tree_version;
  uint32_t first_tree_size;
} Document;

typedef struct {
  ParseState grammar; // of .nest files
  Jit parser;
  int32_t set_quote_id;
  int32_t str_check_end_id;
  Document* documents;
  bool is_initialized;
  bool is_shut_down;
  bool has_exited;
} Server;

[[noreturn]] static void _die(const char* message) {
  fprintf(stderr, "nest s: %s\n", message);
  exit(1);
}

// --- Hooks of bootstrap.nest ---

typedef struct {
  const Server* server;
  const char* text;
  int32_t quote; // that opened the string
} HookState;

static uint32_t _hook(void* data, int32_t hook_id, Span span) {
  HookState* state = data;
  if (hook_id == state->server->set_quote_id) {
    state->quote = ustr_cp_at(state->text, span.start);
  } else if (hook_id == state->server->str_check_end_id) {
    return ustr_cp_at(state->text, span.start) == state->quote ? END : PLAIN_CHAR;
  }
  return 0;
}

static int32_t _save(void* data) { return ((HookState*)data)->quote; }

static void _load(void* data, int32_t quote) { ((HookState*)data)->quote = quote; }

// --- Text and tree of a document ---

static void _parse(Server* s, Document* d, const LexEdit* edit) {
  HookState state = {.server = s, .text = d->text};
  LexUser user = {&state, _save, _load};
  d->tree_version = lex_run(&s->parser.lex, &s->parser.ll, d->tree, d->text, edit, user);
}

static void _parse_all(Server* s, Document* d) {
  tree_del(d->tree);
  d->tree = tree_new();
  _parse(s, d, NULL);
  d->first_tree_size = d->tree->bytes.size;
}

// A position of LSP: UTF-16 code units, and a lone \r also ends a line.
typedef struct {
  UstrIter it;
  int32_t line;
  int32_t character;
} Position;

static Position _start(const char* text) {
  Position p = {0};
  ustr_iter_init(&p.it, text, 0);
  return p;
}

static bool _is_eof(const Position* p) { return p->it.byte_index == p->it.bytesize; }

static void _next(Position* p) {
  int32_t cp = ustr_iter_next(&p->it);
  if (cp == '\n' || (cp == '\r' && p->it.s[p->it.byte_index] != '\n')) {
    p->line++;
    p->character = 0;
  } else {
    p->character += cp > 0xffff ? 2 : 1;
  }
}

static void _move_to(Position* p, int32_t cp_index) {
  while (p->it.cp_index < cp_index && !_is_eof(p)) {
    _next(p);
  }
}

static bool _is_at_line_end(const Position* p) {
  char c = p->it.s[p->it.byte_index];
  return _is_eof(p) || c == '\r' || c == '\n';
}

// Behind the end of a line is its end, behind the last line the end of the text.
static UstrIter _read_position(const char* text, Json position) {
  int32_t line;
  int32_t character;
  if (!json_int(json_get(position, "line"), &line) || !json_int(json_get(position, "character"), &character) ||
      line < 0 || character < 0) {
    _die("malformed position");
  }
  Position p = _start(text);
  while (p.line < line && !_is_eof(&p)) {
    _next(&p);
  }
  while (p.line == line && p.character < character && !_is_at_line_end(&p)) {
    _next(&p);
  }
  return p.it;
}

static char* _read_text(Json text, size_t* size) {
  char* bytes = json_string(text);
  if (!bytes) {
    _die("no text");
  }
  *size = darray_size(bytes);
  return bytes;
}

static void _set_text(Document* d, const char* bytes, size_t size) {
  ustr_del(d->text);
  d->text = ustr_new(size, bytes);
  if (!d->text) {
    _die("too large, at most 2 GiB are allowed");
  }
}

static void _replace_all(Server* s, Document* d, Json text) {
  size_t size;
  char* bytes = _read_text(text, &size);
  _set_text(d, bytes, size);
  darray_del(bytes);
  _parse_all(s, d);
}

static void _replace(Server* s, Document* d, Json range, Json text) {
  UstrIter start = _read_position(d->text, json_get(range, "start"));
  UstrIter end = _read_position(d->text, json_get(range, "end"));
  if (start.byte_index > end.byte_index) {
    _die("a range ends before its start");
  }
  size_t inserted_size;
  char* inserted = _read_text(text, &inserted_size);
  size_t head_size = (size_t)start.byte_index;
  size_t tail_size = (size_t)(end.bytesize - end.byte_index);
  int32_t old_size = ustr_size(d->text);

  char* bytes = darray_new(sizeof(char), head_size + inserted_size + tail_size);
  memcpy(bytes, d->text, head_size);
  memcpy(bytes + head_size, inserted, inserted_size);
  memcpy(bytes + head_size + inserted_size, d->text + end.byte_index, tail_size);
  _set_text(d, bytes, darray_size(bytes));
  darray_del(bytes);
  darray_del(inserted);

  LexEdit edit = {
      .version = d->tree_version,
      .replaced = {start.cp_index, end.cp_index},
      .inserted_size = ustr_size(d->text) - old_size + end.cp_index - start.cp_index,
  };
  _parse(s, d, &edit);
  if (d->tree->bytes.size / MAX_TREE_GROWTH >= d->first_tree_size) {
    _parse_all(s, d);
  }
}

// --- Messages to the client ---

static void _send(char* message) {
  printf("Content-Length: %zu\r\n\r\n", darray_size(message));
  fwrite(message, 1, darray_size(message), stdout);
  if (fflush(stdout) != 0) {
    _die("stdout is closed");
  }
  darray_del(message);
}

static char* _new_message(void) {
  char* out = darray_new(sizeof(char), 0);
  json_add(&out, "{\"jsonrpc\":\"2.0\",");
  return out;
}

// `result` is JSON.
static void _respond(Json id, const char* result) {
  char* out = _new_message();
  json_add(&out, "\"id\":%.*s,\"result\":%s}", (int)(json_end(id) - id), id, result);
  _send(out);
}

static void _respond_error(Json id, int32_t code, const char* message) {
  char* out = _new_message();
  json_add(&out, "\"id\":%.*s,\"error\":{\"code\":%d,\"message\":\"%s\"}}", (int)(json_end(id) - id), id, code,
           message);
  _send(out);
}

typedef enum { SEVERITY_ERROR = 1, SEVERITY_WARNING = 2 } Severity; // of LSP

static void _add_range(char** out, Position start, Position end) {
  json_add(out, "\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}",
           start.line, start.character, end.line, end.character);
}

static void _add_diagnostic(char** out, Position start, Position end, Severity severity, const char* message) {
  bool is_first = (*out)[darray_size(*out) - 1] == '[';
  size_t message_size = strlen(message);
  ustr_find_error(message_size, message, &message_size); // a long one may be cut inside a character
  json_add(out, is_first ? "{" : ",{");
  _add_range(out, start, end);
  json_add(out, ",\"severity\":%d,\"source\":\"nest\",\"message\":", severity);
  json_add_string(out, message, message_size);
  json_add(out, "}");
}

// Lines and columns of parse.c start from 1, count codepoints, and only \n ends a line.
static Position _source_position(const char* text, int32_t line, int32_t col) {
  Position p = _start(text);
  while (line > 1 && !_is_eof(&p)) {
    line -= text[p.it.byte_index] == '\n';
    _next(&p);
  }
  _move_to(&p, p.it.cp_index + col - 1);
  return p;
}

static void _add_warnings(char** out, Document* d, ParseState* ps) {
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaScope* scope = &ps->vpa.scopes[i];
    if (pp_is_recursive_trial(ps, scope)) {
      Position p = _source_position(d->text, scope->source_line, scope->source_col);
      char message[512];
      snprintf(message, sizeof(message), PP_RECURSIVE_TRIAL, scope->name);
      _add_diagnostic(out, p, p, SEVERITY_WARNING, message);
    }
  }
}

// The error of parse.c or post_process, and what the generated parser finds in other lines.
static void _add_errors(char** out, Server* s, Document* d, const char* error) {
  int64_t line;
  int64_t col;
  json_read_number(json_read_number(error, &line) + 1, &col); // line:col
  Position first = _source_position(d->text, (int32_t)line, (int32_t)col);
  _add_diagnostic(out, first, first, SEVERITY_ERROR, strstr(error, ": ") + 2);

  TreeErrors errors = tree_errors(d->tree, d->tree_version);
  Position start = _start(d->text);
  for (size_t i = 0; i < darray_size(errors); i++) {
    if (errors[i].span.start < start.it.cp_index) {
      start = _start(d->text);
    }
    _move_to(&start, errors[i].span.start);
    if (start.line != first.line) {
      Position end = start;
      _move_to(&end, errors[i].span.end);
      char* message = error_message(&s->grammar, errors[i], d->text);
      darray_push(message, '\0');
      _add_diagnostic(out, start, end, SEVERITY_ERROR, message);
      darray_del(message);
    }
  }
  darray_del(errors);
}

static char* _new_diagnostics(const Document* d) {
  char* out = _new_message();
  json_add(&out, "\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
  json_add_string(&out, d->uri, darray_size(d->uri));
  return out;
}

static void _publish(Server* s, Document* d) {
  char* out = _new_diagnostics(d);
  json_add(&out, ",\"version\":%d,\"diagnostics\":[", d->version);
  ParseState ps;
  if (parse_nest(&ps, d->text) && post_process(&ps)) {
    _add_warnings(&out, d, &ps);
  } else {
    _add_errors(&out, s, d, ps.error);
  }
  parse_state_free(&ps);
  json_add(&out, "]}}");
  _send(out);
}

// --- Messages from the client ---

static Document* _find_document(Server* s, char* uri) {
  for (size_t i = 0; i < darray_size(s->documents); i++) {
    Document* d = &s->documents[i];
    if (darray_size(d->uri) == darray_size(uri) && memcmp(d->uri, uri, darray_size(d->uri)) == 0) {
      return d;
    }
  }
  return NULL;
}

static char* _read_uri(Json text_document) {
  char* uri = json_string(json_get(text_document, "uri"));
  if (!uri) {
    _die("no uri");
  }
  return uri;
}

static Document* _read_document(Server* s, Json text_document) {
  char* uri = _read_uri(text_document);
  Document* d = _find_document(s, uri);
  darray_del(uri);
  if (!d) {
    _die("the document is not open");
  }
  return d;
}

static int32_t _read_version(Json text_document) {
  int32_t version;
  if (!json_int(json_get(text_document, "version"), &version)) {
    _die("no version");
  }
  return version;
}

static void _did_open(Server* s, Json params) {
  Json text_document = json_get(params, "textDocument");
  Document d = {.uri = _read_uri(text_document), .version = _read_version(text_document)};
  if (_find_document(s, d.uri)) {
    _die("the document is already open");
  }
  _replace_all(s, &d, json_get(text_document, "text"));
  darray_push(s->documents, d);
  _publish(s, &d);
}

static void _did_change(Server* s, Json params) {
  Json text_document = json_get(params, "textDocument");
  Document* d = _read_document(s, text_document);
  d->version = _read_version(text_document);
  for (Json change = json_first(json_get(params, "contentChanges")); change; change = json_next(change)) {
    Json range = json_get(change, "range");
    Json text = json_get(change, "text");
    if (range) {
      _replace(s, d, range, text);
    } else {
      _replace_all(s, d, text);
    }
  }
  _publish(s, d);
}

static void _free_document(Document* d) {
  darray_del(d->uri);
  ustr_del(d->text);
  tree_del(d->tree);
}

static void _did_close(Server* s, Json params) {
  Document* d = _read_document(s, json_get(params, "textDocument"));
  char* out = _new_diagnostics(d);
  json_add(&out, ",\"diagnostics\":[]}}");
  _send(out);
  _free_document(d);
  size_t last = darray_size(s->documents) - 1;
  *d = s->documents[last];
  s->documents = darray_grow(s->documents, last);
}

static void _find_definition(Server* s, Json id, Json params) {
  Document* d = _read_document(s, json_get(params, "textDocument"));
  int32_t at = _read_position(d->text, json_get(params, "position")).cp_index;
  Spans spans = definition_find(&s->grammar, d->tree, d->tree_version, d->text, at);
  char* locations = darray_new(sizeof(char), 0);
  json_add(&locations, "[");
  Position start = _start(d->text);
  for (size_t i = 0; i < darray_size(spans); i++) {
    _move_to(&start, spans[i].start);
    Position end = start;
    _move_to(&end, spans[i].end);
    json_add(&locations, i ? ",{\"uri\":" : "{\"uri\":");
    json_add_string(&locations, d->uri, darray_size(d->uri));
    json_add(&locations, ",");
    _add_range(&locations, start, end);
    json_add(&locations, "}");
  }
  json_add(&locations, "]");
  darray_push(locations, '\0');
  _respond(id, locations);
  darray_del(locations);
  darray_del(spans);
}

static bool _is(char* method, const char* name) {
  return darray_size(method) == strlen(name) && memcmp(method, name, strlen(name)) == 0;
}

static void _handle_request(Server* s, char* method, Json id, Json params) {
  if (s->is_shut_down) {
    _respond_error(id, INVALID_REQUEST, "the server is shut down");
  } else if (_is(method, "initialize")) {
    if (s->is_initialized) {
      _respond_error(id, INVALID_REQUEST, "the server is already initialized");
      return;
    }
    s->is_initialized = true;
    _respond(id, "{\"capabilities\":{\"positionEncoding\":\"utf-16\","
                 "\"textDocumentSync\":{\"openClose\":true,\"change\":2},\"definitionProvider\":true},"
                 "\"serverInfo\":{\"name\":\"nest\"}}");
  } else if (!s->is_initialized) {
    _respond_error(id, SERVER_NOT_INITIALIZED, "the server is not initialized");
  } else if (_is(method, "shutdown")) {
    s->is_shut_down = true;
    _respond(id, "null");
  } else if (_is(method, "textDocument/definition")) {
    _find_definition(s, id, params);
  } else {
    _respond_error(id, METHOD_NOT_FOUND, "method not found");
  }
}

static void _handle_notification(Server* s, char* method, Json params) {
  if (_is(method, "exit")) {
    s->has_exited = true;
  } else if (!s->is_initialized || s->is_shut_down) {
    return; // LSP wants them dropped
  } else if (_is(method, "textDocument/didOpen")) {
    _did_open(s, params);
  } else if (_is(method, "textDocument/didChange")) {
    _did_change(s, params);
  } else if (_is(method, "textDocument/didClose")) {
    _did_close(s, params);
  }
}

static void _handle(Server* s, const char* text) {
  Json message = json_parse(text);
  if (!message) {
    _die("malformed JSON");
  }
  char* method = json_string(json_get(message, "method"));
  if (!method) {
    _die("no method");
  }
  Json id = json_get(message, "id");
  Json params = json_get(message, "params");
  if (id) {
    _handle_request(s, method, id, params);
  } else {
    _handle_notification(s, method, params);
  }
  darray_del(method);
}

// Up to the empty line
static size_t _read_content_size(void) {
  char line[256];
  int64_t size = -1;
  for (;;) {
    if (!fgets(line, sizeof(line), stdin)) {
      _die("unexpected end of input");
    }
    if (strcmp(line, "\r\n") == 0) {
      break;
    }
    if (!strstr(line, "\r\n")) {
      _die("malformed header");
    }
    const char* name = "content-length:";
    size_t i = 0;
    while (name[i] && tolower((uint8_t)line[i]) == name[i]) {
      i++;
    }
    if (!name[i]) {
      const char* digits = line + i + strspn(line + i, " \t");
      const char* end = json_read_number(digits, &size);
      if (end == digits || strcmp(end, "\r\n") != 0) {
        _die("malformed header");
      }
    }
  }
  if (size < 0 || size > INT32_MAX) {
    _die("malformed or missing Content-Length");
  }
  return (size_t)size;
}

// The content as a ustr
static char* _read_message(void) {
  size_t rest = _read_content_size();
  char* bytes = darray_new(sizeof(char), 0);
  while (rest) { // memory only for what really comes
    size_t at = darray_size(bytes);
    size_t part_size = rest < 65536 ? rest : 65536;
    bytes = darray_grow(bytes, at + part_size);
    if (fread(bytes + at, 1, part_size, stdin) != part_size) {
      _die("unexpected end of input");
    }
    rest -= part_size;
  }
  char* text = ustr_new(darray_size(bytes), bytes);
  if (!text) {
    _die("invalid UTF-8");
  }
  darray_del(bytes);
  return text;
}

static void _compile_parser(Server* s, const char* bootstrap) {
  char* src = ustr_new(strlen(bootstrap), bootstrap);
  if (!parse_nest(&s->grammar, src) || !post_process(&s->grammar)) {
    _die(s->grammar.error);
  }
  ustr_del(src);
  s->parser = jit_new(&s->grammar, _hook);
  s->set_quote_id = symtab_find(&s->grammar.vpa.hooks, "set_quote");
  s->str_check_end_id = symtab_find(&s->grammar.vpa.hooks, "str_check_end");
}

bool server_run(const char* bootstrap) {
  Server s = {.documents = darray_new(sizeof(Document), 0)};
  _compile_parser(&s, bootstrap);
  while (!s.has_exited) {
    char* message = _read_message();
    _handle(&s, message);
    ustr_del(message);
  }
  for (size_t i = 0; i < darray_size(s.documents); i++) {
    _free_document(&s.documents[i]);
  }
  darray_del(s.documents);
  jit_del(&s.parser);
  parse_state_free(&s.grammar);
  return s.is_shut_down;
}
