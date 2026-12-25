// JSON for specs/server.md
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Where a value starts, in a text that json_parse has accepted. NULL = there is none.
typedef const char* Json;

// `text` is a ustr. NULL if it is not a JSON value, or nested too deep.
Json json_parse(const char* text);

Json json_get(Json object, const char* key); // NULL if it is no object either
Json json_first(Json array);                 // of its elements, NULL if it is no array either
Json json_next(Json element);
const char* json_end(Json value);

bool json_int(Json value, int32_t* result); // false if it is no integer, or too large
char* json_string(Json value);              // a darray of UTF-8 without NUL at the end, NULL if it is no string

// Append to a darray of char.
__attribute__((format(printf, 2, 3))) void json_add(char** out, const char* fmt, ...);
void json_add_string(char** out, const char* s, size_t size); // UTF-8, with quotes
