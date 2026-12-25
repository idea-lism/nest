#include "json.h"
#include "darray.h"
#include "ustr.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define MAX_DEPTH 256

// --- Read ---

static const char* _skip_space(const char* s) { return s + strspn(s, " \t\r\n"); }

// The _skip functions return NULL if the text is malformed.

static const char* _skip_string(const char* s) {
  if (*s++ != '"') {
    return NULL;
  }
  while (*s != '"') {
    if ((uint8_t)*s < 0x20) {
      return NULL;
    }
    if (*s++ != '\\') {
      continue;
    }
    if (*s == 'u') {
      for (int32_t i = 1; i <= 4; i++) {
        if (!isxdigit((uint8_t)s[i])) {
          return NULL;
        }
      }
      s += 5;
    } else if (*s && strchr("\"\\/bfnrt", *s)) {
      s++;
    } else {
      return NULL;
    }
  }
  return s + 1;
}

static const char* _skip_digits(const char* s) {
  size_t size = strspn(s, "0123456789");
  return size ? s + size : NULL;
}

static const char* _skip_number(const char* s) {
  s += *s == '-';
  s = *s == '0' ? s + 1 : _skip_digits(s);
  if (s && *s == '.') {
    s = _skip_digits(s + 1);
  }
  if (s && (*s == 'e' || *s == 'E')) {
    s++;
    s = _skip_digits(s + (*s == '+' || *s == '-'));
  }
  return s;
}

static const char* _skip_value(const char* s, int32_t depth);

// Behind the colon
static const char* _skip_key(const char* s) {
  s = _skip_string(s);
  if (!s) {
    return NULL;
  }
  s = _skip_space(s);
  return *s == ':' ? _skip_space(s + 1) : NULL;
}

// An array or object
static const char* _skip_items(const char* s, int32_t depth) {
  bool is_object = *s == '{';
  char end = is_object ? '}' : ']';
  s = _skip_space(s + 1);
  if (*s == end) {
    return s + 1;
  }
  for (;;) {
    s = is_object ? _skip_key(s) : s;
    s = s ? _skip_value(s, depth + 1) : NULL;
    if (!s) {
      return NULL;
    }
    s = _skip_space(s);
    if (*s == end) {
      return s + 1;
    }
    if (*s != ',') {
      return NULL;
    }
    s = _skip_space(s + 1);
  }
}

static const char* _skip_value(const char* s, int32_t depth) {
  if (*s == '"') {
    return _skip_string(s);
  }
  if (*s == '{' || *s == '[') {
    return depth < MAX_DEPTH ? _skip_items(s, depth) : NULL;
  }
  const char* words[] = {"true", "false", "null"};
  for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
    if (strncmp(s, words[i], strlen(words[i])) == 0) {
      return s + strlen(words[i]);
    }
  }
  return _skip_number(s);
}

const char* json_end(Json value) { return _skip_value(value, 0); }

Json json_parse(const char* text) {
  Json value = _skip_space(text);
  const char* end = json_end(value);
  return end && _skip_space(end) == text + ustr_bytesize(text) ? value : NULL;
}

Json json_first(Json array) {
  if (!array || *array != '[') {
    return NULL;
  }
  Json first = _skip_space(array + 1);
  return *first == ']' ? NULL : first;
}

Json json_next(Json element) {
  const char* s = _skip_space(json_end(element));
  return *s == ',' ? _skip_space(s + 1) : NULL;
}

Json json_get(Json object, const char* key) {
  if (!object || *object != '{') {
    return NULL;
  }
  const char* s = _skip_space(object + 1);
  while (*s == '"') {
    char* name = json_string(s);
    bool is_found = darray_size(name) == strlen(key) && memcmp(name, key, strlen(key)) == 0;
    darray_del(name);
    Json value = _skip_key(s);
    if (is_found) {
      return value;
    }
    s = _skip_space(json_end(value));
    s = *s == ',' ? _skip_space(s + 1) : s;
  }
  return NULL;
}

const char* json_read_number(const char* s, int64_t* number) {
  bool is_negative = *s == '-';
  const char* digit = s + is_negative;
  if (!isdigit((uint8_t)*digit)) {
    return s;
  }
  int64_t value = 0;
  for (; isdigit((uint8_t)*digit); digit++) {
    value = value > INT32_MAX ? value : value * 10 + (*digit - '0');
  }
  *number = is_negative ? -value : value;
  return digit;
}

bool json_int(Json value, int32_t* result) {
  int64_t number;
  if (!value || json_read_number(value, &number) != json_end(value)) {
    return false;
  }
  *result = (int32_t)number;
  return number == *result;
}

static int32_t _hex4(const char* s) {
  int32_t value = 0;
  for (int32_t i = 0; i < 4; i++) {
    value = value * 16 + (isdigit((uint8_t)s[i]) ? s[i] - '0' : tolower((uint8_t)s[i]) - 'a' + 10);
  }
  return value;
}

// Behind `\u`. Half a surrogate pair is no codepoint, it becomes U+FFFD.
static const char* _read_unicode_escape(const char* s, int32_t* cp) {
  *cp = _hex4(s);
  s += 4;
  if (*cp < 0xd800 || *cp > 0xdfff) {
    return s;
  }
  if (*cp < 0xdc00 && s[0] == '\\' && s[1] == 'u') {
    int32_t low = _hex4(s + 2);
    if (low >= 0xdc00 && low <= 0xdfff) {
      *cp = 0x10000 + ((*cp - 0xd800) << 10) + (low - 0xdc00);
      return s + 6;
    }
  }
  *cp = 0xfffd;
  return s;
}

char* json_string(Json value) {
  if (!value || *value != '"') {
    return NULL;
  }
  char* result = darray_new(sizeof(char), (size_t)(json_end(value) - value)); // it is never shorter
  size_t size = 0;
  for (const char* s = value + 1; *s != '"';) {
    if (*s != '\\') {
      result[size++] = *s++;
    } else if (s[1] == 'u') {
      int32_t cp;
      s = _read_unicode_escape(s + 2, &cp);
      size += (size_t)ustr_encode_utf8(result + size, cp);
    } else {
      const char* letter = strchr("bfnrt", s[1]);
      result[size++] = letter ? "\b\f\n\r\t"[letter - "bfnrt"] : s[1];
      s += 2;
    }
  }
  return darray_grow(result, size);
}

// --- Write ---

void json_add(char** out, const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  int size = vsnprintf(NULL, 0, fmt, args);
  va_end(args);
  size_t at = darray_size(*out);
  *out = darray_grow(*out, at + (size_t)size + 1);
  va_start(args, fmt);
  vsnprintf(*out + at, (size_t)size + 1, fmt, args);
  va_end(args);
  *out = darray_grow(*out, at + (size_t)size); // without NUL
}

void json_add_string(char** out, const char* s, size_t size) {
  json_add(out, "\"");
  for (size_t i = 0; i < size; i++) {
    json_add(out, (uint8_t)s[i] < 0x20 ? "\\u%04x" : s[i] == '"' || s[i] == '\\' ? "\\%c" : "%c", (uint8_t)s[i]);
  }
  json_add(out, "\"");
}
