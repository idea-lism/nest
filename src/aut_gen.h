#pragma once

#include "aut.h"

#include <mir.h>

// Add a scanner to the current module: int64_t name(int64_t lexer).
//
// It reads as far as the automaton can move, and returns the action of the last accepting position, 0 = none.
// It imports:
//   int64_t lex_next(int64_t lexer)                      the next codepoint, negative at the end of input
//   void lex_accept(int64_t lexer)                       the match ends here, before that it is empty
//   int64_t lex_holds(int64_t lexer, int64_t action_id)  does the lookahead of a conditional action hold there?
//
// Call aut_optimize first.
MIR_item_t aut_gen(MIR_context_t ctx, Aut* a, const char* name);
