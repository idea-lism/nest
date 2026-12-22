// specs/post_process.md
#pragma once

#include "parse.h"

// All passes in order. False on the first error, which goes to `ps->error`.
bool post_process(ParseState* ps);

bool pp_inline_macros(ParseState* ps);
bool pp_auto_tag_branches(ParseState* ps);
bool pp_validate_ll_rules(ParseState* ps);
bool pp_check_ll1_conflicts(ParseState* ps);
bool pp_validate_vpa_scopes(ParseState* ps);
bool pp_match_scopes(ParseState* ps);
