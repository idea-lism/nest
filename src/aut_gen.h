#pragma once

#include "aut.h"

#include <mir.h>

// Add a function to the current module that scans with one of the inputs: int64_t name(int64_t lexer, int64_t input).
//
// It reads as far as the automaton can move, and returns the action of the last accepting position, 0 = none.
// If every lookahead fails there, the actions of the empty match get their turn.
// The inputs share equal states.
// It imports:
//   int64_t lex_next(int64_t lexer)                      the next codepoint, negative at the end of input
//   void lex_accept(int64_t lexer)                       the match ends here, before that it is empty
//   int64_t lex_holds(int64_t lexer, int64_t action_id)  does the lookahead of a conditional action hold there?
//   int64_t lex_retreat(int64_t lexer)                   make the match empty, 0 if it already is
MIR_item_t aut_gen(MIR_context_t ctx, const AutInput* inputs, size_t input_size, const char* name);
