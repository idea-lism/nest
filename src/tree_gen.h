#pragma once

#include "bitset.h"
#include "ll.h"
#include "symtab.h"

#include <stdio.h>

// Write the structs and getters of specs/tree.md. Names come from the symtabs that assigned the ids.
// `literals`: ids of the tokens written as "..." in the grammar.
void tree_gen_declarations(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, const char* prefix,
                           FILE* out);
void tree_gen_getters(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, const char* prefix, FILE* out);

// The same for JS, see specs/wasm.md: how to read each rule, as JSON, and the interface `Rules` in TypeScript.
void tree_gen_layouts(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, FILE* out);
void tree_gen_types(LlRules rules, Symtab* tokens, Symtab* tags, Bitset* literals, FILE* out);
