// specs/parse.md, the syntax is specs/bootstrap.nest
#include "parse.h"
#include "darray.h"
#include "re.h"
#include "ustr.h"
#include "xmalloc.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef enum { IN_MAIN, IN_VPA, IN_SCOPE, IN_LL, IN_BRANCHES, IN_RE, IN_RE_LINE, IN_CHARCLASS, IN_STR } LexScope;

// Punctuation is its own character.
enum {
  T_ERROR,
  T_END, // of the scope
  T_NL = 256,
  T_IGNORE,
  T_EFFECT,
  T_DEFINE,
  T_EXAMPLE,
  T_TRUE,
  T_SORRY,
  T_EOF,
  // names, without the leading @ . :
  T_ID,
  T_FRAG_ID,
  T_MODULE_ID, // with the leading *
  T_TOK_ID,
  T_HOOK_ID,
  T_TAG_ID,
  // in regexps and strings
  T_CHAR,
  T_CLASS, // . \s \w \d \h
  T_FRAG_REF,
  // begin of a scope
  T_VPA,
  T_LL,
  T_SCOPE,
  T_LIT_SCOPE,
  T_BRANCHES,
  T_RE,
  T_CHARCLASS,
  T_STR,
};

typedef struct {
  int32_t kind;
  const char* name;
  int32_t name_size;
  int32_t cp; // T_CHAR; T_CLASS: its letter
  int32_t line;
  int32_t col;
} Token;

typedef struct {
  ParseState* ps;
  UstrIter it;
  int32_t line;
  int32_t line_start; // codepoint index
  LexScope scope;
  Token token;
  int32_t quote;    // of the last string
  bool ignore_case; // of the last regexp
  bool is_negated;  // of the last charclass

  Symtab frag_names; // from 0
  Symtab names;      // of scopes and rules, from 1. Calls hold a name id until all names are known
} Parser;

// --- Errors ---

static void _set_error(ParseState* ps, int32_t line, int32_t col, const char* fmt, va_list args) {
  if (ps->error[0]) {
    return;
  }
  int32_t size = snprintf(ps->error, sizeof(ps->error), "%d:%d: ", line, col);
  vsnprintf(ps->error + size, sizeof(ps->error) - (size_t)size, fmt, args);
}

void parse_error(ParseState* ps, int32_t line, int32_t col, const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  _set_error(ps, line, col, fmt, args);
  va_end(args);
}

// At the current token. No token follows it, so all loops end.
__attribute__((format(printf, 2, 3))) static void _fail(Parser* p, const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  _set_error(p->ps, p->token.line, p->token.col, fmt, args);
  va_end(args);
  p->token.kind = T_ERROR;
}

// --- Lexer: one token at a time, by scope ---

static const char* _rest(Parser* p) { return p->it.s + p->it.byte_index; }

static bool _is_eof(Parser* p) { return p->it.byte_index == p->it.bytesize; }

