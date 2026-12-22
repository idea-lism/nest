#pragma once

#include "bitset.h"
#include "ll.h"

#include <mir.h>

// Add `ll_expand` to the current module: LlCode.expand of ll_parser.h.
// `literals`: ids of the tokens written as "..." in the grammar.
MIR_item_t ll_gen(MIR_context_t ctx, LlTable* table, Bitset* literals);
