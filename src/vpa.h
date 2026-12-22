#pragma once

#include "re_ir.h"
#include "symtab.h"

#include <stdbool.h>
#include <stdint.h>

// builtin hook ids in the hooks symtab (start_num=1)
#define HOOK_ID_BEGIN 1
#define HOOK_ID_END 2
#define HOOK_ID_FAIL 3
#define HOOK_ID_BUILTIN_COUNT 4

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
  ReIr re;         // regexp predicate, NULL if hook_id is set
  int32_t hook_id; // user hook predicate, 0 = none
} VpaLookahead;

typedef struct {
  VpaUnitKind kind;

  // kind = VPA_RE
  ReIr re;                // a flattened regexp representation
  bool binary_mode;       // true if tagged with 'b' mode
  VpaLookahead lookahead; // always NONE on a scope leader

  // kind = VPA_CALL
  int32_t call_scope_id;

  // kind = VPA_MACRO_REF, expanded in post_process
  char* macro_name;

  // see the `action` rule in bootstrap.nest and numbering in parse.md
  VpaActionUnits action_units;

  int32_t source_line; // line in .nest file (for LLVM IR debug info), 0 = unknown
  int32_t source_col;
} VpaUnit;

// use `VpaUnits` when we mean a darray
typedef VpaUnit* VpaUnits;

typedef struct {
  int32_t scope_id; // scopes[scope_id - tokens_count]
  char* name;       // (owned)
  VpaUnit leader;
  VpaUnits children;
  bool is_macro; // parse-time: macro rule, removed after inlining
  bool has_parser;
  int32_t eof_action;  // action_id for VPA_EOF child, 0 = none
  int32_t source_line; // line in .nest file (for LLVM IR debug info), 0 = unknown
  int32_t source_col;
  bool visited; // post-process: orphan detection
} VpaScope;

typedef struct {
  int32_t hook_id;
  VpaActionUnits effects;
} EffectDecl;
typedef EffectDecl* EffectDecls;

typedef struct {
  VpaScope* scopes;
  EffectDecls effect_decls; // owned by ParseState
  Symtab tokens;            // owned by ParseState, can be used to lookup token name, start from 1
  Symtab hooks;             // owned by ParseState, can be used to lookup hook name, start from 0
  Symtab ignore_names;      // owned by ParseState, names of tokens to suppress from stream
  const char* source_file_name;
  ReFrags re_frags; // owned by ParseState, indexed by frag_id
} VpaGenInput;

// indexed by action id, entry 0 is the empty action
typedef struct {
  VpaActionUnits action_units; // not owned
  VpaLookahead lookahead;      // not owned
  int32_t begin_scope_id;      // target of .begin, -1 if none
} Action;