static bool _starts_with(const char* s, const char* prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

static int32_t _name_size(const char* s) {
  int32_t size = 0;
  while (isalnum((uint8_t)s[size]) || s[size] == '_') {
    size++;
  }
  return size;
}

static bool _is_word(const char* s, const char* word) {
  return _starts_with(s, word) && _name_size(s) == (int32_t)strlen(word);
}

static bool _is_one_of(char c, const char* chars) { return c && strchr(chars, c); }

static bool _is_id_start(char c) { return islower((uint8_t)c) || c == '_'; }

static int32_t _hex_size(const char* s) { return (int32_t)strspn(s, "0123456789abcdefABCDEF"); }

// ASCII without line breaks
static void _skip(Parser* p, int32_t size) {
  p->it.byte_index += size;
  p->it.cp_index += size;
}

static int32_t _read_cp(Parser* p) {
  int32_t cp = ustr_iter_next(&p->it);
  if (cp == '\n') {
    p->line++;
    p->line_start = p->it.cp_index;
  }
  return cp;
}

static void _start_token(Parser* p) { p->token = (Token){.line = p->line, .col = p->it.cp_index - p->line_start + 1}; }

static void _token(Parser* p, int32_t kind, int32_t size) {
  p->token.kind = kind;
  _skip(p, size);
}

static void _name_token(Parser* p, int32_t kind, int32_t sigil_size, int32_t name_size) {
  p->token.name = _rest(p) + sigil_size;
  p->token.name_size = name_size;
  _token(p, kind, sigil_size + name_size);
}

static void _unexpected(Parser* p) {
  if (_is_eof(p)) {
    _fail(p, "unexpected end of input");
  } else if (*_rest(p) == '\n') {
    _fail(p, "unexpected line break");
  } else {
    UstrByteSlice cp = ustr_slice_bytes(p->it.s, p->it.cp_index, p->it.cp_index + 1);
    _fail(p, "unexpected '%.*s'", cp.size, cp.s);
  }
}

// Skip spaces and comments. True if a T_NL follows: line breaks, also \r\n, or commas.
static bool _lex_noise(Parser* p) {
  while (*_rest(p) == ' ' || *_rest(p) == '\t') {
    _skip(p, 1);
  }
  if (*_rest(p) == '#') {
    while (!_is_eof(p) && *_rest(p) != '\n') {
      _read_cp(p);
    }
  }
  _start_token(p);
  if (!_is_one_of(*_rest(p), "\r\n,")) {
    return false;
  }
  while (_is_one_of(*_rest(p), "\r\n,")) {
    _read_cp(p);
  }
  p->token.kind = T_NL;
  return true;
}

static void _lex_quote(Parser* p) {
  p->quote = *_rest(p);
  _token(p, T_STR, 1);
}

// `[[vpa]]` or `[[ll]]`, alone on its line
static bool _is_section(const char* s, const char* name) {
  size_t size = strlen(name);
  return _starts_with(s, name) && (s[size] == '\n' || _starts_with(s + size, "\r\n"));
}

static void _lex_main(Parser* p) {
  if (_lex_noise(p)) {
    return;
  }
  const char* s = _rest(p);
  if (_is_section(s, "[[vpa]]")) {
    _token(p, T_VPA, 7);
  } else if (_is_section(s, "[[ll]]")) {
    _token(p, T_LL, 6);
  } else if (_is_eof(p)) {
    _token(p, T_END, 0);
  } else {
    _unexpected(p);
  }
}

// Size of the regexp leader, 0 if this is none
static int32_t _re_leader_size(const char* s) {
  static const char* const leaders[] = {"/", "b/", "i/", "bi/", "ib/"};
  for (size_t i = 0; i < sizeof(leaders) / sizeof(leaders[0]); i++) {
    if (_starts_with(s, leaders[i])) {
      return (int32_t)strlen(leaders[i]);
    }
  }
  return 0;
}

// `[[vpa]]`, scopes and literal scopes
static void _lex_vpa(Parser* p) {
  if (_lex_noise(p)) {
    return;
  }
  const char* s = _rest(p);
  int32_t leader_size = _re_leader_size(s);
  if (leader_size) {
    p->ignore_case = memchr(s, 'i', (size_t)leader_size);
    _token(p, T_RE, leader_size);
    if (memchr(s, 'b', (size_t)leader_size)) {
      _fail(p, "binary regexps are not supported yet");
    }
  } else if (_is_id_start(*s)) {
    _name_token(p, p->scope == IN_VPA && _is_word(s, "true") ? T_TRUE : T_ID, 0, _name_size(s));
  } else if (isupper((uint8_t)*s)) {
    _name_token(p, _is_word(s, "EOF") ? T_EOF : T_FRAG_ID, 0, _name_size(s));
  } else if (*s == '*' && _is_id_start(s[1])) {
    _name_token(p, T_MODULE_ID, 0, 1 + _name_size(s + 1));
  } else if (*s == '.' && _is_id_start(s[1])) {
    _name_token(p, T_HOOK_ID, 1, _name_size(s + 1));
  } else if (*s == '@' && _is_id_start(s[1])) {
    _name_token(p, T_TOK_ID, 1, _name_size(s + 1));
  } else if (*s == '"' || *s == '\'') {
    _lex_quote(p);
  } else if (_starts_with(s, "%ignore")) {
    _token(p, T_IGNORE, 7);
  } else if (_starts_with(s, "%effect")) {
    _token(p, T_EFFECT, 7);
  } else if (_starts_with(s, "%define")) {
    _token(p, T_DEFINE, 7);
  } else if (_starts_with(s, "%example")) {
    _token(p, T_EXAMPLE, 8);
  } else if (_starts_with(s, "@{")) {
    _token(p, T_LIT_SCOPE, 2);
  } else if (*s == '{') {
    _token(p, T_SCOPE, 1);
  } else if (*s == '}' && p->scope == IN_SCOPE) {
    _token(p, T_END, 1);
  } else if (p->scope == IN_VPA && _starts_with(s, "[[ll]]")) {
    _token(p, T_END, 0);
  } else if (_is_one_of(*s, "=|&!")) {
    _token(p, *s, 1);
  } else {
    _unexpected(p);
  }
}

// `[[ll]]` and branches
static void _lex_ll(Parser* p) {
  if (_lex_noise(p)) {
    return;
  }
  const char* s = _rest(p);
  if (_is_id_start(*s)) {
    _name_token(p, p->scope == IN_LL && _is_word(s, "sorry") ? T_SORRY : T_ID, 0, _name_size(s));
  } else if (*s == '@' && _is_id_start(s[1])) {
    _name_token(p, T_TOK_ID, 1, _name_size(s + 1));
  } else if (*s == '"' || *s == '\'') {
    _lex_quote(p);
  } else if (*s == '[') {
    _token(p, T_BRANCHES, 1);
  } else if (*s == ']' && p->scope == IN_BRANCHES) {
    _token(p, T_END, 1);
  } else if (*s == ':' && p->scope == IN_BRANCHES) {
    int32_t sigil_size = 1 + (int32_t)strspn(s + 1, " \t");
    if (_is_id_start(s[sigil_size])) {
      _name_token(p, T_TAG_ID, sigil_size, _name_size(s + sigil_size));
    } else {
      _fail(p, "expected a tag name behind ':'");
    }
  } else if (_is_one_of(*s, "=<>?+*")) {
    _token(p, *s, 1);
  } else if (_is_eof(p) && p->scope == IN_LL) {
    _token(p, T_END, 0);
  } else {
    _unexpected(p);
  }
}

// Size of \{41}, 0 if this is none
static int32_t _codepoint_size(const char* s) {
  int32_t hex_size = _starts_with(s, "\\{") ? _hex_size(s + 2) : 0;
  return hex_size && s[2 + hex_size] == '}' ? hex_size + 3 : 0;
}

// *escapes, or a plain character
static void _lex_char(Parser* p) {
  const char* s = _rest(p);
  int32_t codepoint_size = _codepoint_size(s);
  if (codepoint_size) {
    p->token.cp = re_hex_to_codepoint(s + 2, (size_t)codepoint_size - 3);
    _token(p, T_CHAR, codepoint_size);
    if (p->token.cp < 0) {
      _fail(p, "codepoint %.*s is above \\{10FFFF}", codepoint_size, s);
    }
    return;
  }
  if (*s == '\\' && _is_one_of(s[1], "bfnrtv")) {
    p->token.cp = re_c_escape(s[1]);
    _token(p, T_CHAR, 2);
    return;
  }
  if (*s == '\\') {
    _skip(p, 1);
  }
  if (_is_eof(p) || *_rest(p) == '\n') {
    _start_token(p); // behind the backslash
    _unexpected(p);
    return;
  }
  p->token.cp = _read_cp(p);
  p->token.kind = T_CHAR;
}

// \s \w \d \h
static bool _is_class(const char* s) { return *s == '\\' && _is_one_of(s[1], "swdh"); }

static void _lex_frag_ref(Parser* p) {
  const char* name = _rest(p) + 2;
  int32_t size = _name_size(name);
  if (!isupper((uint8_t)*name) || name[size] != '}') {
    _fail(p, "expected a fragment name or a codepoint in \\{...}");
    return;
  }
  _name_token(p, T_FRAG_REF, 2, size);
  _skip(p, 1);
}

static void _lex_re(Parser* p) {
  const char* s = _rest(p);
  if (*s == '/') {
    _token(p, T_END, 1);
  } else if (*s == '[') {
    p->is_negated = s[1] == '^';
    _token(p, T_CHARCLASS, 1 + p->is_negated);
  } else if (*s == '.') {
    p->token.cp = '.';
    _token(p, T_CLASS, 1);
  } else if (_is_one_of(*s, "|()?+*")) {
    _token(p, *s, 1);
  } else if (_is_class(s)) {
    p->token.cp = s[1];
    _token(p, T_CLASS, 2);
  } else if (_starts_with(s, "\\{") && !_codepoint_size(s)) {
    _lex_frag_ref(p);
  } else {
    _lex_char(p);
  }
}

// The same without slashes around it
static void _lex_re_line(Parser* p) {
  if (_is_eof(p)) {
    _token(p, T_END, 0);
  } else if (*_rest(p) == '/') {
    _fail(p, "a slash is written \\/");
  } else {
    _lex_re(p);
  }
}

static void _lex_charclass(Parser* p) {
  const char* s = _rest(p);
  if (*s == ']') {
    _token(p, T_END, 1);
  } else if (*s == '-') {
    _token(p, '-', 1);
  } else if (_is_class(s)) {
    p->token.cp = s[1];
    _token(p, T_CLASS, 2);
  } else if (*s == '/') {
    _fail(p, "expected ']', a slash is written \\/");
  } else {
    _lex_char(p);
  }
}

static void _lex_str(Parser* p) {
  if (*_rest(p) == p->quote) {
    _token(p, T_END, 1);
  } else {
    _lex_char(p);
  }
}

static void _next(Parser* p) {
  if (p->ps->error[0]) {
    p->token.kind = T_ERROR;
    return;
  }
  _start_token(p);
  switch (p->scope) {
  case IN_MAIN:
    _lex_main(p);
    break;
  case IN_VPA:
  case IN_SCOPE:
    _lex_vpa(p);
    break;
  case IN_LL:
  case IN_BRANCHES:
    _lex_ll(p);
    break;
  case IN_RE:
    _lex_re(p);
    break;
  case IN_RE_LINE:
    _lex_re_line(p);
    break;
  case IN_CHARCLASS:
    _lex_charclass(p);
    break;
  case IN_STR:
    _lex_str(p);
    break;
  }
}

// --- Parser helpers ---

static bool _eat(Parser* p, int32_t kind) {
  if (p->token.kind != kind) {
    return false;
  }
  _next(p);
  return true;
}

static void _expect(Parser* p, int32_t kind, const char* what) {
  if (!_eat(p, kind)) {
    _fail(p, "expected %s", what);
  }
}

// From the token that begins a scope to its first token. Returns the enclosing scope.
static LexScope _enter(Parser* p, LexScope scope) {
  LexScope outer = p->scope;
  p->scope = scope;
  _next(p);
  return outer;
}

static void _leave(Parser* p, LexScope outer, const char* closing) {
  if (p->token.kind != T_END) {
    _fail(p, "expected %s", closing);
  }
  p->scope = outer;
  _next(p);
}

static void _skip_lines(Parser* p) {
  while (_eat(p, T_NL)) {
  }
}

// After a line. True if there is one more.
static bool _next_line(Parser* p) {
  if (p->token.kind != T_NL && p->token.kind != T_END) {
    _fail(p, "expected a line break or ','");
  }
  _skip_lines(p);
  return p->token.kind != T_END && p->token.kind != T_ERROR;
}

static int32_t _intern(Symtab* st, Token t) { return symtab_intern_f(st, "%.*s", t.name_size, t.name); }

static char* _dup_name(Token t) {
  char* name = XMALLOC((size_t)t.name_size + 1);
  memcpy(name, t.name, (size_t)t.name_size);
  name[t.name_size] = '\0';
  return name;
}

// --- Regexps and strings ---

static ReIr _emit(Token t, ReIr ir, ReIrKind kind, int32_t start, int32_t end) {
  return re_ir_emit(ir, kind, start, end, t.line, t.col);
}

static ReIrKind _class_kind(int32_t letter) {
  return letter == 's'   ? RE_IR_APPEND_GROUP_S
         : letter == 'w' ? RE_IR_APPEND_GROUP_W
         : letter == 'd' ? RE_IR_APPEND_GROUP_D
         : letter == 'h' ? RE_IR_APPEND_GROUP_H
                         : RE_IR_APPEND_GROUP_DOT;
}

static ReIr _charclass(Parser* p, ReIr ir) {
  Token begin = p->token;
  bool is_negated = p->is_negated;
  LexScope outer = _enter(p, IN_CHARCLASS);
  ir = _emit(begin, ir, RE_IR_RANGE_BEGIN, 0, 0);
  do {
    Token first = p->token;
    if (_eat(p, T_CLASS)) {
      ir = _emit(first, ir, _class_kind(first.cp), 0, 0);
      continue;
    }
    _expect(p, T_CHAR, "a character, a plain - is written \\-");
    int32_t last_cp = first.cp;
    if (_eat(p, '-')) {
      last_cp = p->token.cp;
      if (p->token.kind == T_CHAR && last_cp < first.cp) {
        _fail(p, "the range ends before it starts");
      }
      _expect(p, T_CHAR, "the end of the range, a plain - is written \\-");
    }
    ir = _emit(first, ir, RE_IR_APPEND_CH, first.cp, last_cp);
  } while (p->token.kind == T_CHAR || p->token.kind == T_CLASS || p->token.kind == '-');
  _leave(p, outer, "']'");
  if (p->ignore_case) {
    ir = _emit(begin, ir, RE_IR_RANGE_IC, 0, 0);
  }
  if (is_negated) {
    ir = _emit(begin, ir, RE_IR_RANGE_NEG, 0, 0);
  }
  return _emit(begin, ir, RE_IR_RANGE_END, 0, 0);
}

static ReIr _re_union(Parser* p, ReIr ir);

static ReIr _re_unit(Parser* p, ReIr ir) {
  Token t = p->token;
  switch (t.kind) {
  case T_CHARCLASS:
    return _charclass(p, ir);
  case '(':
    _next(p);
    ir = _re_union(p, ir);
    _expect(p, ')', "')'");
    return ir;
  case T_CLASS:
    _next(p);
    ir = _emit(t, ir, RE_IR_RANGE_BEGIN, 0, 0);
    ir = _emit(t, ir, _class_kind(t.cp), 0, 0);
    return _emit(t, ir, RE_IR_RANGE_END, 0, 0);
  case T_FRAG_REF:
    _next(p);
    return _emit(t, ir, RE_IR_FRAG_REF, _intern(&p->frag_names, t), 0);
  case T_CHAR:
    _next(p);
    return _emit(t, ir, p->ignore_case ? RE_IR_APPEND_CH_IC : RE_IR_APPEND_CH, t.cp, t.cp);
  default:
    _fail(p, "expected a character, class or group");
    return ir;
  }
}

static ReIr _re_quantified(Parser* p, ReIr ir) {
  size_t start = darray_size(ir);
  ir = _re_unit(p, ir);
  Token t = p->token;
  if (!_eat(p, '?') && !_eat(p, '+') && !_eat(p, '*')) {
    return ir;
  }
  ReIrOp lparen = {.kind = RE_IR_LPAREN, .line = t.line, .col = t.col};
  ir = darray_insert(ir, start, &lparen);
  if (t.kind != '?') {
    ir = _emit(t, ir, RE_IR_LOOP_BACK, 0, 0);
  }
  if (t.kind != '+') {
    ir = _emit(t, ir, RE_IR_FORK, 0, 0); // the empty branch
  }
  return _emit(t, ir, RE_IR_RPAREN, 0, 0);
}

static ReIr _re_seq(Parser* p, ReIr ir) {
  do {
    ir = _re_quantified(p, ir);
  } while (p->token.kind == T_CHARCLASS || p->token.kind == '(' || p->token.kind == T_CLASS ||
           p->token.kind == T_FRAG_REF || p->token.kind == T_CHAR);
  return ir;
}

static ReIr _re_union(Parser* p, ReIr ir) {
  ir = _emit(p->token, ir, RE_IR_LPAREN, 0, 0);
  ir = _re_seq(p, ir);
  while (p->token.kind == '|') {
    ir = _emit(p->token, ir, RE_IR_FORK, 0, 0);
    _next(p);
    ir = _re_seq(p, ir);
  }
  return _emit(p->token, ir, RE_IR_RPAREN, 0, 0);
}

static ReIr _re(Parser* p) {
  LexScope outer = _enter(p, IN_RE);
  ReIr ir = _re_union(p, re_ir_new());
  _leave(p, outer, "'/'");
  return ir;
}

static ReIr _str(Parser* p) {
  LexScope outer = _enter(p, IN_STR);
  ReIr ir = re_ir_new();
  while (p->token.kind == T_CHAR) {
    ir = _emit(p->token, ir, RE_IR_APPEND_CH, p->token.cp, p->token.cp);
    _next(p);
  }
  _leave(p, outer, "the closing quote");
  return ir;
}

// The text of a string, no NUL at the end
static Bytes _text(ReIr str) {
  Bytes text = darray_new(sizeof(char), 0);
  for (size_t i = 0; i < darray_size(str); i++) {
    char buf[4];
    int32_t size = ustr_encode_utf8(buf, str[i].start);
    for (int32_t j = 0; j < size; j++) {
      darray_push(text, buf[j]);
    }
  }
  return text;
}

// The token of a literal, from its string
static int32_t _literal(Parser* p, ReIr str) {
  for (size_t i = 0; i < darray_size(str); i++) {
    if (!str[i].start) {
      parse_error(p->ps, str[i].line, str[i].col, "a literal can't contain \\{0}");
    }
  }
  Bytes text = _text(str);
  int32_t token_id = symtab_intern_f(&p->ps->vpa.tokens, "lit.%.*s", (int)darray_size(text), text);
  bitset_add_bit(p->ps->literals, (uint32_t)token_id);
  darray_del(text);
  return token_id;
}

// --- [[vpa]] ---

// A regexp, string or fragment, NULL if there is none
static ReIr _matcher(Parser* p) {
  Token t = p->token;
  if (t.kind == T_RE) {
    return _re(p);
  }
  if (t.kind == T_STR) {
    return _str(p);
  }
  if (_eat(p, T_FRAG_ID)) {
    return _emit(t, re_ir_new(), RE_IR_FRAG_REF, _intern(&p->frag_names, t), 0);
  }
  return NULL;
}

// Token ids are enum constants in upper case, so names must differ in more than case.
static int32_t _token_id(Parser* p, Token t) {
  Symtab* tokens = &p->ps->vpa.tokens;
  int32_t new_id = (int32_t)symtab_count(tokens) + 1;
  int32_t token_id = _intern(tokens, t);
  for (int32_t other = 1; token_id == new_id && other < new_id; other++) {
    if (strcasecmp(symtab_get(tokens, other), symtab_get(tokens, token_id)) == 0) {
      parse_error(p->ps, t.line, t.col, "@%s and @%s have the same name in C, rename one", symtab_get(tokens, token_id),
                  symtab_get(tokens, other));
    }
  }
  return token_id;
}

// The current token as an action unit, 0 if it is none
static int32_t _action_unit(Parser* p) {
  if (p->token.kind == T_TOK_ID) {
    return _token_id(p, p->token);
  }
  if (p->token.kind == T_HOOK_ID) {
    return -_intern(&p->ps->vpa.hooks, p->token);
  }
  return 0;
}

static void _actions(Parser* p, VpaUnit* unit) {
  unit->action_units = darray_new(sizeof(int32_t), 0);
  for (int32_t action_unit; (action_unit = _action_unit(p));) {
    darray_push(unit->action_units, action_unit);
    _next(p);
  }
}

static int32_t _user_hook(Parser* p) {
  Token t = p->token;
  int32_t hook_id = t.kind == T_HOOK_ID ? _intern(&p->ps->vpa.hooks, t) : 0;
  if (hook_id < HOOK_ID_FIRST_USER) {
    _fail(p, "expected a user hook");
  }
  _next(p);
  return hook_id;
}

static VpaLookahead _lookahead(Parser* p) {
  VpaLookahead lookahead = {.kind = p->token.kind == '&' ? VPA_LOOKAHEAD_POSITIVE : VPA_LOOKAHEAD_NEGATIVE};
  _next(p);
  Token t = p->token;
  if (_eat(p, T_ID)) {
    lookahead.scope_id = _intern(&p->names, t);
  } else if (!(lookahead.re = _matcher(p))) {
    lookahead.hook_id = _user_hook(p);
  }
  return lookahead;
}

static void _maybe_lookahead(Parser* p, VpaUnit* unit) {
  if (p->token.kind == '&' || p->token.kind == '!') {
    unit->lookahead = _lookahead(p);
  }
}

static VpaUnit* _add_unit(Parser* p, VpaUnits* units, VpaUnitKind kind) {
  darray_push(*units, ((VpaUnit){.kind = kind, .source_line = p->token.line, .source_col = p->token.col}));
  return &(*units)[darray_size(*units) - 1];
}

static void _scope_line(Parser* p, VpaUnits* units) {
  Token t = p->token;
  if (t.kind == T_MODULE_ID) {
    _add_unit(p, units, VPA_MACRO_REF)->macro_name = _dup_name(t);
    _next(p);
    return;
  }
  VpaUnit* unit;
  if (t.kind == T_EOF) {
    unit = _add_unit(p, units, VPA_EOF);
    _next(p);
  } else if (t.kind == T_ID) {
    unit = _add_unit(p, units, VPA_CALL);
    unit->call_scope_id = _intern(&p->names, t);
    _next(p);
  } else {
    unit = _add_unit(p, units, VPA_RE);
    unit->re = _matcher(p);
    if (!unit->re) {
      _fail(p, "expected a regexp, string, fragment, EOF, scope or *macro");
    }
    _maybe_lookahead(p, unit);
  }
  _actions(p, unit);
}

static void _lit_scope_line(Parser* p, VpaUnits* units) {
  VpaUnit* unit = _add_unit(p, units, VPA_RE);
  if (p->token.kind != T_STR) {
    _fail(p, "expected a string");
    return;
  }
  unit->re = _str(p);
  unit->action_units = darray_new(sizeof(int32_t), 0);
  darray_push(unit->action_units, _literal(p, unit->re));
}

static void _scope_body(Parser* p, VpaUnits* units) {
  void (*line)(Parser*, VpaUnits*) = p->token.kind == T_SCOPE ? _scope_line : _lit_scope_line;
  LexScope outer = _enter(p, IN_SCOPE);
  _skip_lines(p);
  do {
    line(p, units);
  } while (_next_line(p));
  _leave(p, outer, "'}'");
}

static VpaScope* _add_scope(Parser* p) {
  VpaScope scope = {
      .name = _dup_name(p->token),
      .is_macro = p->token.kind == T_MODULE_ID,
      .children = darray_new(sizeof(VpaUnit), 0),
      .source_line = p->token.line,
      .source_col = p->token.col,
  };
  darray_push(p->ps->vpa.scopes, scope);
  _next(p);
  _expect(p, '=', "'='");
  return &p->ps->vpa.scopes[darray_size(p->ps->vpa.scopes) - 1];
}

static void _vpa_rule(Parser* p) {
  _intern(&p->names, p->token);
  VpaScope* scope = _add_scope(p);
  VpaUnit* leader = &scope->leader;
  leader->source_line = p->token.line;
  leader->source_col = p->token.col;
  if (p->token.kind != T_SCOPE) {
    if (_eat(p, T_EOF)) {
      leader->kind = VPA_EOF;
    } else if (!(leader->re = _matcher(p))) {
      _fail(p, "expected a regexp, string, fragment, EOF or scope");
    }
    _maybe_lookahead(p, leader);
    _actions(p, leader);
  }
  if (p->token.kind == T_SCOPE) {
    _scope_body(p, &scope->children);
  }
}

static void _vpa_module_rule(Parser* p) {
  VpaScope* scope = _add_scope(p);
  if (p->token.kind == T_SCOPE || p->token.kind == T_LIT_SCOPE) {
    _scope_body(p, &scope->children);
  } else {
    _fail(p, "expected '{' or '@{'");
  }
}

static void _ignore_toks(Parser* p) {
  _next(p);
  do {
    Token t = p->token;
    _expect(p, T_TOK_ID, "a @token");
    _intern(&p->ps->vpa.ignore_names, t);
  } while (p->token.kind == T_TOK_ID);
}

static VpaActionUnits _effects(Parser* p, const char* what) {
  VpaActionUnits effects = darray_new(sizeof(int32_t), 0);
  do {
    int32_t effect = _action_unit(p);
    if (!effect || effect <= -HOOK_ID_FIRST_USER) {
      _fail(p, "expected %s", what);
    }
    darray_push(effects, effect);
    _next(p);
  } while (_eat(p, '|'));
  return effects;
}

static void _effect_spec(Parser* p) {
  _next(p);
  Token name = p->token;
  EffectDecl decl = {.hook_id = _user_hook(p)};
  for (size_t i = 0; i < darray_size(p->ps->vpa.effect_decls); i++) {
    if (p->ps->vpa.effect_decls[i].hook_id == decl.hook_id) {
      parse_error(p->ps, name.line, name.col, "the effects of .%.*s are already defined", name.name_size, name.name);
    }
  }
  _expect(p, '=', "'='");
  decl.effects = _effects(p, "a @token, .begin, .end or .fail");
  if (darray_size(decl.effects) > MAX_EFFECT_SIZE) {
    parse_error(p->ps, name.line, name.col, "hook .%.*s has %zu effects, at most %d are allowed", name.name_size,
                name.name, darray_size(decl.effects), MAX_EFFECT_SIZE);
  }
  darray_push(p->ps->vpa.effect_decls, decl);
}

static void _example(Parser* p) {
  _next(p);
  if (p->token.kind != T_STR) {
    _fail(p, "expected a string");
    return;
  }
  ReIr str = _str(p);
  HookExample example = {.text = _text(str), .source_line = p->token.line, .source_col = p->token.col};
  re_ir_free(str);
  example.hook_id = _user_hook(p);
  _expect(p, '=', "'='");
  if (!_eat(p, T_TRUE)) {
    example.effects = _effects(p, "true, a @token, .begin, .end or .fail");
  }
  darray_push(p->ps->examples, example);
}

static void _define_frag(Parser* p) {
  _next(p);
  Token name = p->token;
  if (name.kind == T_FRAG_ID && _hex_size(name.name) >= name.name_size) {
    _fail(p, "\\{%.*s} is a codepoint, take another name", name.name_size, name.name);
  }
  _expect(p, T_FRAG_ID, "a fragment name");
  if (p->token.kind != T_RE) {
    _fail(p, "expected a regexp");
    return;
  }
  size_t frag_id = (size_t)_intern(&p->frag_names, name);
  ReFrags* frags = &p->ps->vpa.re_frags;
  if (frag_id >= darray_size(*frags)) {
    *frags = darray_grow(*frags, frag_id + 1);
  } else if ((*frags)[frag_id]) {
    parse_error(p->ps, name.line, name.col, "fragment %.*s is already defined", name.name_size, name.name);
    return;
  }
  (*frags)[frag_id] = _re(p);
}

static void _vpa_line(Parser* p) {
  switch (p->token.kind) {
  case T_IGNORE:
    _ignore_toks(p);
    break;
  case T_EFFECT:
    _effect_spec(p);
    break;
  case T_DEFINE:
    _define_frag(p);
    break;
  case T_EXAMPLE:
    _example(p);
    break;
  case T_ID:
    _vpa_rule(p);
    break;
  case T_MODULE_ID:
    _vpa_module_rule(p);
    break;
  default:
    _fail(p, "expected a rule, *macro, %%ignore, %%effect, %%define or %%example");
  }
}

// --- [[ll]] ---

// A rule, token or literal
static LlSymbol _ll_symbol(Parser* p) {
  Token t = p->token;
  if (_eat(p, T_ID)) {
    return -_intern(&p->names, t);
  }
  if (_eat(p, T_TOK_ID)) {
    return _token_id(p, t);
  }
  if (t.kind == T_STR) {
    ReIr str = _str(p);
    int32_t token_id = _literal(p, str);
    re_ir_free(str);
    return token_id;
  }
  _fail(p, "expected a rule, @token or string");
  return 0;
}

static void _multiplier(Parser* p, LlUnit* unit) {
  if (_eat(p, '?')) {
    unit->multiplier = LL_MAYBE;
    return;
  }
  if (_eat(p, '+')) {
    unit->multiplier = LL_PLUS;
  } else if (_eat(p, '*')) {
    unit->multiplier = LL_STAR;
  } else {
    return;
  }
  if (_eat(p, '<')) {
    unit->separator = _ll_symbol(p);
    _expect(p, '>', "'>'");
  }
}

static LlUnit* _add_ll_unit(Parser* p, LlUnits* units) {
  darray_push(*units, ((LlUnit){.source_line = p->token.line, .source_col = p->token.col}));
  return &(*units)[darray_size(*units) - 1];
}

static bool _is_ll_symbol(Parser* p) {
  return p->token.kind == T_ID || p->token.kind == T_TOK_ID || p->token.kind == T_STR;
}

static void _branch_line(Parser* p, LlBranches* branches) {
  LlBranch new_branch = {
      .units = darray_new(sizeof(LlUnit), 0),
      .source_line = p->token.line,
      .source_col = p->token.col,
  };
  darray_push(*branches, new_branch);
  LlBranch* branch = &(*branches)[darray_size(*branches) - 1];
  if (p->token.kind != T_TAG_ID) {
    do {
      LlUnit* unit = _add_ll_unit(p, &branch->units);
      unit->symbol = _ll_symbol(p);
      _multiplier(p, unit);
    } while (_is_ll_symbol(p));
  }
  if (p->token.kind == T_TAG_ID) {
    branch->tag_id = _intern(&p->ps->tags, p->token);
    _next(p);
  }
}

static void _branches(Parser* p, LlUnit* unit) {
  unit->branches = darray_new(sizeof(LlBranch), 0);
  LexScope outer = _enter(p, IN_BRANCHES);
  _skip_lines(p);
  do {
    _branch_line(p, &unit->branches);
  } while (_next_line(p));
  _leave(p, outer, "']'");
}

static void _ll_rule(Parser* p) {
  Token name = p->token;
  _expect(p, T_ID, "a rule name");
  _expect(p, '=', "'='");
  if (p->token.kind == T_ERROR) {
    return;
  }
  LlRule new_rule = {
      .name = _dup_name(name),
      .units = darray_new(sizeof(LlUnit), 0),
      .source_line = name.line,
      .source_col = name.col,
  };
  darray_push(p->ps->ll_rules, new_rule);
  LlRule* rule = &p->ps->ll_rules[darray_size(p->ps->ll_rules) - 1];
  _intern(&p->names, name);
  if (_eat(p, T_SORRY)) {
    rule->is_sorry = true;
    return;
  }
  do {
    LlUnit* unit = _add_ll_unit(p, &rule->units);
    if (p->token.kind == T_BRANCHES) {
      _branches(p, unit);
    } else {
      unit->symbol = _ll_symbol(p);
      _multiplier(p, unit);
    }
  } while (_is_ll_symbol(p) || p->token.kind == T_BRANCHES);
}

// --- Resolve names ---

static void _resolve_frags(Parser* p, ReIr re) {
  ReIrValidateResult result = re_ir_validate(re, p->ps->vpa.re_frags);
  if (result.err_type != RE_IR_OK) {
    parse_error(p->ps, result.line, result.col, "%s fragment %s",
                result.err_type == RE_IR_ERR_RECURSION ? "recursive" : "undefined",
                symtab_get(&p->frag_names, result.frag_id));
  }
}

static void _resolve_scope(Parser* p, int32_t* scope_id, const VpaUnit* unit, const int32_t* scope_ids) {
  if (*scope_id && !scope_ids[*scope_id]) {
    parse_error(p->ps, unit->source_line, unit->source_col, "undefined scope %s", symtab_get(&p->names, *scope_id));
  }
  *scope_id = scope_ids[*scope_id];
}

static void _resolve_unit(Parser* p, VpaUnit* unit, const int32_t* scope_ids) {
  _resolve_frags(p, unit->re);
  _resolve_frags(p, unit->lookahead.re);
  _resolve_scope(p, &unit->lookahead.scope_id, unit, scope_ids);
  _resolve_scope(p, &unit->call_scope_id, unit, scope_ids);
}

// Token ids come first, then those of scopes. `scope_ids` is by name, 0 = no such scope.
static void _resolve_scopes(Parser* p, int32_t* scope_ids) {
  VpaScopes scopes = p->ps->vpa.scopes;
  int32_t scope_id = (int32_t)symtab_count(&p->ps->vpa.tokens);
  for (size_t i = 0; i < darray_size(scopes); i++) {
    if (!scopes[i].is_macro) {
      scopes[i].scope_id = ++scope_id;
      int32_t* by_name = &scope_ids[symtab_find(&p->names, scopes[i].name)];
      *by_name = *by_name ? *by_name : scope_id; // post_process reports repeated names
    }
  }
  for (size_t i = 0; i < darray_size(scopes); i++) {
    _resolve_unit(p, &scopes[i].leader, scope_ids);
    for (size_t j = 0; j < darray_size(scopes[i].children); j++) {
      _resolve_unit(p, &scopes[i].children[j], scope_ids);
    }
  }
}

static void _resolve_symbol(Parser* p, LlSymbol* symbol, const LlUnit* unit, const LlSymbol* symbols) {
  if (*symbol >= 0) {
    return;
  }
  if (!symbols[-*symbol]) {
    parse_error(p->ps, unit->source_line, unit->source_col, "undefined rule %s", symtab_get(&p->names, -*symbol));
  }
  *symbol = symbols[-*symbol];
}

static void _resolve_units(Parser* p, LlUnits units, const LlSymbol* symbols) {
  for (size_t i = 0; i < darray_size(units); i++) {
    _resolve_symbol(p, &units[i].symbol, &units[i], symbols);
    _resolve_symbol(p, &units[i].separator, &units[i], symbols);
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      _resolve_units(p, units[i].branches[j].units, symbols);
    }
  }
}

