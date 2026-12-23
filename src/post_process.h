// specs/post_process.md
#pragma once

#include "parse.h"

// All passes in order. False on the first error, which goes to `ps->error`.
bool post_process(ParseState* ps);

bool pp_inline_macros(ParseState* ps);
bool pp_auto_tag_branches(ParseState* ps);
void pp_extract_prefixes(ParseState* ps);
bool pp_validate_ll_rules(ParseState* ps);
bool pp_check_ll1_conflicts(ParseState* ps);
bool pp_validate_vpa_scopes(ParseState* ps);
bool pp_match_scopes(ParseState* ps);
bool pp_check_examples(ParseState* ps);

// For a warning: a trial run of this scope can start itself again, so nested ones may take exponential time.
bool pp_is_recursive_trial(ParseState* ps, VpaScope* scope);

// A user hook whose result matters, but without an %example. 0 = none.
int32_t pp_hook_without_example(ParseState* ps);
