#include "definition.h"
#include "darray.h"
#include "re.h"
#include "ustr.h"

#include <ctype.h>
#include <string.h>

typedef enum { NAME_TOKEN, NAME_LITERAL, NAME_HOOK, NAME_FRAGMENT, NAME_MODULE, NAME_SCOPE, NAME_RULE } NameKind;

typedef struct {
  NameKind kind;
  int32_t text_id; // in Reader.texts
  bool is_target;  // it is defined here. A token: the lexer emits it here
  Span span;
} Name;
typedef Name* Names;

// Names are read from the text between child scopes, so an error in a scope doesn't hide them.
typedef struct {
  const ParseState* grammar;
  const Tree* tree;
  UstrIter it;
  UstrByteSlice directive; // %ignore, %define..., that the line begins with
  Symtab texts;
  Names names; // in source order
} Reader;

static bool _is(UstrByteSlice slice, const char* s) {
  return (size_t)slice.size == strlen(s) && memcmp(slice.s, s, strlen(s)) == 0;
}

static void _add(Reader* r, NameKind kind, UstrByteSlice text, bool is_target, Span span) {
  int32_t text_id = symtab_intern_f(&r->texts, "%.*s", text.size, text.s);
  Name name = {kind, text_id, is_target, span};
  darray_push(r->names, name);
}

// --- Names in the text of a scope ---

static int32_t _word_size(const char* s) {
  int32_t size = 0;
  while (isalnum((uint8_t)s[size]) || s[size] == '_') {
    size++;
  }
  return size;
}

static bool _is_defined(UstrByteSlice name) {
  const char* rest = name.s + name.size;
  return rest[strspn(rest, " \t")] == '=';
}

static void _add_vpa_name(Reader* r, UstrByteSlice name, Span span) {
  switch (*name.s) {
  case '%':
    r->directive = name;
    break;
  case '@':
    _add(r, NAME_TOKEN, name, !_is(r->directive, "%ignore") && !_is(r->directive, "%example"), span);
    break;
  case '*':
    _add(r, NAME_MODULE, name, _is_defined(name), span);
    break;
  case '.':
    if (!_is(name, ".begin") && !_is(name, ".end") && !_is(name, ".fail")) {
      _add(r, NAME_HOOK, name, _is(r->directive, "%effect"), span);
    }
    break;
  default:
    if (_is(name, "EOF") || _is(name, "true")) {
      break;
    }
    if (isupper((uint8_t)*name.s)) {
      _add(r, NAME_FRAGMENT, name, _is(r->directive, "%define"), span);
    } else {
      _add(r, NAME_SCOPE, name, _is_defined(name), span);
    }
  }
}

static void _add_ll_name(Reader* r, UstrByteSlice name, Span span) {
  if (*name.s == '@') {
    _add(r, NAME_TOKEN, name, false, span);
  } else if (!_is(name, "sorry")) {
    _add(r, NAME_RULE, name, _is_defined(name), span);
  }
}

static void _read_text(Reader* r, bool is_ll, int32_t end) {
  while (r->it.cp_index < end) {
    const char* s = r->it.s + r->it.byte_index;
    bool has_sigil = *s == '@' || (!is_ll && *s && strchr("*.%", *s));
    int32_t size = has_sigil + _word_size(s + has_sigil);
    if (size > has_sigil) {
      Span span = {r->it.cp_index, r->it.cp_index + size};
      (is_ll ? _add_ll_name : _add_vpa_name)(r, (UstrByteSlice){s, size}, span);
      r->it.cp_index += size; // it is ASCII
      r->it.byte_index += size;
    } else if (*s == '#') {
      while (r->it.cp_index < end && ustr_iter_next(&r->it) != '\n') {
      }
      r->directive = (UstrByteSlice){0};
    } else {
      if (strchr("\r\n,", *s)) {
        r->directive = (UstrByteSlice){0};
      }
      ustr_iter_next(&r->it);
    }
  }
}

// --- Scopes ---