static void _resolve(Parser* p) {
  size_t name_size = symtab_count(&p->names) + 1;
  int32_t* scope_ids = darray_new(sizeof(int32_t), name_size);
  LlSymbol* symbols = darray_new(sizeof(LlSymbol), name_size); // of rules, by name
  for (size_t i = 0; i < darray_size(p->ps->vpa.re_frags); i++) {
    _resolve_frags(p, p->ps->vpa.re_frags[i]);
  }
  _resolve_scopes(p, scope_ids);
  LlRules rules = p->ps->ll_rules;
  for (size_t i = 0; i < darray_size(rules); i++) {
    int32_t name_id = symtab_find(&p->names, rules[i].name);
    rules[i].scope_id = scope_ids[name_id];
    if (!symbols[name_id]) {
      symbols[name_id] = rules[i].scope_id ? rules[i].scope_id : -(int32_t)(i + 1);
    }
  }
  for (size_t i = 0; i < darray_size(rules); i++) {
    _resolve_units(p, rules[i].units, symbols);
  }
  darray_del(scope_ids);
  darray_del(symbols);
}

// --- The whole file ---

static void _main(Parser* p) {
  _skip_lines(p);
  if (p->token.kind != T_VPA) {
    _fail(p, "expected a [[vpa]] line");
  }
  LexScope outer = _enter(p, IN_VPA);
  _skip_lines(p);
  do {
    _vpa_line(p);
  } while (_next_line(p));
  _leave(p, outer, "[[ll]]");
  if (p->token.kind != T_LL) {
    _fail(p, "expected a [[ll]] line");
  }
  outer = _enter(p, IN_LL);
  _skip_lines(p);
  do {
    _ll_rule(p);
  } while (_next_line(p));
  _leave(p, outer, "the end of input");
}

