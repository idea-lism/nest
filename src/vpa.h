#pragma once

#include "re_ir.h"
#include "symtab.h"

#include <stdbool.h>
#include <stdint.h>

// builtin hook ids in the hooks symtab (start_num=1)
#define HOOK_ID_BEGIN 1
#define HOOK_ID_END 2
#define HOOK_ID_FAIL 3
#define HOOK_ID_FIRST_USER 4 // and up

// action_unit_id > 0: maps to token_id
// action_unit_id < 0: maps to -hook_id
typedef int32_t* VpaActionUnits;

typedef enum {
  VPA_RE, // for literals, we have VpaUnit.re built from string, and action_units = { literal_tok_id }
  VPA_CALL,
  VPA_MACRO_REF,
  VPA_EOF, // matches end of input
} VpaUnitKind;

typedef enum {
  VPA_LOOKAHEAD_NONE,
  VPA_LOOKAHEAD_POSITIVE, // &
  VPA_LOOKAHEAD_NEGATIVE, // !
} VpaLookaheadKind;

typedef struct {
  VpaLookaheadKind kind;
  ReIr re;          // regexp predicate, or one of:
  int32_t hook_id;  // user hook predicate
  int32_t scope_id; // trial run
} VpaLookahead;

typedef struct {
  VpaUnitKind kind;

  // kind = VPA_RE
  ReIr re; // a flattened regexp representation
  VpaLookahead lookahead;

  // kind = VPA_CALL
  int32_t call_scope_id;

  // kind = VPA_MACRO_REF, expanded in post_process
  char* macro_name;

  // see the `action` rule in bootstrap.nest and numbering in parse.md
  VpaActionUnits action_units;

  int32_t source_line; // line in .nest file, 0 = unknown
  int32_t source_col;
} VpaUnit;

// use `VpaUnits` when we mean a darray
typedef VpaUnit* VpaUnits;

typedef struct {
  int32_t scope_id; // after the token ids, 0 for macros
  char* name;       // (owned)
  VpaUnit leader;
  VpaUnits children;
  bool is_macro; // parse-time: macro rule, removed after inlining
  bool has_parser;
  int32_t source_line; // line in .nest file, 0 = unknown
  int32_t source_col;
} VpaScope;
typedef VpaScope* VpaScopes;

typedef struct {
  int32_t hook_id;
  VpaActionUnits effects;
} EffectDecl;
typedef EffectDecl* EffectDecls;

#define MAX_EFFECT_SIZE 32 // the bits a hook returns

typedef struct {
  VpaScopes scopes;
  EffectDecls effect_decls; // owned by ParseState
  Symtab tokens;            // owned by ParseState, names without @, start from 1
  Symtab hooks;             // owned by ParseState, names without the dot, start from 1
  Symtab ignore_names;      // owned by ParseState, names of tokens to suppress from stream
  ReFrags re_frags;         // owned by ParseState, indexed by frag_id
} VpaGenInput;
