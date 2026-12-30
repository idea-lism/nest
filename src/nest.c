// specs/cli.md
#include "darray.h"
#include "header_gen.h"
#include "post_process.h"
#include "run.h"
#include "server.h"
#include "ustr.h"
#include "wasm_gen.h"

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
        "  nest v <grammar.nest>                          check a grammar\n"
        "  nest c <grammar.nest> -p <prefix> [-o <file>]  write <prefix>.h, or <file>\n"
        "  nest w <grammar.nest> -o <file>.mjs            write a JS module, and its types to <file>.d.mts\n"
        "  nest p <grammar.nest>                          parse stdin, print its tree\n"
        "  nest l <token_defs.txt> [-m i]                 split stdin into tokens, by one regexp per line\n"
        "  nest s                                         language server for .nest files, on stdin and stdout\n"
        "  nest h syntax                                  explain the syntax of grammars\n"
        "  nest h skill                                   avoid wrong and slow grammars, and solve hard cases\n"
        "  nest h usage                                   use the generated code\n"
        "v, c and w read the grammar from stdin if it is -, and -o - writes to stdout\n",
        stderr);
  exit(2);
}

static void _help(const char* topic) {
  if (strcmp(topic, "syntax") == 0) {
    printf("%s\n## The complete grammar of .nest files\n\n```nest\n%s```\n", (const char*)NEST_SYNTAX,
           (const char*)NEST_REFERENCE);
  } else if (strcmp(topic, "skill") == 0) {
    fputs((const char*)NEST_SKILL, stdout);
  } else if (strcmp(topic, "usage") == 0) {
    fputs((const char*)NEST_USAGE, stdout);
  } else {
    _usage();
  }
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
      fprintf(stderr, "%s:%d:%d: warning: " PP_RECURSIVE_TRIAL "\n", path, scope->source_line, scope->source_col,
              scope->name);
    }
  }
}

// NULL is stdin.
static bool _load(ParseState* ps, const char* path) {
  char* src = path ? _read_path(path) : _read_ustr(stdin, "stdin");
  path = path ? path : "stdin";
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

// "-" is stdout.
static FILE* _open_output(const char* path) {
  FILE* out = strcmp(path, "-") == 0 ? stdout : fopen(path, "wb");
  if (!out) {
    _report(path);
  }
  return out;
}

static bool _close_output(FILE* out, const char* path) {
  bool has_failed = ferror(out);
  has_failed |= fclose(out) != 0;
  return has_failed ? _report(path) : true;
}

// `path`: NULL is <prefix>.h
static bool _write_header(ParseState* ps, const char* prefix, const char* path) {
  char default_path[MAX_PREFIX_SIZE + 3];
  if (!path) {
    snprintf(default_path, sizeof(default_path), "%s.h", prefix);
    path = default_path;
  }
  FILE* out = _open_output(path);
  if (!out) {
    return false;
  }
  header_gen(ps, prefix, (const char*)NEST_RUNTIME, out);
  return _close_output(out, path);
}

// Where the "js" or "mjs" at the end of the path of a JS module is, NULL if there is none
static const char* _js_ending(const char* path) {
  const char* dot = strrchr(path, '.');
  return dot && (strcmp(dot, ".mjs") == 0 || strcmp(dot, ".js") == 0) ? dot + 1 : NULL;
}

static bool _check_js_path(const char* path) {
  bool ok = strcmp(path, "-") == 0 || _js_ending(path);
  if (!ok) {
    fprintf(stderr, "%s: the output is a JS module, name it .mjs or .js\n", path);
  }
  return ok;
}

// calc.d.mts for calc.mjs
static bool _write_types(ParseState* ps, const char* js_path) {
  const char* ending = _js_ending(js_path);
  char* path = darray_new(sizeof(char), strlen(js_path) + sizeof("d."));
  snprintf(path, darray_size(path), "%.*sd.%.*sts", (int)(ending - js_path), js_path, ending[0] == 'm', "m");
  FILE* out = _open_output(path);
  bool ok = out;
  if (out) {
    wasm_gen_types(ps, out);
    ok = _close_output(out, path);
  }
  darray_del(path);
  return ok;
}

static bool _write_js(ParseState* ps, const char* path) {
  FILE* out = _open_output(path);
  if (!out) {
    return false;
  }
  if (!wasm_gen(ps, out)) {
    return _report("temporary file");
  }
  return _close_output(out, path) && (strcmp(path, "-") == 0 || _write_types(ps, path));
}

// `nest p` can't run C hooks.
static bool _check_hooks(ParseState* ps, const char* path) {
  int32_t hook_id = pp_hook_without_example(ps);
  if (hook_id) {
    fprintf(stderr, "%s: hook .%s needs C code: add an %%example for it, or use nest c\n", path,
            symtab_get(&ps->vpa.hooks, hook_id));
  }
  return !hook_id;
}

// --- Input for `nest p` and `nest l` ---

static bool _parse_stdin(ParseState* ps) {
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
    _help(argv[2]);
    return !_close_output(stdout, "-");
  }
  if (argc == 2 && strcmp(argv[1], "s") == 0) {
    return !server_run((const char*)NEST_REFERENCE);
  }
  if (argc < 3) {
    _usage();
  }
  const char* command = argv[1];
  bool is_c = strcmp(command, "c") == 0;
  bool is_w = strcmp(command, "w") == 0;
  const char* path = NULL;
  const char* prefix = NULL;
  const char* mode = NULL;
  const char* output = NULL;
  for (int32_t i = 2; i < argc; i++) {
    const char* value;
    if ((value = _option(argc, argv, &i, "-p", "--prefix="))) {
      prefix = value;
    } else if ((value = _option(argc, argv, &i, "-m", "--mode="))) {
      mode = value;
    } else if ((value = _option(argc, argv, &i, "-o", "--output="))) {
      output = value;
    } else if ((argv[i][0] == '-' && argv[i][1]) || path) {
      _usage();
    } else {
      path = argv[i];
    }
  }
  if (!path || (prefix != NULL) != is_c || (output && !is_c && !is_w) || (is_w && !output) ||
      (mode && strcmp(command, "l") != 0) || (mode && strcmp(mode, "i") != 0)) {
    _usage();
  }
  if (strcmp(path, "-") == 0) {
    if (!is_c && !is_w && strcmp(command, "v") != 0) {
      _usage(); // stdin is the text
    }
    path = NULL;
  }
  if (strcmp(command, "l") == 0) {
    return !(_split_stdin(path, mode) && _close_output(stdout, "-"));
  }
  ParseState ps = {0};
  bool ok;
  if (strcmp(command, "v") == 0) {
    ok = _load(&ps, path);
  } else if (strcmp(command, "p") == 0) {
    ok = _load(&ps, path) && _check_hooks(&ps, path) && _parse_stdin(&ps) && _close_output(stdout, "-");
  } else if (is_c) {
    ok = _check_prefix(prefix) && _load(&ps, path) && _write_header(&ps, prefix, output);
  } else if (is_w) {
    ok = _check_js_path(output) && _load(&ps, path) && _write_js(&ps, output);
  } else {
    _usage();
  }
  parse_state_free(&ps);
  return !ok;
}