bool parse_nest(ParseState* ps, const char* src) {
  *ps = (ParseState){
      .vpa = {.scopes = darray_new(sizeof(VpaScope), 0),
              .effect_decls = darray_new(sizeof(EffectDecl), 0),
              .re_frags = darray_new(sizeof(ReIr), 0)},
      .ll_rules = darray_new(sizeof(LlRule), 0),
      .examples = darray_new(sizeof(HookExample), 0),
      .literals = bitset_new(),
  };
  symtab_init(&ps->vpa.tokens, 1);
  symtab_init(&ps->vpa.hooks, 1);
  symtab_init(&ps->vpa.ignore_names, 0);
  symtab_init(&ps->tags, 1);
  symtab_intern(&ps->vpa.hooks, "begin"); // HOOK_ID_BEGIN
  symtab_intern(&ps->vpa.hooks, "end");   // HOOK_ID_END
  symtab_intern(&ps->vpa.hooks, "fail");  // HOOK_ID_FAIL

  Parser p = {.ps = ps, .line = 1};
  ustr_iter_init(&p.it, src, 0);
  symtab_init(&p.frag_names, 0);
  symtab_init(&p.names, 1);
  _next(&p);
  _main(&p);
  if (!ps->error[0]) {
    _resolve(&p);
  }
  symtab_free(&p.frag_names);
  symtab_free(&p.names);
  return !ps->error[0];
}

