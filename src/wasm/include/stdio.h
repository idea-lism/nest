#pragma once

#include <stddef.h>

typedef struct FILE FILE;

#define stderr ((FILE*)1) // never read, but not NULL: clang checks that
#define SEEK_SET 0
#define SEEK_END 2

// Starts the message of the next abort(). Knows only %s, %d and %zu.
__attribute__((format(printf, 2, 3))) int fprintf(FILE* file, const char* format, ...);

// For ustr_from_file, which is not linked
int fseek(FILE* file, long offset, int origin);
long ftell(FILE* file);
size_t fread(void* buffer, size_t size, size_t count, FILE* file);