// What a string means, so that "\"" and '"' are the same
static char* _unescape(UstrByteSlice s) {
  char* out = darray_new(sizeof(char), 0);
  const char* end = s.s + s.size;
  for (const char* c = s.s; c < end; c++) {
    if (*c != '\\') {
      darray_push(out, *c);
      continue;
    }
    c++;
    size_t hex_size = *c == '{' ? strspn(c + 1, "0123456789abcdefABCDEF") : 0;
    bool is_codepoint = hex_size && c[hex_size + 1] == '}';
    int32_t cp = is_codepoint ? re_hex_to_codepoint(c + 1, hex_size) : re_c_escape(*c);
    if (cp < 0) {
      darray_push(out, *c);
      continue;
    }
    size_t size = darray_size(out);
    out = darray_grow(out, size + 4);
    out = darray_grow(out, size + (size_t)ustr_encode_utf8(out + size, cp));
    c += is_codepoint ? hex_size + 1 : 0;
  }
  return out;
}

static void _add_literal(Reader* r, UstrByteSlice s, bool is_target, Span span) {
  char* text = _unescape(s);
  _add(r, NAME_LITERAL, (UstrByteSlice){text, (int32_t)darray_size(text)}, is_target, span);
  darray_del(text);
}

static const char* _scope_name(const Reader* r, int32_t scope_id) {
  const VpaGenInput* vpa = &r->grammar->vpa;
  return vpa->scopes[(size_t)scope_id - symtab_count(&vpa->tokens) - 1].name;
}

static bool _is_one_of(const char* scope, const char* a, const char* b) {
  return strcmp(scope, a) == 0 || strcmp(scope, b) == 0;
}

static void _read_scope(Reader* r, TreeChild scope, const char* parent) {
  TreePiece piece = tree_piece(r->tree, scope.piece_at);
  const char* name = _scope_name(r, piece.scope.scope_id);
  Span span = {scope.start, scope.start + piece.size};
  bool is_ref = strcmp(name, "re_ref") == 0;
  bool is_literal = strcmp(name, "ll_str") == 0 || strcmp(parent, "lit_scope") == 0;
  if ((is_ref || is_literal) && !piece.has_errors) {
    UstrByteSlice text = ustr_slice_bytes(r->it.s, span.start + piece.scope.leader_size, span.end - 1);
    if (is_ref) {
      _add(r, NAME_FRAGMENT, text, false, span);
    } else {
      _add_literal(r, text, strcmp(parent, "lit_scope") == 0, span);
    }
  }

  bool is_ll = _is_one_of(name, "ll", "branches");
  bool has_names = is_ll || _is_one_of(name, "vpa", "scope");
  ustr_iter_seek(&r->it, span.start + piece.scope.leader_size);
  for (TreeChildren c = tree_children(r->tree, &piece, scope.start); c.has_child; tree_next_child(r->tree, &c)) {
    if (has_names) {
      _read_text(r, is_ll, c.child.start);
    }
    _read_scope(r, c.child, name);
  }
  if (has_names) {
    _read_text(r, is_ll, span.end);
  }
  ustr_iter_seek(&r->it, span.end);
}

// --- Where a name leads ---

// The definition of a scope leads to the rule that parses it, and back.
static NameKind _target_kind(const Name* name) {
  if (name->is_target && name->kind == NAME_SCOPE) {
    return NAME_RULE;
  }
  if (name->is_target && name->kind == NAME_RULE) {
    return NAME_SCOPE;
  }
  return name->kind;
}

static const Name* _name_at(Names names, int32_t at) {
  const Name* found = NULL;
  for (size_t i = 0; i < darray_size(names); i++) {
    if (names[i].span.start <= at && at <= names[i].span.end) {
      found = &names[i]; // between two names, the one that starts there
    }
  }
  return found;
}

Spans definition_find(const ParseState* grammar, const Tree* tree, uint32_t version, const char* text, int32_t at) {
  Reader r = {.grammar = grammar, .tree = tree, .names = darray_new(sizeof(Name), 0)};
  symtab_init(&r.texts, 0);
  ustr_iter_init(&r.it, text, 0);
  _read_scope(&r, tree_main(tree, version), "");

  Spans spans = darray_new(sizeof(Span), 0);
  const Name* name = _name_at(r.names, at);
  for (size_t i = 0; name && i < darray_size(r.names); i++) {
    const Name* other = &r.names[i];
    if (other != name && other->is_target && other->kind == _target_kind(name) && other->text_id == name->text_id) {
      darray_push(spans, other->span);
    }
  }
  darray_del(r.names);
  symtab_free(&r.texts);
  return spans;
}