ReIr parse_regexp(ParseState* ps, const char* src, int32_t line, bool ignore_case) {
  Parser p = {.ps = ps, .line = line, .scope = IN_RE_LINE, .ignore_case = ignore_case};
  ustr_iter_init(&p.it, src, 0);
  symtab_init(&p.frag_names, 0);
  _next(&p);
  ReIr ir = _re_union(&p, re_ir_new());
  if (p.token.kind != T_END) {
    _fail(&p, "expected the end of the line");
  }
  _resolve_frags(&p, ir);
  symtab_free(&p.frag_names);
  if (ps->error[0]) {
    re_ir_free(ir);
    return NULL;
  }
  return ir;
}

static void _free_unit(VpaUnit* unit) {
  re_ir_free(unit->re);
  re_ir_free(unit->lookahead.re);
  darray_del(unit->action_units);
  XFREE(unit->macro_name);
}

static void _free_ll_units(LlUnits units) {
  for (size_t i = 0; i < darray_size(units); i++) {
    for (size_t j = 0; j < darray_size(units[i].branches); j++) {
      _free_ll_units(units[i].branches[j].units);
    }
    darray_del(units[i].branches);
  }
  darray_del(units);
}

void parse_scope_free(VpaScope* scope) {
  XFREE(scope->name);
  _free_unit(&scope->leader);
  for (size_t i = 0; i < darray_size(scope->children); i++) {
    _free_unit(&scope->children[i]);
  }
  darray_del(scope->children);
}

