// specs/cli.md
#include "darray.h"
#include "header_gen.h"
#include "post_process.h"
#include "run.h"
#include "ustr.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "../build/nest_reference.inc"
#include "../build/nest_runtime.inc"
#include "../build/nest_skill.inc"
#include "../build/nest_syntax.inc"
#include "../build/nest_usage.inc"

#define MAX_PREFIX_SIZE 64

[[noreturn]] static void _usage(void) {
  fputs("usage:\n"
        "  nest v <grammar.nest>              check a grammar\n"
        "  nest c <grammar.nest> -p <prefix>  write <prefix>.h\n"
        "  nest p <grammar.nest>              parse stdin, print its tree\n"
        "  nest l <token_defs.txt> [-m i]     split stdin into tokens, by one regexp per line\n"
        "  nest h syntax                      explain the syntax of grammars\n"
        "  nest h skill                       avoid wrong and slow grammars, and solve hard cases\n"
        "  nest h usage                       use the generated code\n"
        "  nest r                             print the grammar of grammars\n",
        stderr);
  exit(2);
}

static bool _help(const char* topic) {
  if (strcmp(topic, "syntax") == 0) {
    return printf("%s\n## The complete grammar of .nest files\n\n```nest\n%s```\n", (const char*)NEST_SYNTAX,
                  (const char*)NEST_REFERENCE) >= 0;
  }
  if (strcmp(topic, "skill") == 0) {
    return fputs((const char*)NEST_SKILL, stdout) >= 0;
  }
  if (strcmp(topic, "usage") == 0) {
    return fputs((const char*)NEST_USAGE, stdout) >= 0;
  }
  _usage();
}

static bool _report(const char* path) {
  fprintf(stderr, "%s: %s\n", path, strerror(errno));
  return false;
}

// The whole file, which may be a pipe, as a ustr. Reports errors.
static char* _read_ustr(FILE* f, const char* path) {
  char* bytes = darray_new(sizeof(char), 0);
  size_t size = 0;
  size_t read_size;
  do {
    bytes = darray_grow(bytes, size + 65536);
    read_size = fread(bytes + size, 1, 65536, f);
    size += read_size;
  } while (read_size && size <= INT32_MAX);
  char* text = NULL;
  size_t pos;
  if (ferror(f)) {
    _report(path);
  } else if (size > INT32_MAX) {
    fprintf(stderr, "%s: too large, at most 2 GiB are allowed\n", path);
  } else if (!(text = ustr_new(size, bytes))) {
    ustr_find_error(size, bytes, &pos);
    fprintf(stderr, "%s: invalid UTF-8 at byte %zu\n", path, pos);
  }
  darray_del(bytes);
  return text;
}

// The same by name
static char* _read_path(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) {
    _report(path);
    return NULL;
  }
  char* text = _read_ustr(f, path);
  fclose(f);
  return text;
}

static void _print_warnings(ParseState* ps, const char* path) {
  for (size_t i = 0; i < darray_size(ps->vpa.scopes); i++) {
    VpaScope* scope = &ps->vpa.scopes[i];
    if (pp_is_recursive_trial(ps, scope)) {
      fprintf(
          stderr,
          "%s:%d:%d: warning: the trial of scope %s can start itself again, nested ones may take exponential time\n",
          path, scope->source_line, scope->source_col, scope->name);
    }
  }
}

