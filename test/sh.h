#pragma once

#include "../vendor/subprocess.h"
#include "crlf.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char output[65536]; // of the last command

// Returns the exit code.
static int _sh(const char* script) {
  const char* command[] = {"sh", "-c", script, NULL};
  struct subprocess_s proc;
  assert(subprocess_create(command,
                           subprocess_option_inherit_environment | subprocess_option_search_user_path |
                               subprocess_option_combined_stdout_stderr,
                           &proc) == 0);
  size_t size = fread(output, 1, sizeof(output) - 1, subprocess_stdout(&proc));
  output[size] = '\0';
  crlf_to_lf(output);
  int exit_code;
  assert(subprocess_join(&proc, &exit_code) == 0);
  subprocess_destroy(&proc);
  return exit_code;
}

static void _expect_ok(const char* script) {
  if (_sh(script)) {
    printf("\n%s\n%s\n", script, output);
    exit(1);
  }
}