void parse_state_free(ParseState* ps) {
  VpaGenInput* vpa = &ps->vpa;
  for (size_t i = 0; i < darray_size(vpa->scopes); i++) {
    parse_scope_free(&vpa->scopes[i]);
  }
  darray_del(vpa->scopes);
  for (size_t i = 0; i < darray_size(vpa->effect_decls); i++) {
    darray_del(vpa->effect_decls[i].effects);
  }
  darray_del(vpa->effect_decls);
  for (size_t i = 0; i < darray_size(vpa->re_frags); i++) {
    re_ir_free(vpa->re_frags[i]);
  }
  darray_del(vpa->re_frags);
  symtab_free(&vpa->tokens);
  symtab_free(&vpa->hooks);
  symtab_free(&vpa->ignore_names);
  for (size_t i = 0; i < darray_size(ps->ll_rules); i++) {
    XFREE(ps->ll_rules[i].name);
    _free_ll_units(ps->ll_rules[i].units);
  }
  darray_del(ps->ll_rules);
  for (size_t i = 0; i < darray_size(ps->examples); i++) {
    darray_del(ps->examples[i].text);
    darray_del(ps->examples[i].effects);
  }
  darray_del(ps->examples);
  symtab_free(&ps->tags);
  bitset_del(ps->literals);
}
