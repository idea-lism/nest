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

#define PP_RECURSIVE_TRIAL "the trial of scope %s can start itself again, nested ones may take exponential time"
// Then the scope gets this warning.
bool pp_is_recursive_trial(ParseState* ps, VpaScope* scope);

// Of a user hook: it has an %effect, or is used behind & or !.
bool pp_does_result_matter(ParseState* ps, int32_t hook_id);
// It does, but there is no %example.
bool pp_lacks_example(ParseState* ps, int32_t hook_id);
// The first such hook, 0 = none.
int32_t pp_hook_without_example(ParseState* ps);
