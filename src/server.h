// specs/server.md
#pragma once

#include <stdbool.h>

// `nest s`: until the client says `exit`. False if it did so without `shutdown`. Malformed messages end the process.
// `bootstrap`: the source of specs/bootstrap.nest
bool server_run(const char* bootstrap);
