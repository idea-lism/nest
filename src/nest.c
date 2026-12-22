// specs/cli.md
#include "header_gen.h"
#include "post_process.h"
#include "ustr.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../build/nest_runtime.inc"

#define MAX_PREFIX_SIZE 64

[[noreturn]] static void _usage(void) {
  fputs("usage:\n"
        "  nest v <grammar.nest>              check a grammar\n"
        "  nest c <grammar.nest> -p <prefix>  write <prefix>.h\n",
        stderr);
  exit(2);
}

static bool _report(const char* path) {
  fprintf(stderr, "%s: %s\n", path, strerror(errno));
  return false;
}

static bool _load(ParseState* ps, const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) {
    return _report(path);
  }
  char* src = ustr_from_file(f); // reports its own errors
  fclose(f);
  if (!src) {
    return false;
  }
  bool ok = parse_nest(ps, src) && post_process(ps);
  ustr_del(src);
  if (!ok) {
    fprintf(stderr, "%s:%s\n", path, ps->error);
  }
  return ok;
}

static bool _check_prefix(const char* prefix) {
  size_t size = strlen(prefix);
  bool is_valid = isalpha((uint8_t)prefix[0]) && size <= MAX_PREFIX_SIZE;
  for (size_t i = 0; i < size; i++) {
    is_valid &= isalnum((uint8_t)prefix[i]) || prefix[i] == '_';
  }
  if (!is_valid) {
    fprintf(stderr, "prefix must be [a-zA-Z]\\w*, at most %d characters\n", MAX_PREFIX_SIZE);
    return false;
  }
  const char* reserved[] = {"parse", "ustr", "load", "lex", "ll", "tree"}; // names of the runtime
  for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++) {
    if (strcmp(prefix, reserved[i]) == 0) {
      fprintf(stderr, "prefix name preserved: %s\n", prefix);
      return false;
    }
  }
  return true;
}

static bool _write_header(ParseState* ps, const char* prefix) {
  char path[MAX_PREFIX_SIZE + 3];
  snprintf(path, sizeof(path), "%s.h", prefix);
  FILE* out = fopen(path, "wb");
  if (!out) {
    return _report(path);
  }
  header_gen(ps, prefix, (const char*)NEST_RUNTIME, out);
  bool has_failed = ferror(out);
  has_failed |= fclose(out) != 0;
  return has_failed ? _report(path) : true;
}

int main(int argc, char** argv) {
  if (argc < 3) {
    _usage();
  }
  const char* path = NULL;
  const char* prefix = NULL;
  for (int32_t i = 2; i < argc; i++) {
    if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
      prefix = argv[++i];
    } else if (strncmp(argv[i], "--prefix=", 9) == 0) {
      prefix = argv[i] + 9;
    } else if (argv[i][0] == '-' || path) {
      _usage();
    } else {
      path = argv[i];
    }
  }
  ParseState ps = {0};
  bool ok;
  if (strcmp(argv[1], "v") == 0 && path && !prefix) {
    ok = _load(&ps, path);
  } else if (strcmp(argv[1], "c") == 0 && path && prefix) {
    ok = _check_prefix(prefix) && _load(&ps, path) && _write_header(&ps, prefix);
  } else {
    _usage();
  }
  parse_state_free(&ps);
  return !ok;
}