static bool _load(ParseState* ps, const char* path) {
  char* src = _read_path(path);
  if (!src) {
    return false;
  }
  bool ok = parse_nest(ps, src) && post_process(ps);
  ustr_del(src);
  if (ok) {
    _print_warnings(ps, path);
  } else {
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
      fprintf(stderr, "prefix name reserved: %s\n", prefix);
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

// --- Input for `nest p` and `nest l` ---

static bool _parse_stdin(ParseState* ps, const char* path) {
  int32_t hook_id = pp_hook_without_example(ps);
  if (hook_id) {
    fprintf(stderr, "%s: hook .%s needs C code: add an %%example for it, or use nest c\n", path,
            symtab_get(&ps->vpa.hooks, hook_id));
    return false;
  }
  char* text = _read_ustr(stdin, "stdin");
  bool ok = text && run_parser(ps, text);
  ustr_del(text);
  return ok;
}

// One regexp per line, empty lines don't count.
static TokenDefs _token_defs(ParseState* ps, const char* src, bool ignore_case) {
  TokenDefs token_defs = darray_new(sizeof(ReIr), 0);
  int32_t line = 1;
  for (const char* s = src; *s && !ps->error[0]; line++) {
    size_t size = strcspn(s, "\r\n");
    if (size) {
      char* regexp = ustr_new(size, s);
      darray_push(token_defs, parse_regexp(ps, regexp, line, ignore_case));
      ustr_del(regexp);
    }
    s += size + (s[size] == '\r');
    s += *s == '\n';
  }
  return token_defs;
}

static bool _split_stdin(const char* path, bool ignore_case) {
  char* src = _read_path(path);
  if (!src) {
    return false;
  }
  ParseState ps = {0};
  TokenDefs token_defs = _token_defs(&ps, src, ignore_case);
  ustr_del(src);
  char* text = NULL;
  if (ps.error[0]) {
    fprintf(stderr, "%s:%s\n", path, ps.error);
  } else {
    text = _read_ustr(stdin, "stdin");
  }
  bool ok = text && run_lexer(token_defs, text);
  ustr_del(text);
  for (size_t i = 0; i < darray_size(token_defs); i++) {
    re_ir_free(token_defs[i]);
  }
  darray_del(token_defs);
  return ok;
}

// The value of an option, NULL if argv[*i] is another argument
static const char* _option(int argc, char** argv, int32_t* i, const char* name, const char* long_name) {
  if (strcmp(argv[*i], name) == 0 && *i + 1 < argc) {
    return argv[++*i];
  }
  size_t size = strlen(long_name);
  return strncmp(argv[*i], long_name, size) == 0 ? argv[*i] + size : NULL;
}

int main(int argc, char** argv) {
#ifdef _WIN32 // \r\n stays what it is, or positions are wrong
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
  _setmode(_fileno(stderr), _O_BINARY);
#endif
  if (argc == 3 && strcmp(argv[1], "h") == 0) {
    return !_help(argv[2]);
  }
  if (argc == 2 && strcmp(argv[1], "r") == 0) {
    return fputs((const char*)NEST_REFERENCE, stdout) < 0;
  }
  if (argc < 3) {
    _usage();
  }
  const char* path = NULL;
  const char* prefix = NULL;
  const char* mode = NULL;
  for (int32_t i = 2; i < argc; i++) {
    const char* value;
    if ((value = _option(argc, argv, &i, "-p", "--prefix="))) {
      prefix = value;
    } else if ((value = _option(argc, argv, &i, "-m", "--mode="))) {
      mode = value;
    } else if (argv[i][0] == '-' || path) {
      _usage();
    } else {
      path = argv[i];
    }
  }
  const char* command = argv[1];
  if (!path || (prefix != NULL) != (strcmp(command, "c") == 0) || (mode && strcmp(command, "l") != 0) ||
      (mode && strcmp(mode, "i") != 0)) {
    _usage();
  }
  if (strcmp(command, "l") == 0) {
    return !_split_stdin(path, mode);
  }
  ParseState ps = {0};
  bool ok;
  if (strcmp(command, "v") == 0) {
    ok = _load(&ps, path);
  } else if (strcmp(command, "p") == 0) {
    ok = _load(&ps, path) && _parse_stdin(&ps, path);
  } else if (strcmp(command, "c") == 0) {
    ok = _check_prefix(prefix) && _load(&ps, path) && _write_header(&ps, prefix);
  } else {
    _usage();
  }
  parse_state_free(&ps);
  return !ok;
}
