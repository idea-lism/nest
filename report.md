# Spec & Code Review Report

Checklist: `specs/agents/review.md` (with `specs/agents/RULES.md` and `specs/agents/GOAL.md`)
Model: `magpie` / `cursor/gemini-4-neon@1m` (6 parallel `pi` agents)

## Spec Groups

1. **Core Data Structures & Utilities**: `xmalloc.md`, `darray.md`, `bitset.md`, `symtab.md`, `ustr.md`
2. **Automata & Regex Engine**: `aut.md`, `re.md`, `re_ir.md`
3. **VPA Lexer & Runtime**: `vpa.md`
4. **LL(1) Parser & Parse Tree**: `ll.md`, `tree.md`
5. **Grammar Frontend, Post-Processing & Bootstrap**: `parse.md`, `post_process.md`, `bootstrap.nest`
6. **Codegen, CLI, Build & End-to-End Tests**: `codegen.md`, `cli.md`, `building.md`, `example_test.md`

---

## Group 1: Core Data Structures & Utilities

**Reviewed:**
- `specs/xmalloc.md`, `src/xmalloc.h`, `src/xmalloc.c`, `test/test_xmalloc.c`
- `specs/darray.md`, `src/darray.h`, `src/darray.c`
- `specs/bitset.md`, `src/bitset.h`, `src/bitset.c`, `test/test_bitset.c`
- `specs/symtab.md`, `src/symtab.h`, `src/symtab.c`, `test/test_symtab.c`
- `specs/ustr.md`, `src/ustr.h`, `src/ustr.c`, `src/ustr_intern.h`, `src/ustr_neon.c`, `src/ustr_avx.c`, `src/ustr_naive.c`, `test/test_ustr.c`, `test/bench_ustr.c`

---

### 1. `xmalloc`

- **[MED] [Over-spec / Spec drift]** `specs/xmalloc.md:36-53` vs `src/xmalloc.c:10-25`:
  - Spec dictates internal hash-table structs (`Pointer`, `PointerBucket`, `PointerTracker`) and exact 65% resize threshold — implementation detail that leaks into spec.
  - `specs/xmalloc.md:45` is invalid C (`PointerBucket* next;` inside an anonymous `typedef struct { ... } PointerBucket;`), whereas `src/xmalloc.c:16-19` adds a struct tag.
  - `PointerTracker` in `specs/xmalloc.md:49-52` omits `size_t fill;` present in `src/xmalloc.c:23`.

- **[MED] [Tests]** `test/test_xmalloc.c`:
  - Primary contract ("abort on OOM with call-site message") and non-`XMALLOC_TRACE` wrappers (`src/xmalloc.h:7-32`) are untested (all child programs compile with `-DXMALLOC_TRACE` and never trigger OOM).
  - Traced `darray_concat`, `darray_insert`, and `darray_grow2` are untested; only `darray_new`/`darray_del`/`darray_push` are covered.

- **[LOW] [Clean code]** Dead code & unused includes:
  - `src/xmalloc.c:8`: `#include <string.h>` is unused.
  - `test/test_xmalloc.c:1`: `#include "../src/xmalloc.h"` is unused in the test binary itself (uses raw `malloc`/`realloc`/`free`).
  - `test/test_xmalloc.c:87-96`: `_count_str` is marked `__attribute__((unused))` and never called.
  - `test/test_xmalloc.c:227,292`: Stale comments reference open-addressing `"probe limit=4"` / `"stress probe slots"`, but `src/xmalloc.c` uses chaining.

- **[LOW] [Idiomatic C / Clean code]** `test/test_xmalloc.c:23-39`:
  - One-time wrapper `_build_dir(void)` + `char src_path[256], bin_path[256]` + `snprintf` instead of constant string literal juxtaposition (`BUILD_DIR "/test_xmalloc_prog.c"`), unlike every other test file (`test_codegen.c`, `test_vpa_gen.c`, etc.). Also invokes `sh -c` via `snprintf` instead of direct `subprocess_create` argv.

---

### 2. `darray`

- **[HIGH] [Spec drift]** `specs/darray.md:39,49-50` vs `src/darray.c:71-75,155-159`:
  - Spec: `"concat returns the non-NULL side"` and `"Asserts equal elem_size; at least one may be NULL."`
  - Impl:
    ```c
    assert(a != b);
    if (!a || !b) {
      return a;
    }
    ```
    1. `darray_concat(NULL, b)` returns `NULL` (`a`), not `b`.
    2. `darray_concat(NULL, NULL)` aborts on `assert(a != b)` (and `a != b` is undocumented in `specs/darray.md`, only noted in `src/darray.h:15`).

- **[HIGH] [Spec drift]** `specs/darray.md:41-42` vs `src/darray.c:31-54,122-145`:
  - `darray_grow2_` / `darray_grow2_traced` fail to zero-fill newly exposed space after a shrink-then-realloc-grow.
  - On the `XREALLOC` branch (`src/darray.c:52,143`), `memset((char*)(h + 1) + old_cap, 0, new_byte_cap - old_cap)` only zeroes `[old_cap .. new_byte_cap)`, leaving `[old_elem_count * elem_size .. old_cap)` with stale non-zero bytes from before a shrink (e.g. `symtab_intern_f` shrinks via `darray_grow(st->buf, off)`).

- **[HIGH] [Tests]** Missing unit tests for `darray`:
  - No `test/test_darray.c` exists. Only 3 leak-tracking tests live in `test/test_xmalloc.c`.
  - `darray_new`, `darray_grow`, `darray_grow2`, `darray_concat` (including NULL args), `darray_insert`, `darray_size(NULL)`, and `darray_del(NULL)` have zero dedicated unit tests — which directly allowed the `darray_concat` and `darray_grow2` bugs above to ship unnoticed.

- **[MED] [Clean code]** `src/darray.c:15-184`:
  - All 6 functions (~85 lines) are copy-pasted verbatim between the untraced functions (`15-99`) and `#ifdef XMALLOC_TRACE` (`103-184`).
  - Worse, when `XMALLOC_TRACE` is defined, the untraced `darray_*_` functions are still compiled (with `XMALLOC`/`XREALLOC`/`XFREE` expanding to traced calls with `"darray_new_"` as caller) and completely dead. Unifying via `#else` or internal helpers eliminates both duplication and dead code.

- **[MED] [Spec drift]** `specs/darray.md:52` vs `src/darray.c:89-99,173-183`:
  - Spec states `pos <= size` for `darray_insert`, but impl lacks `assert(pos <= n)`; `pos > n` underflows `(n - pos) * es` into `memmove`.

- **[LOW] [Clean code]** `src/darray.h:9,24,31`:
  - `darray_grow2` has zero callers outside `src/darray.c` (untested and unused externally).

- **[LOW] [Idiomatic C]** `src/darray.h:48-53`:
  - `darray_push(arr, elem)` binds local `size_t _n`, which shadows an outer `_n` if passed as `elem` (`darray_push(arr, _n)`).
  - `src/darray.c:16,38,45-48`: `uint32_t needed = (uint32_t)(cap * h->elem_size)` silently truncates `size_t`, and `while (new_byte_cap < needed) new_byte_cap *= 2` wraps to 0 and infinite-loops if `needed > 0x80000000u`.

---

### 3. `bitset`

- **[HIGH] [Tests]** `test/test_bitset.c`:
  - `bitset_or_into` and `bitset_equal` have **zero tests** in `test/test_bitset.c` (including the spec's key invariant `"Same logical bits, regardless of allocated capacity"` at `specs/bitset.md:25`).
  - `bitset_del(NULL)`, `bitset_add_bit` idempotency, and `bitset_or`/`bitset_and` with one empty operand are also untested.

- **[MED] [Idiomatic C / Naming]** `src/bitset.c:8`:
  - `struct Bitset` uses `uint32_t n_chunks;` (and locals `new_n`, `max_n`, `min_n` at lines 18, 57, 82, 96). Directly violates `specs/agents/review.md` & `RULES.md` forbidding `n_*` names (`chunk_size` preferred).

- **[LOW] [Clean code]** `src/bitset.h:11,13`, `src/bitset.c:40-46,56-70`:
  - `bitset_or` and `bitset_clear_bit` have zero callers in `src/` (only called in `test/test_bitset.c`), conflicting with `specs/bitset.md:29` (`"Add more operations only when automata construction needs them."`).

---

### 4. `symtab`

- **[HIGH] [Spec drift]** `specs/symtab.md:38-39` vs `src/symtab.c:33-40`:
  - `symtab_find_f` formats into a fixed `char buf[256]`, silently truncating any key `>= 256` bytes. `symtab_intern_f` (`src/symtab.c:55-73`) dynamically sizes via `vsnprintf(NULL, 0, ...)`, so strings interned via `symtab_intern_f` cannot be found (or falsely match a 255-byte prefix) with `symtab_find_f`. Spec specifies no length cap.

- **[HIGH] [Tests]** `test/test_symtab.c`:
  - `symtab_intern_f` (including its `buf` shrink-rollback on duplicate at `src/symtab.c:68-70`) and `symtab_find_f` have **zero tests** in `test/test_symtab.c`.

- **[LOW] [Clean code]** `src/symtab.h:18`, `src/symtab.c:33-40`:
  - `symtab_find_f` has zero callers anywhere in `src/` or `test/`.
  - `test/test_symtab.c:16-30`: `test_init_free` and `test_init_fn` are near-duplicates.

- **[LOW] [Idiomatic C]** `src/symtab.c:27,58`:
  - `src/symtab.c:27`: `return i + st->start_num;` implicitly narrows `size_t` to `int32_t` (unlike lines 52 & 72).
  - `src/symtab.c:58`: uses `int len` instead of `int32_t` (`RULES.md`: use stdint).

---

### 5. `ustr`

- **[HIGH] [Tests]** `test/test_ustr.c` fails to cover major spec functions and SIMD error paths:
  - `ustr_from_file` (`specs/ustr.md:29`): **zero tests** in `test/test_ustr.c`.
  - `ustr_encode_utf8` (`specs/ustr.md:70`): **zero tests** in `test/test_ustr.c`.
  - `specs/ustr.md:94` requires `"invalid UTF-8 at every boundary (overlong, surrogate, truncated 2/3/4-byte, >0x10FFFF, F5/FE/FF), ... and SIMD/scalar consistency"`:
    - Missing overlong 3-byte (`E0 80 80`, `E0 9F BF`) and overlong 4-byte (`F0 80 80 80`, `F0 8F BF BF`) tests.
    - Every invalid-UTF-8 test (`test/test_ustr.c:83-135`) is 1–4 bytes long, so **none execute the NEON 16-byte or AVX2 32-byte SIMD validation loops** — all SIMD invalid-rejection paths in `src/ustr_neon.c` and `src/ustr_avx.c` (including cross-chunk straddling errors) are completely untested.
    - `test_scalar_neon_consistency` (`test/test_ustr.c:482-496`) only tests one 30-byte valid string (misses AVX2's 32-byte loop entirely, tests no invalid inputs, and tests no chunk-boundary straddling).

- **[HIGH] [Spec drift]** `src/ustr.c:234-255`:
  - `ustr_iter_seek(it, cp_offset)` corrupts iterator state on negative `cp_offset` when within 64 codepoints of `it->cp_index`: `cp_offset + 64 > it->cp_index && cp_offset < it->cp_index` enters the close-backtrack loop, hits `byte_pos == 0` with `delta > 0`, and sets `it->byte_index = 0; it->cp_index = cp_offset;` (negative!) without asserting. Calling `ustr_iter_seek` with the same negative offset when `it->cp_index >= 64` takes the `else` branch (`ustr_iter_init`) and aborts on `assert`.

- **[MED] [Defensive code]** `src/ustr.c:88-91,125-129`:
  - Unreachable `if (!heap)` checks after `XCALLOC(1, _alloc_size(size))` in both `ustr_new` and `ustr_from_file`. `_alloc_size(size) >= 5` and `XCALLOC` aborts on OOM, so `heap` can never be `NULL`.

- **[MED] [Spec drift]** `specs/ustr.md:56-68` vs `src/ustr.c:295-300,328-340`:
  - `ustr_slice` and `ustr_slice_bytes` implement negative indexing and out-of-range clamping (`_from_start`), which `specs/ustr.md` never specifies.
  - Because `ustr_slice_cp` delegates to `ustr_slice_bytes(s, cp_offset, cp_offset + 1)` (`src/ustr.c:296`), `cp_offset == -1` becomes `(-1, 0)` which evaluates to `(cp_size - 1, 0)` -> empty string instead of the last codepoint, whereas `cp_offset == -2` returns the second-to-last codepoint.
  - `ustr_from_file` (`src/ustr.c:106-148`) writes diagnostics to `stderr`, undocumented in `specs/ustr.md:27-29`.

- **[LOW] [Clean code]** Dead link dependency & duplication:
  - `config.in.rb:46` links `src/ustr_naive.c` into `test_ustr`, but `test/test_ustr.c` never calls `ustr_size_naive` or `ustr_slice_naive` (only `test/bench_ustr.c` uses them).
  - `src/ustr_neon.c:8-71,159-189` and `src/ustr_avx.c:8-74,190-220` duplicate identical lookup tables, error bit macros, and scalar tail-backup logic.
  - `src/ustr.c:95`: `ustr_new(0, NULL)` passes `NULL` to `memcpy(s, data, 0)` (UB under UBSan).

- **[LOW] [Idiomatic C / Naming]** `src/ustr_intern.h:5,7`, `src/ustr.c:42,58,191`, `test/bench_ustr.c:55,76-83,186`:
  - `ustr_validate` / `ustr_validate_scalar` return `int` and `_marks_nth_cp` uses `int pop` instead of `int32_t` (`RULES.md`: use stdint).
  - `test/bench_ustr.c:55` defines snake_case typedef `validate_fn` instead of CamelCase (`ValidateFn`), uses `int nsizes` instead of `size_t`/`int32_t`, and hardcodes `"neon"` in output even on AVX2/scalar builds.

---

## Group 2: Automata & Regex Engine

**Specs reviewed:** `specs/aut.md`, `specs/re.md`, `specs/re_ir.md`
**Files reviewed:** `src/aut.h`, `src/aut_intern.h`, `src/aut.c`, `src/aut_gen.h`, `src/aut_gen.c`, `test/test_aut.c`, `test/test_aut_gen.c`, `test/aut_gen_runtime.h`, `src/re.h`, `src/re.c`, `test/test_re.c`, `src/re_ir.h`, `src/re_ir.c`, `test/test_re_ir.c`

---

### 1. `aut` & `aut_gen`

- **[HIGH] [Spec drift / Correctness] Empty `Aut` causes OOB heap write in `aut_dfa_nstates` and OOB read / state aliasing in `aut_merge`** (`src/aut.c:13,290-316,415-428,453-474`)
  - `specs/aut.md` states `Initial state is 0`, but `aut_new()` sets `a->max_state = -1` (`aut.c:13`).
  - Calling `aut_dfa_nstates(aut_new())` invokes `_determinize(a)` without checking `max_state >= 0`: `state_size = (size_t)(-1) + 1 = 0`, then `_see(&d, &states, 0)` writes OOB to `d->is_seen[0]` and `_close` reads OOB from `d->eps_starts[1]` / `d->accepts[0]`.
  - Calling `aut_optimize(aut_new())` skips `_determinize` and leaves `dfa_state_size == 0`. Passing that optimized empty `Aut` to `aut_merge`:
    - if it is the last/only input: `merged.starts[i].state = first == all->dfa_state_size`, causing OOB read `classes[first]` at `aut.c:470`;
    - if followed by a non-empty input: `all->dfa_state_size += 0`, so `inputs[i]` silently aliases `inputs[i + 1]`'s start state.
  - Initializing `max_state = 0` (so an empty automaton has 1 dead DFA state) fixes all three.

- **[LOW] [Spec drift / Edge case] `INT32_MIN + 1` and `INT32_MAX` codepoint edge cases in `aut_gen`** (`src/aut_gen.c:99-121`)
  - `specs/aut.md` allows `int32_t` codepoints without clamping to `[0, 0x10FFFF]`.
  - At `aut_gen.c:100-103`, `last = INT32_MIN`; if `t->cp_start == INT32_MIN + 1`, `t->cp_start > last + 1` is false, so `INT32_MIN` falls into `t`'s edge instead of `g->done`.
  - If `t->cp_end == INT32_MAX`, `aut_gen.c:107` appends a second `{INT32_MAX, g->done}` after `{INT32_MAX, edge}`, causing `_differences` (`aut_gen.c:115-120`) to advance `j` past the end of `b` (OOB read). (Not reachable for Unicode `[0, 0x10FFFF]`.)

- **[LOW] [Clean code] Dead `DebugInfo` plumbing and unread `NfaTrans.line`/`col`** (`src/aut.h:15-18`, `src/aut_intern.h:14-15`, `src/aut.c:44-45`, `specs/aut.md`, `specs/re.md`)
  - `DebugInfo` is passed through `re_append_*` -> `aut_transition` and stored into `NfaTrans.line`/`.col`, but never read anywhere in the repository.

- **[LOW] [Idiomatic C / Naming] Stale param name, `nstates`, `int` bool, missing plural darray typedefs, unused includes**
  - `src/aut.h:28-34`: parameter named `Aut* dfa` instead of spec's `Aut* a` (`aut.c` uses `a`).
  - `src/aut.h:34` & `specs/aut.md`: `aut_dfa_nstates` uses `nstates` instead of `*_size` (contrast `aut_intern.h:43` `dfa_state_size`).
  - `src/aut_intern.h:47`: `int optimized;` instead of `bool optimized;`.
  - `src/aut_intern.h:39-44,62`, `src/aut.c:171,174,186,250,311,341`: darray fields/vars (`nfa_trans`, `eps_trans`, `nfa_actions`, `conditional_actions`, `dfa_trans`, `starts`, `set_accepts`, `accepts`, `moves`) lack plural typedefs (`conditional_actions` could reuse `Numbers` defined at `aut_intern.h:51`).
  - `src/aut.h:3`: `#include <stdbool.h>` is unused in `aut.h` itself (`aut_intern.h`/`aut.c` depend on it transitively).
  - `test/aut_gen_runtime.h:5`: `#include <stdio.h>` is unused; `test/test_aut_gen.c:10-11`: `#include <stdlib.h>` and `#include <string.h>` are unused (while `test_aut_gen.c` uses `stdio.h` only transitively via `aut_gen_runtime.h`).

- **[LOW] [Tests] Minor coverage gaps in `test_aut.c` and `test_aut_gen.c`** (`test/test_aut.c`, `test/test_aut_gen.c`)
  - `test_aut.c` and `test_aut_gen.c` are overall strong (property/fuzz testing against independent reference matchers + JIT/C equivalence).
  - `test_aut.c` does not test empty `Aut` (`aut_dfa_nstates`/`aut_optimize`/`aut_merge` — hiding the `max_state == -1` bug), `aut_action(a, state, 0)`, explicit adjacent-range coalescing, or non-ASCII codepoints (`_dfa_match` uses `const char*`).
  - `test_aut_gen.c` never asserts the return value of `scan` when `AutInput.action_ids == NULL` (`test_no_extra_reads` ignores the return value).

---

### 2. `re`

- **[HIGH] [Correctness / Memory safety] `re_range_ic` mutates `range->ivs` while iterating by index: skips intervals and reads heap OOB** (`src/re.c:86-103`)
  ```c
  int32_t n = (int32_t)darray_size(range->ivs);
  for (int32_t i = 0; i < n; i++) {
    int32_t lo = range->ivs[i].start;
    int32_t hi = range->ivs[i].end;
    if (lo <= 'z' && hi >= 'a') { ... re_range_add(range, clo, chi); }
    if (lo <= 'Z' && hi >= 'A') { ... re_range_add(range, clo, chi); }
  }
  ```
  - **Skipped intervals:** For `/[ac]/i` (`ivs = [['a','a'], ['c','c']]`, `n = 2`), `i = 0` inserts `['A','A']` at index `0`, shifting `['a','a']` to index `1` and `['c','c']` to index `2`. `i = 1` revisits `['a','a']`, loop ends, and `'C'` is never added. Same bug affects negated classes like `/[^ac]/i` (still matches `'C'`).
  - **Heap OOB read:** If `ivs = [['A','A'], ['C','C'], ['a','c'], ['z','z']]` (`n = 4`), at `i = 2` adding `['A','C']` merges `[0]` and `[1]`, shrinking `darray_size(range->ivs)` from `4` to `3`; then `i = 3` reads `range->ivs[3]` out of bounds (and skips `['z','z']` now at index `2`).

- **[HIGH] [Tests] `test/test_re.c` leaves most of `re.h` completely untested** (`test/test_re.c:1-204`)
  - Only tests `re_new/del`, `re_range_new/del`, `re_range_add`, and `re_range_neg`.
  - Zero tests for `re_range_ic` (which hid the bug above — note `AGENTS.md` inaccurately claims `test_re.c` tests ignore-case), `re_append_ch`, `re_append_ch_ic`, `re_append_range`, all five `re_append_group_*`, `re_c_escape`, `re_hex_to_codepoint`, `re_lparen`, `re_fork`, `re_rparen`, `re_loop_back`, `re_action`, and `re_cur_state`.

- **[MED] [Spec drift] `re_c_escape` accepts `'0'` contrary to `specs/re.md`** (`src/re.c:229-230`, `specs/re.md`)
  - `specs/re.md` specifies `\\[bfnrtv] -> codepoint, -1 if unknown` (matching `src/parse.c:315`), but `re_c_escape` also maps `'0'` -> `'\0'`.

- **[MED] [Correctness] `re_append_range` asserts non-empty range, crashing debug builds on negated full classes** (`src/re.c:183-184`)
  - `re_range_neg` produces an empty `range->ivs` when negating `[0, 0x10FFFF]` (tested by `test_range_neg_full`), e.g. `/[^.\n]/` or `/[^\{0}-\{10FFFF}]/`. Passing that to `re_append_range` aborts on `assert(darray_size(range->ivs) > 0)` (in release builds it safely allocates an unreachable state).

- **[LOW] [Correctness] `re_hex_to_codepoint` silently treats non-hex chars as `0`** (`src/re.c:239-256`)
  - Characters outside `[0-9a-fA-F]` fall through the `if/else if` chain, leaving the shifted low nibble as `0` instead of returning `-1` or failing.

- **[LOW] [Spec inconsistency] Negative sentinel codepoints in `specs/re.md` conflict with EOF removal & `aut_gen`** (`specs/re.md`, `specs/aut.md`)
  - `specs/re.md` comments `Negative codepoints are allowed for internal sentinels` on `re_append_ch`, while the bottom of `specs/re.md` notes regexps don't handle EOF/boundaries and `aut_gen` uses negative `lex_next` return values (`-1`) for EOF.

- **[LOW] [Clean code] Unused public function `re_cur_state`** (`src/re.h:46`, `src/re.c:305-308`, `specs/re.md`)
  - Zero callers anywhere in `src/` or `test/`.

- **[LOW] [Idiomatic C] Missing plural typedefs for darrays** (`src/re.h:16`, `src/re.c:61,113,119`)
  - `ReInterval* ivs`, `ReInterval* gaps`, `int32_t* branch_ends`, `GroupFrame* stack` are darrays without plural typedefs.

---

### 3. `re_ir`

- **[HIGH] [Tests] `test/test_re_ir.c` never tests `re_ir_exec`, omits spec-mandated tests, and contains stub-passable tests** (`test/test_re_ir.c:212-458`)
  - **`re_ir_exec` has zero test coverage** in `test_re_ir.c`.
  - **Missing spec-required test:** `specs/re_ir.md` explicitly requires testing all ops and negated char class matching (`/[^abc]/` matches `"xyz"`, not `"xyzabc"`); completely absent.
  - **Trivial emit-only tests:** 9 tests (`test_range_sequence`..`test_ignore_case`, `test/test_re_ir.c:212-322`) only call `re_ir_emit` and assert array size / enum tags without executing or validating anything.
  - **Stub-passable validation tests:** 7 tests (`test_validate_ok_single_ch`..`test_validate_null_ir`, `test/test_re_ir.c:324-398`) pass IR with zero `RE_IR_FRAG_REF` ops; a stub `re_ir_validate` unconditionally returning `RE_IR_OK` passes all 7. Line 543 retains stale comment `// Validate (structural checks)`.
  - **Missing assertions:** `test_validate_frag_mutual_recursion` (`442-458`) sets `line=7, col=2` on the recursive ref but never asserts `res.frag_id`, `res.line`, or `res.col`; `test_validate_frag_recursion` (`426-439`) never asserts `res.frag_id`; `test_clone_preserves_ops` (`108-123`) never asserts `line`/`col`; `re_ir_clone(NULL)` and missing-frag edge cases (negative `frag_id`, NULL slot, empty `ReIr` slot) are untested.

- **[MED] [Spec drift] `ReIrValidateResult` uses `int` instead of `int32_t`** (`src/re_ir.h:49-54`, `specs/re_ir.md`)
  - `src/re_ir.h` declares `int frag_id, line, col;`, drifting from `specs/re_ir.md` (`int32_t`) and violating `RULES.md` (`use stdint`).

- **[MED] [Spec drift] `re_ir_validate` treats empty (0-op) `frags[frag_id]` as valid** (`src/re_ir.c:61`, `specs/re_ir.md`)
  - Spec & `re_ir.h:45` state `RE_IR_ERR_MISSING_FRAG_ID // frags size too small or frags[frag_id] is empty`, but `_validate_frag_ref` only checks `!ctx->frags[frag_id]` (NULL), not `darray_size(ctx->frags[frag_id]) == 0`.

- **[MED] [Spec drift / Defensive code] Silent no-ops and broken range handling in `re_ir_exec`** (`src/re_ir.c:137-191`)
  - `RE_IR_APPEND_GROUP_S/W/D/H/DOT`, `RE_IR_RANGE_NEG`, and `RE_IR_RANGE_IC` are guarded by `if (range)` (`re_ir.c:137-146,161-185`): when `range == NULL` they silently do nothing instead of working standalone (spec does not say groups require `RANGE_BEGIN..END`) or failing fast (`assert(range)`), while `RE_IR_RANGE_END` (`132-135`) dereferences `range` without checking.
  - `RE_IR_APPEND_C_ESCAPE` and `RE_IR_APPEND_HEX` (`186-191`) ignore `range` (corrupting the NFA if emitted inside a range), ignore `op->end` (spec says `start/end = codepoint`), and don't check `re_c_escape` returning `-1`.
  - Unclosed or nested `RE_IR_RANGE_BEGIN` leaks `range`.

- **[LOW] [Clean code] Dead opcodes, dead functions, one-time helper, unused/duplicate includes** (`src/re_ir.h`, `src/re_ir.c`, `specs/re_ir.md`)
  - Zero production callers in `src/` for `RE_IR_APPEND_C_ESCAPE`, `RE_IR_APPEND_HEX`, `RE_IR_ACTION` (`re_ir.h:19-20,25`), `re_ir_emit_ch` (`re_ir.h:64`), and `re_ir_build_literal` (`re_ir.h:67`) — remnants from before `parse.c` resolved escapes/hex at lex time.
  - `_exec_frag_ref` (`re_ir.c:115-118`) is a 3-line one-time wrapper for `_exec_ir(ctx, ctx->frags[op->start])`.
  - Unused/duplicate includes: `src/re_ir.c:3` (`"re.h"`, already in `re_ir.h`), `src/re_ir.c:6` (`<stdbool.h>`), `src/re_ir.c:7` (`<stdlib.h>`), `test/test_re_ir.c:6` (`<string.h>`).

- **[LOW] [Defensive code] Redundant checks in `src/re_ir.c`** (`src/re_ir.c:38-41,101`)
  - `re_ir.c:38-41`: `if (cp < 0) break;` inside `for (int32_t i = 0; i < size; i++)` over a valid `ustr` of `size` codepoints is redundant.
  - `re_ir.c:101`: `if (ir && darray_size(ir) > 0)` is redundant since `_validate_ir` uses `darray_size(ir)` (which returns `0` for `NULL`), and `ref_stack` is still needlessly allocated/freed before that check.

- **[LOW] [Idiomatic C / Naming] `n_frags` violates naming rule; missing plural typedef** (`src/re_ir.c:52,60`)
  - `src/re_ir.c:60`: `int32_t n_frags` violates `review.md`/`RULES.md` (`frag_size`).
  - `src/re_ir.c:52`: `int32_t* ref_stack` is a darray without a plural typedef.

---

### Summary of Checklist Items With No Issues Found

- **Constant string concat, format strings, tri-stars (`***`), branch flattening:** Clean across all Group 2 files.

---

## Group 3: VPA Lexer & Runtime

**Reviewed:**
- Spec: `specs/vpa.md`
- Implementation: `src/vpa.h`, `src/vpa_gen.h`, `src/vpa_gen.c`, `src/lexer.h`, `src/lexer.c`
- Tests: `test/test_vpa_gen.c`, `test/vpa_gen_runtime.h`, `test/vpa_grammar.h`, `test/test_lexer.c`

---

### 1. Spec-driven

- **`[MED]` `[Spec drift / Spec consistency]` Greedy priority contradicts shared action IDs** — `specs/vpa.md:83-85` vs `specs/vpa.md:115-117`, `src/vpa_gen.c:98-115`
  - Spec says equal actions share a global action ID across scopes (`vpa.md:84-85`), then says *"Of the actions accepting there, the smallest id whose lookahead holds wins"* (`vpa.md:116-117`). If two scopes declare shared actions in opposite line orders, smallest global action ID would invert line order.
  - Implementation (`src/vpa_gen.c:98-115`) rightly assigns per-scope 1-based line indices in `Aut` and maps them to global action IDs via `action_ids`, so the **first matching line in the scope** wins, not the smallest global action ID. Spec should state first line in scope wins.

- **`[MED]` `[Spec consistency]` Entry 0 misdescribed as "the empty action"** — `specs/vpa.md:84-85,113,218`, `src/vpa.h:91`, `src/vpa_gen.c:74`
  - `specs/vpa.md:85` and `src/vpa.h:91` state *"entry 0 is the empty action"*, while `vpa.md:113` defines an empty action as a valid matching action that consumes input and commits progress, and `vpa.md:218` defines `0 = none` (no match).
  - In `src/vpa_gen.c:74` (`for (size_t i = 1; ...)`), entry 0 is a sentinel for "no action", never returned by `_add_action`; a real empty action gets `action_id >= 1`.

- **`[MED]` `[Over-spec / Clean code]` Internal `vpa_gen` state leaked into input contract (`Action`, `VpaScope.eof_action`)** — `specs/vpa.md:62,86-92`, `src/vpa.h:70,91-96`, `src/vpa_gen.c:104,195`
  - `Action` is used **only** privately inside `src/vpa_gen.c`, yet is exposed in public header `src/vpa.h:91-96` (without a `Vpa` prefix) and specified as a C struct in `specs/vpa.md:86-92` despite `vpa.md:10` scoping the spec to input contract and semantics.
  - `VpaScope.eof_action` (`specs/vpa.md:62`, `src/vpa.h:70`) is never set or read outside `vpa_gen.c:104,195`. Because action IDs don't exist until `vpa_gen` builds its internal action table, `vpa_gen` mutates its caller-owned `VpaGenInput*` as scratch storage (and does not reset `eof_action` to 0 if a scope has no `VPA_EOF`). It belongs in `Gen`, not `VpaScope`.

- **`[MED]` `[Spec drift / Bug]` Unbounded `%effect` bitmask & sign-extension hazard** — `specs/vpa.md:106-108`, `src/vpa_gen.c:278-286`, `src/lexer.c:190-193`
  - `lex_hook` sign-extends the user hook's `int32_t` return value to `int64_t`. `_user_hook` validates declared bits with `~((INT64_C(1) << effect_size) - 1)` (`src/vpa_gen.c:280`).
  - No pass (`parse.c`, `post_process.c`) caps `effect_size`, and `vpa.md` specifies no bit limit: for `effect_size == 32` with bit 31 set, sign-extension sets bits 32..63 and falsely triggers `lex_undeclared`; for `effect_size >= 63`, `INT64_C(1) << effect_size` is signed left-shift UB.

- **`[LOW]` `[Spec drift]` Public `vpa_main_scope_id` missing from spec** — `src/vpa_gen.h:18`, `specs/vpa.md:216-225`
  - `int32_t vpa_main_scope_id(VpaGenInput* input)` is exported in `src/vpa_gen.h:18` (used by `header_gen.c` and `run.c`) but omitted from `specs/vpa.md`.

- **`[LOW]` `[Over-spec]` Internal `lex_try` ABI specified in `vpa.md` while sibling callbacks are not** — `specs/vpa.md:168`, `src/lexer.h:35-48`
  - `specs/vpa.md:168` fixes `int64_t lex_try(int64_t lexer, int64_t scope_id)`, whereas the other codegen-internal callbacks (`lex_feed`, `lex_begin`, `lex_end`, `lex_fail`, `lex_hook`, `lex_undeclared`) are rightly left to `lexer.h` / `vpa_gen.c`.

---

### 2. Tests Review

Overall strong: no stub/fake/empty tests. `test_vpa_gen.c` validates hand-written edge cases, 24,000 random grammar/input runs against an independent reference lexer (with coverage assertions), and JIT vs compiled-C parity + undeclared-effect abort. `test_lexer.c` validates 5,000 random trees against hand-fed parsing, unclosed-scope semantics, 8 targeted reuse-invalidation cases, and 11,000 stateful incremental edits (including undo) verifying both full-parse equality and actual byte reuse.

- **`[LOW]` `[Tests]` `vpa_main_scope_id()` has no unit test** — `src/vpa_gen.c:380-386`, `test/vpa_grammar.h:264`, `test/test_vpa_gen.c`
  - `vpa_grammar.h:264` hardcodes `MAIN_SCOPE_ID` and leaves `VpaScope.name` NULL, so `vpa_main_scope_id` is never exercised by `test_vpa_gen` or `test_lexer`.
- **`[LOW]` `[Tests]` Minor untested edges**
  - `test_lexer.c:172` always passes non-NULL `save`/`load` during edits (no edit test with `save = NULL, load = NULL`).
  - `test_vpa_gen.c:495,525` tests positive undeclared effect bits (`99`), not negative `int32_t` return values (e.g. `-1`).

---

### 3. Defensive Code

Clean. `src/vpa_gen.c` and `src/lexer.c` trust `post_process` invariants without redundant checks or fallback hacks.

---

### 4. Clean Code

- **`[MED]` `[Clean code]` Dead fields in `VpaUnit` and `VpaGenInput`** — `specs/vpa.md:45,79`, `src/vpa.h:44,87`
  - `VpaUnit.binary_mode` and `VpaGenInput.source_file_name` are never read or written anywhere in the repository.
- **`[LOW]` `[Clean code]` Unused `#include <stdio.h>`** — `src/vpa_gen.c:7`
  - Nothing from `<stdio.h>` is referenced in `src/vpa_gen.c`.
- **`[LOW]` `[Clean code]` Stale comments & refactor notes**
  - `src/vpa.h:56,71`: `// line in .nest file (for LLVM IR debug info), 0 = unknown` — LLVM IR backend is removed.
  - `specs/vpa.md:95-96`: `` `end_scope_name` is gone: `.end` pops the runtime scope stack, so no generated `parse_{name}` callback is needed. `` — references deleted pre-refactor symbols.
- **`[LOW]` `[Clean code]` Unnecessary `[[maybe_unused]]` on `_random_scopes`** — `test/vpa_grammar.h:320`
  - Both files that include `vpa_grammar.h` (`test_vpa_gen.c:397`, `test_lexer.c:304`) call `_random_scopes`.
- **`[LOW]` `[Clean code]` Unreachable action-0 branch emitted in `lex_look` and `lex_act`** — `src/vpa_gen.c:199-206,214,327`
  - `_branch_by_action` generates a branch for sentinel action `0`, which is never passed to `lex_look` or `lex_act` (`lexer.c:224` guards `if (action_id)`).

---

### 5. Idiomatic C & Naming

- **`[MED]` `[Idiomatic C / Fat pointers]` Missing plural typedefs for darray fat pointers**
  - `src/vpa.h:82` & `specs/vpa.md:74`: `VpaScope* scopes;` is a darray fat pointer; should be `typedef VpaScope* VpaScopes;` (like `VpaUnits`, `VpaActionUnits`, `EffectDecls` in the same header).
  - `src/lexer.c:24`: `TreeChildren* olds; // darray, per open piece: ...` uses a comment instead of a plural typedef (right below `LexScopes scopes;`).
  - `src/vpa_gen.c:87,98,161,180,192`: `int32_t* action_ids` and `MIR_label_t* labels` are darray fat pointers without plural typedefs.
- **`[LOW]` `[Idiomatic C / Naming]` Misleading macro name `HOOK_ID_BUILTIN_COUNT`** — `src/vpa.h:13`
  - Defined as `4`, though there are 3 builtins (`BEGIN=1, END=2, FAIL=3`); `4` is the first user hook ID (1-based). Name mixes `_COUNT` with off-by-one semantics (e.g. `HOOK_ID_FIRST_USER` would be accurate).
- **`[LOW]` `[Idiomatic C / Naming]` Static functions missing leading `_` prefix** — `test/vpa_gen_runtime.h:57,62`
  - `static int32_t trace_hook(...)` and `static void trace_run(...)` lack the leading `_` required by `RULES.md` (unlike `_trace` at line 15).
- **`[LOW]` `[Idiomatic C]` `int` cast in `lex_undeclared`** — `src/lexer.c:199`
  - Uses `(int)hook_id` with `%d` (minor; `PRId32` / `(int32_t)` matches stdint style).
- **Branches, tri-stars, string concat/format:** Clean across all reviewed files.

---

## Group 4: LL(1) Parser & Parse Tree

**Reviewed:**
- Specs: `specs/ll.md`, `specs/tree.md`
- LL(1) impl & tests: `src/ll.h`, `src/ll.c`, `src/ll_intern.h`, `src/ll_gen.h`, `src/ll_gen.c`, `src/ll_parser.h`, `src/ll_parser.c`, `test/test_ll.c`, `test/test_ll_parser.c`, `test/ll_decode.h`, `test/ll_grammar.h`, `test/ll_sentence.h`
- Tree impl & tests: `src/tree.h`, `src/tree.c`, `src/tree_gen.h`, `src/tree_gen.c`, `test/test_tree_gen.c`

---

### 1. Spec-driven (`specs/ll.md`, `specs/tree.md`)

- **`[HIGH]` `[Spec drift]` Unimplemented generated-name collision check (`specs/tree.md:131`, `src/tree_gen.c:298-317`, `src/post_process.c:251-272`):**
  - `specs/tree.md:131` requires: *"Generated names must not collide, e.g. rules `foo_bar` and `fooBar`: compile error."*
  - Neither `src/tree_gen.c` (both functions return `void`, no checks) nor `pp_validate_ll_rules` (`src/post_process.c:251-272`, which only checks exact rule-name duplicates via `symtab_find`) checks generated-name collisions.
  - Concrete collisions that silently emit invalid C:
    - CamelCase rule collisions (`foo_bar` and `fooBar` both emit `CalcFooBar` via `codegen_camel`).
    - Rules colliding with generated built-in types (`tree`, `span`, `version`, `ref`, `slice`, `user`, `edit`, `error`, `error_kind`).
    - A token or rule named `is` (not in `src/c_keyword.c`) used in a rule with branch tags collides with `struct { ... } is;` (`src/tree_gen.c:305,309`).
  - Note: `specs/tree.md:118-120` declares `tree_gen_declarations`/`tree_gen_getters` as `void`, while `specs/post_process.md` does not assign this check to `pp_validate_ll_rules` either — spec ownership of the error check is also unstated.

- **`[MED]` `[Spec drift]` Undefined type `TreeChild` in specs (`specs/ll.md:105`):**
  - `specs/ll.md:105` declares `void ll_reuse(LlParser* p, int32_t scope_id, Span leader, TreeChild child);`, but `TreeChild` is not defined or mentioned in `specs/ll.md`, `specs/tree.md`, or any other spec.

- **`[LOW]` `[Spec drift]` Misplaced `Span` definition across specs (`specs/ll.md:78-81`, `specs/tree.md:70`, `src/tree.h:6-9`):**
  - `specs/tree.md:70` uses `Span` in `TreeError` without defining it, while `specs/ll.md:78-81` defines `Span`. In code, `Span` lives in `src/tree.h:6-9` and `src/ll_parser.h` gets it via `#include "tree.h"`.

- **Over-spec:** Clean — both `specs/ll.md` and `specs/tree.md` are concise and avoid internal implementation bloat.

---

### 2. Tests Review

- **Stub/fake/empty tests:** Clean — all tests in `test_ll.c`, `test_ll_parser.c`, and `test_tree_gen.c` perform real differential/property verification (graph-search FIRST/FOLLOW, PEG matcher, independent byte decoder, JIT vs `mir2c` byte equality, compiled `-Wall -Wextra -Werror -fsanitize=address,undefined` C walkers).

- **`[HIGH]` `[Tests]` `ll_unclosed` and `ll_reuse` have zero unit tests (`test/test_ll_parser.c`, `src/ll_parser.c:191-199`):**
  - Both are public `specs/ll.md:102,105` APIs, yet neither is called anywhere in `test/test_ll_parser.c` (only exercised indirectly at the integration layer via `test/test_lexer.c`).
  - Untested unit cases: `ll_unclosed` on a complete scope (`has_failed == false`, partial tree preserved) vs incomplete scope (`has_failed == true`, piece dropped, no `TREE_REJECTED` emitted); `ll_reuse` updating `p->end`, propagating reused piece's `has_errors`, and behavior inside a dropping/failed parent scope or when rejected by parent.

- **`[MED]` `[Tests]` No dedicated unit test for `src/tree.c` (`test/`):**
  - `src/tree.c` has no `test_tree.c`; it is only exercised indirectly through `test_ll_parser.c`, `test_tree_gen.c`, and `test_lexer.c`.
  - Uncovered at the unit level: varint / backward-varint boundary encodings (`0, 127, 128, 16383, 16384, UINT32_MAX`), negative/wrapping gaps in `_gap`/`_read_reference`/`_read_error`, `tree_last_error`, `tree_scope` record round-trips (especially `HAS_STATES` with negative `start_state`/`end_state`, `IS_REUSABLE`, `over`, `body_bytesize`), `TREE_SKIPPED`/`TREE_UNCLOSED` in `tree_errors`, and `TreeError.kind` / `TreeError.span.end` assertions (`test/test_ll_parser.c:18,98` never check `kind` or `span.end`).

- **`[MED]` `[Tests]` Untested `tree_gen` cases (`test/test_tree_gen.c`):**
  - Generated-name collision cases (`specs/tree.md:131`) are untested (and unimplemented).
  - Underscore-containing prefixes and rule names (`my_calc`, `foo_bar` → `MyCalcFooBar`, `my_calc_foo_bar_get`) are never tested in `test/test_tree_gen.c` (all prefixes are `"calc"` or `"g<N>"`, all rules are `"main"`, `"list"`, `"item"`, `"A"`, `"B"`, `"S"`; line 305 even hardcodes single-word camelCase).

- **`[LOW]` `[Tests]` Minor unit gaps in `test/test_ll.c` and invalid `LlUnit` in `test/test_ll_parser.c`:**
  - `ll_is_optional`, `ll_is_repetition`, `ll_choice_bitsize`, `ll_definition` (`src/ll.c:130-154`) have no direct unit tests in `test/test_ll.c`.
  - `test/test_ll_parser.c:277` tests `_expect_expected("M!=[a|b]?c", "", "abc")` — a `?` multiplier on a `[...]` group, violating the `LlUnit` invariant in `specs/ll.md:23` (`LlBranches branches; // the group, always LL_ONCE`) and `test/ll_grammar.h:12` similarly documents `B=[a|b]+<c>`.
  - `test/test_tree_gen.c:106-109` calls `_new_names()` (interning 26 tokens) and immediately frees and re-initializes `names.tokens`.

---

### 3. Defensive Code

- **`[LOW]` `[Defensive code]` Redundant `memset` after `darray_new` (`src/tree_gen.c:266-267`):**
  - `g->used = darray_new(sizeof(int32_t), name_size);` is followed by `memset(g->used, 0, name_size * sizeof(int32_t));`. `darray_new` already zero-fills (`specs/darray.md:39`, `src/darray.c:24`).

---

### 4. Clean Code

- **`[LOW]` `[Clean code]` Unused header `#include <ctype.h>` (`src/tree_gen.c:6`):**
  - Nothing from `<ctype.h>` is used in `src/tree_gen.c` (remnant from moving camelCase conversion to `codegen_camel`).

- **`[LOW]` `[Clean code]` Stale/false comment on `_template` (`src/tree_gen.c:196-197`):**
  - Comment says `// Expand a template, '#' is the current rule's name in camel case.`, but `_template` only forwards to `codegen_template(g->out, g->prefix, text)`, which only expands `$` and `@` (`#` is not handled anywhere).

- **`[LOW]` `[Clean code]` Misleading default-branch comment & `term_id >= term_size` fallthrough (`src/ll_gen.c:70,78-92`):**
  - Comment says *"The last production is the default: a wrong term is then rejected by the first token symbol it meets."*
  - Because the loop ends at `term_size - 1` (`_term_size(table)`), if `term_size - 1` belongs to a non-last production (e.g., `M! = [b | a]` with `b = 2, a = 1`), any unexpected `term_id >= term_size` (e.g. token from another scope or `WRONG_TERM`) falls through in `codegen_branch` to that non-last production instead of the last one. It still safely rejects (non-last productions are non-nullable and only contain terms `< term_size`), but contradicts the comment and can execute unnecessary `ll_choose`/`ll_enter` calls before rejection.

- **`[LOW]` `[Clean code]` `src/ll_intern.h` scope/comment mismatch (`src/ll_intern.h:7,38-44,51-55`):**
  - Comment says *"The prediction table: built by ll.c, turned into code by ll_gen.c."*, yet it also hosts 5 `LlUnit`/`LlRule` AST helpers (`ll_group_bitsize`, `ll_is_optional`, `ll_is_repetition`, `ll_choice_bitsize`, `ll_definition`) that don't touch `LlTable`, aren't called by `ll_gen.c`, and force `tree_gen.c`, `main_gen.c`, and `print.c` to include `ll_intern.h`.

- **`[LOW]` `[Clean code]` Repeated lookups in `_predict` (`src/ll.c:184-199`):**
  - `_definition(t, symbol)` is called twice back-to-back (`ll.c:184-185`, unlike `_derive` at `ll.c:158`), and `symbol < 0` / `_row(t, symbol)` is re-evaluated 3 times (`ll.c:187-197`).

- **`[LOW]` `[Clean code]` Inconsistent signed delta subtraction (`src/tree.c:177`):**
  - `_varint(b, (uint32_t)(child.start - from));` uses signed subtraction before casting, unlike the other 3 delta sites in the same file (`src/tree.c:66,139,170`) which use `(uint32_t)a - (uint32_t)b` to match wrapping addition in `_read_reference` (`src/tree.c:250`).

---

### 5. Idiomatic C & Naming

- **Constant string concat, format strings, tri-stars, flat branches, stdint, `n_*`, `_` static prefixes:** Clean across all Group 4 files.
- **`[LOW]` `[Idiomatic C / Naming]` Inconsistent plural typedefs for `darray` fat pointers:**
  - `src/tree.h:70`: `TreeChild* open_children; // darray` sits right below `OpenNodes open_nodes; OpenPieces open_pieces; TreeErrors open_errors;` (`src/tree.h:67-69`; `TreeChildren` was taken by the iterator struct at `src/tree.h:103`).
  - Raw `darray` pointers without plural typedefs also appear in `src/ll_parser.c:18,22` (`int32_t* symbols;`, `int32_t* popped;`), `src/tree_gen.c:186,189` (`int32_t* used;`, `int32_t* tag_ids;` alongside `Slots slots;`), `src/ll_gen.c:73` (`MIR_label_t* targets`), and `src/tree.c:323` (`ErrorFrame* stack`).
- **`[LOW]` `[Idiomatic C / Naming]` Const mismatch on helper (`src/ll_intern.h:38` vs `:51-52`):**
  - `ll_group_bitsize(LlUnit* group)` takes non-`const` `LlUnit*` while `ll_is_optional(const LlUnit*)` and `ll_is_repetition(const LlUnit*)` take `const LlUnit*`.

---

## Group 5: Grammar Frontend, Post-Processing & Bootstrap

Reviewed:
- Specs: `specs/parse.md`, `specs/post_process.md`, `specs/bootstrap.nest`
- Implementation: `src/parse.h`, `src/parse.c`, `src/post_process.h`, `src/post_process.c`, `src/c_keyword.h`, `src/c_keyword.c`
- Tests: `test/test_parse.c`, `test/test_post_process.c`, `test/test_c_keyword.c`, `test/test_bootstrap.c`

---

### 1. `specs/bootstrap.nest` & `test/test_bootstrap.c`

- **[HIGH] [Spec drift] `charclass` ends cleanly on `/` instead of failing (`specs/bootstrap.nest:153-155`)**
  `charclass` has `"" &"/" .end # populate error to regexp`. Ending cleanly with `.end` (rather than `.fail`) hands `/` back to `re`, which immediately closes `re` with `/\// .end`. Thus the parser generated from `bootstrap.nest` **accepts** unclosed charclasses like `/[a/` with 0 errors, contradicting both the comment and `src/parse.c:388`.

- **[HIGH] [Spec drift] `ll_tag` and `re_ref` flatten into parent scopes without requiring their inner token (`specs/bootstrap.nest:115-119, 148-151`)**
  Neither `ll_tag` nor `re_ref` has an `[[ll]]` rule, so both flatten into their enclosing scope:
  - In `ll_tag`, `/\n+/ .end @nl` can fire without matching `ID @tag_id`, so `bootstrap.nest` accepts dangling colons (`@a :\n`, `@a : # comment\n`) rejected by `src/parse.c:286`.
  - In `re_ref`, `/\}/ .end` can fire without matching `/[A-Z]\w*/`, so `bootstrap.nest` accepts empty `\{}` (parsing `/a\{}b/` as `/ab/`) rejected by `src/parse.c:338`.

- **[HIGH] [Tests] `_is_beyond_grammar` masks the three `bootstrap.nest` syntax bugs above (`test/test_bootstrap.c:155-165`)**
  `test_bootstrap.c` skips comparison whenever `parse_nest` fails with `"a tag name"`, `"a fragment name or"`, or `"expected ']', a sla"`. Unlike semantic errors (`"undefined"`, `"recursive"`, `"range ends"`), these are syntactic rejections that `bootstrap.nest` fails to perform.

- **[LOW] [Clean code] Duplicate `_rand` helper (`test/test_bootstrap.c:198-203`)**
  Re-implements the exact xorshift `_rand` from `test/rand.h` instead of `#include "rand.h"`.

---

### 2. `specs/parse.md`, `src/parse.h`, `src/parse.c`, `test/test_parse.c`

- **[MED] [Spec drift] `specs/parse.md` omits `HookExamples`, `parse_regexp`, `parse_scope_free`, `parse_error`, and `ustr` precondition (`specs/parse.md:19-27` vs `src/parse.h:9-37`)**
  - `ParseState` in `specs/parse.md:19-24` omits `HookExamples examples;` (and `HookExample`/`HookExamples`), even though `%example` is specified at `specs/parse.md:47-55`.
  - Public APIs `parse_regexp`, `parse_scope_free`, and `parse_error` (`src/parse.h:33-37`) are absent from `specs/parse.md`.
  - `parse_nest(ParseState* ps, const char* src)` in `specs/parse.md:26` does not specify that `src` must be a `ustr` fat pointer (`ustr_iter_init` in `src/parse.c:1150` reads the `ustr` header before `src`).

- **[MED] [Spec drift] Stale hook signature in `specs/parse.md:45`**
  Says hooks receive `Token tok`. Conflicts with `specs/vpa.md:111, 235` and `test/test_bootstrap.c:36`, where hooks receive `Span span` (`Token` is not a runtime type).

- **[MED] [Tests] `parse_regexp` and `_lex_re_line` have zero unit tests (`src/parse.c:368-375, 1161-1176`, `test/test_parse.c`)**
  `parse_regexp` (used by `nest l`) and `IN_RE_LINE` — including bare `/` rejection (`"a slash is written \\/"`), trailing token rejection (`"expected the end of the line"`), `ignore_case`, and fragment-reference errors — are never called in `test/test_parse.c`.

- **[LOW] [Idiomatic C / Naming] Raw pointer types for darrays (`src/parse.h:10`, `src/parse.c:621-622, 1046, 1085-1086`)**
  - `HookExample.text` (`src/parse.h:10`) and `_text()` (`src/parse.c:621`) use raw `char*` for a darray instead of a plural typedef.
  - `int32_t* scope_ids` and `LlSymbol* symbols` (`src/parse.c:1085-1086`) allocate fixed-size scratch arrays via `darray_new` without plural typedefs; `VpaScope* scopes` (`src/parse.c:1046`, from `vpa.h`) likewise lacks a plural typedef.

---

### 3. `specs/post_process.md`, `src/post_process.h`, `src/post_process.c`, `test/test_post_process.c`

- **[HIGH] [Bug / Spec drift] Duplicate macro definitions silently succeed (`src/post_process.c:38-90`, `src/parse.c:1058`)**
  `parse.c` leaves repeated-name validation to `post_process`. `pp_inline_macros` removes all `is_macro` scopes before `pp_validate_vpa_scopes` checks repeated scope names, and `_find_macro` (`src/post_process.c:38-45`) silently picks the first match. Defining `*m` twice expands the first and silently discards the second without error.

- **[HIGH] [Bug] `_emit_unit` resurrects execution after `.fail` (`src/post_process.c:573-595`)**
  In `src/vpa_gen.c:315-317`, `.fail` immediately returns from `lex_act`, skipping all remaining action units. In `_emit_unit`, `HOOK_ID_FAIL` returns `places = 0`, but `HOOK_ID_BEGIN` and `HOOK_ID_END` (`src/post_process.c:582-585`) unconditionally return `INSIDE` / `OUTSIDE` even when `places == 0`. Actions like `.fail .end @a` or `.fail .begin @a` therefore falsely report `@a` as emitted. Missing `if (!places) return 0;` before `switch (-unit)`.

- **[MED] [Spec drift] 32-bit choice check lives in `pp_check_ll1_conflicts`, not `pp_validate_ll_rules` (`specs/post_process.md:68-73` vs `src/post_process.c:250-290`)**
  `specs/post_process.md:73` specifies the 32-bit choice limit under `pp_validate_ll_rules`, but `src/post_process.c` only checks `LL_TOO_MANY_CHOICES` inside `pp_check_ll1_conflicts` (`src/post_process.c:288`).

- **[MED] [Spec drift] Undocumented public functions in `src/post_process.h` (`src/post_process.h:7, 22` vs `specs/post_process.md`)**
  `post_process(ParseState* ps)` and `pp_hook_without_example(ParseState* ps)` (called by `src/nest.c:125`) are not documented in `specs/post_process.md`.

- **[MED] [Tests] Missing acceptance-criteria cases from `specs/post_process.md:144-145` (`test/test_post_process.c:293-319`)**
  - `specs/post_process.md:145` requires testing rules that never finish "directly, through other rules, through a scope"; `test_ll1` only tests direct (`x = @a x`).
  - `specs/post_process.md:144` requires testing "nullable branch vs FOLLOW"; `test_ll1` omits it (e.g. `main = x @a; x = [ @a | : none ]`).

- **[LOW] [Spec drift] `specs/post_process.md:12` misattributes macro call check**
  "A sub-scope call to a macro is an error" under `pp_inline_macros` is actually rejected earlier in `src/parse.c:1030-1035` (`undefined scope`) because macros are stored with a `*` prefix and `scope_id == 0`; `pp_inline_macros` never receives a `VPA_CALL` to a macro.

- **[LOW] [Bug / UB] Signed shift UB in `_effect_bits` (`src/post_process.c:717`)**
  `bits |= 1 << bit;` shifts signed `int` `1`; a `%effect` with >= 31 effects triggers UB (and overflows `int32_t` at >= 32), with no max-effect check in `parse.c` or `post_process.c`.

- **[LOW] [Defensive code] Redundant NULL guard in `_clone_actions` (`src/post_process.c:23-29`)**
  `if (!units) return NULL;` cannot trigger: `_clone_unit` only runs on post-expansion macro children, and `parse.c` always allocates `action_units` for `VPA_RE`, `VPA_CALL`, and `VPA_EOF` (`darray_concat` also handles NULL).

- **[LOW] [Clean code] Unnecessary work in `_expand` and `pp_is_recursive_trial` (`src/post_process.c:48-74, 490-496`)**
  - `_expand` lacks `is_done` tracking, reallocating and copying `macro->children` every time a shared macro is referenced (and keeps recursing into later macro refs after an error is already recorded).
  - `pp_is_recursive_trial` allocates a `Bitset` and runs `_reach` even when `_has_leader(scope)` is true and the result is guaranteed `false`.

- **[LOW] [Tests] Fragile pass-order assumption and skipped assertion (`test/test_post_process.c:181, 437`)**
  - `test_prefixes` (`test/test_post_process.c:181`) calls `pp_auto_tag_branches(&ps)` without `pp_inline_macros(&ps)`, relying on `main` preceding `*t` so `_scope()` (`src/post_process.c:100`) doesn't mis-index `ps->vpa.scopes`.
  - `test_recursive_trials` (`test/test_post_process.c:437`) skips asserting `scope->name[0] != 'u'` instead of asserting `u`'s expected recursiveness explicitly.

- **[LOW] [Idiomatic C / Naming] Confusing `scope_id` local & raw darray pointers (`src/post_process.c:49, 77, 319`)**
  - `size_t scope_id = (size_t)(scope - ps->vpa.scopes);` (`src/post_process.c:49`) names a 0-based array index `scope_id`, while `scope_id` everywhere else in the file denotes the global term ID (`token_count + 1 + idx`).
  - `EmptyGroup* groups = darray_new(...)` (`src/post_process.c:319`) and `bool* is_open = darray_new(...)` (`src/post_process.c:77`) use raw pointer types for darrays instead of plural typedefs.

---

### 4. `src/c_keyword.h`, `src/c_keyword.c`, `test/test_c_keyword.c`

Clean. Complete C23 keyword list plus GNU `asm`, minimal implementation, focused unit tests.

---

## Group 6: Codegen, CLI, Build & End-to-End Tests

**Specs reviewed:** `specs/codegen.md`, `specs/cli.md`, `specs/building.md`, `specs/example_test.md`
**Files reviewed:** `src/codegen.{h,c}`, `test/test_codegen.c`, `test/codegen_runtime.h`, `src/nest.c`, `src/run.{h,c}`, `src/print.{h,c}`, `src/header_gen.{h,c}`, `src/main_gen.{h,c}`, `test/test_nest.c`, `examples/simple_nest/*`, `config.rb`, `config.in.rb`, `scripts/{amalgamate.rb,gen_str_header.rb,test,bench,coverage,test_examples}`, `test/examples/*`, `.github/workflows/ci.yml`, `README.md`

---

### 1. Codegen (`specs/codegen.md`, `src/codegen.{h,c}`, `test/test_codegen.c`, `test/codegen_runtime.h`)

- **`[MED]` `[Tests]`** `test/test_codegen.c` only tests `codegen_write_c` + JIT parity. The other public APIs in `src/codegen.h` — `codegen_branch` (including its 3-range equality peephole at `src/codegen.c:20-25`), `codegen_template`, and `codegen_camel` — have no unit tests here (only indirect coverage via higher-level tests).
- **`[MED]` `[Tests]`** `test/test_codegen.c:107` hardcodes `"cc"` (`{"cc", "-std=c23", ...}`) instead of honoring `CC` from the build/environment; fails on environments like Linux CI (`ci.yml:87`) where `CC=clang-18` is needed for `-std=c23` and system `cc` may lack C23.
- **`[LOW]` `[Spec drift]`** `specs/codegen.md:11` only specifies `codegen_write_c`, while `src/codegen.h:10-21` also exports `CodegenRange`, `CodegenRanges`, `codegen_branch`, `codegen_template`, and `codegen_camel`.
- **`[LOW]` `[Idiomatic C / Naming]`** `src/codegen.c:48` casts to `(unsigned char)*name` while `src/header_gen.c:124,179` and `src/nest.c:65,67` use `(uint8_t)*name`.
- **Defensive code / Clean code:** Clean.

---

### 2. CLI, Header/Main Gen & Runner (`specs/cli.md`, `src/nest.c`, `src/run.{h,c}`, `src/print.{h,c}`, `src/header_gen.{h,c}`, `src/main_gen.{h,c}`, `test/test_nest.c`, `examples/simple_nest/*`)

- **`[HIGH]` `[Spec drift]`** `specs/cli.md:10` states `nest v <grammar.nest>` reads `source on stdin` and prints `Validation of the grammar on stdout`. Implementation (`src/nest.c:49-67, 220-221`, verified by `test/test_nest.c:404-405`) does not read stdin and prints nothing to stdout (warnings and errors go to stderr).
- **`[HIGH]` `[Clean code / Bug]`** `src/main_gen.c:87-94`:
  ```c
  FILE* file = argc == 2 ? fopen(argv[1], "rb") : NULL;
  char* text = file ? ustr_from_file(file) : NULL;
  if (!text) {
    fprintf(stderr, "usage: %s <file>\n", argv[0]);
    return 2;
  }
  fclose(file);
  ```
  If `fopen` succeeds and `ustr_from_file(file)` returns `NULL` (invalid UTF-8 or non-seekable file), `file` is leaked (never closed) and a misleading `usage:` error is printed.
- **`[HIGH]` `[Tests]`** `test/test_nest.c:267-285` (`test_bootstrap`): the generated `boot.c` is compiled with `-fsanitize=address,undefined` (`CC` at line 241), but leaks `fopen(...)`, `boot_ustr_new(...)`, and `boot_tree_new(...)` (never calls `fclose`, `boot_tree_del`, or `boot_ustr_del`). On Linux where ASAN enables LeakSanitizer by default, `test_bootstrap` will fail.
- **`[MED]` `[Clean code / Bug]`** `src/nest.c:105-122` (`_read_ustr`):
  - Does not check `ferror(f)` after the `fread` loop (read errors silently truncate input).
  - If `size > INT32_MAX`, `ustr_new` returns `NULL`, then `ustr_find_error` returns `USTR_ERR_NONE` without assigning `pos`, printing uninitialized `pos` (UB).
  - `_load` (`src/nest.c:54`) uses `ustr_from_file(f)` (requires `fseek`/`ftell`, breaks on pipes/process substitution, omits filename in errors) whereas `_split_stdin` (`src/nest.c:158`) uses `_read_ustr(f, path)`.
- **`[MED]` `[Tests]`** `test/test_nest.c:241,252` hardcodes `cc` instead of honoring `CC`.
- **`[MED]` `[Tests]`** `<PREFIX>_MAIN` (`src/main_gen.c`) is not tested in `test/test_nest.c` at all, and `scripts/test_examples` (its only caller) is not run by `scripts/test` or CI.
- **`[LOW]` `[Clean code / Bug]`** `src/nest.c:138-149` (`_token_defs`) splits lines with `strcspn(s, "\n")` without stripping `\r`, so CRLF `token_defs.txt` files include `\r` in every regexp.
- **`[LOW]` `[Clean code]`** `src/main_gen.c:24` emits `#define lex_feed _$_trace_feed` inside `<PREFIX>_MAIN` without ever `#undef lex_feed` after `_code(&g)` in `src/header_gen.c:230`.
- **`[LOW]` `[Clean code]`** `test/test_nest.c:4` has an unused `#include <stdarg.h>`.
- **`[LOW]` `[Tests]`** Minor test gaps in `test/test_nest.c`:
  - Line 304 declares `%example 'caf\{e9}' .is_type = true`, but never passes `'café'` in `RUN_HOOKS` (lines 308-313).
  - `test_warnings` (lines 320-328) tests `nest v` and `nest p`, not `nest c`.
  - `test_errors` (lines 416-420) does not test prefixes exceeding `MAX_PREFIX_SIZE` (64).
- **`[LOW]` `[Idiomatic C / Naming]`** `src/run.h:12`, `src/run.c:117,158`, `src/nest.c:138,164` use `ReIr* token_defs` for a darray of `ReIr` (`ReIrOp*`) instead of a plural fat-pointer typedef (e.g. `ReIrs`).
- **Defensive code:** Clean.

---

### 3. Build System & Scripts (`specs/building.md`, `config.rb`, `config.in.rb`, `scripts/*`, `.github/workflows/ci.yml`)

- **`[HIGH]` `[Spec drift]`** `specs/building.md:22` specifies `test/compat.c defines compat functions used in test`, which does not exist anywhere in the repository.
- **`[HIGH]` `[Spec drift / Clean code]`** `.github/workflows/ci.yml` (required by `specs/building.md:18`) has broken release packaging on macOS, Linux, and Windows (`ci.yml:43-50, 97-104, 155-165`), referencing deleted pre-refactor artifacts (`build/release/ulex`, `out/libre.a`, `out/re_rt.h`, `out/lex.h`), and never runs `scripts/test_examples`.
- **`[MED]` `[Spec drift]`** `scripts/test:4` defaults to `mode="${1:-debug}"`, contradicting `specs/agents/RULES.md:21` (`scripts/test # in release mode`), `README.md:16` (`scripts/test # release mode`), and `AGENTS.md` (where `ruby config.rb release && ninja && scripts/test` silently reconfigures to `debug`).
- **`[MED]` `[Spec drift]`** `specs/building.md:8` specifies an `unzip` task and `unzip` prereq in `README.md`; `README.md:7` and `.github/workflows/ci.yml:79,136` still require `unzip`, but `config.rb` / `config.in.rb` have no unzip task.
- **`[MED]` `[Clean code / Bug]`** `scripts/coverage:13-17, 26-31`:
  - `$objects` only collects `build/coverage/test_*` and omits `build/coverage/nest`, so `src/nest.c`, `src/run.c`, `src/print.c`, `src/header_gen.c`, and `src/main_gen.c` (linked only into `nest`) are missing from the coverage report.
  - `[ -x "$t" ]` matches `.dSYM` directories on macOS (unlike `scripts/test:8-11`, `scripts/coverage` doesn't delete `*.dSYM` or check `[ -f "$t" ]`), causing it to try executing `test_*.dSYM` directories. (Using `[ -f "$t" ] && [ -x "$t" ]` in `scripts/test`, `scripts/coverage`, and `ci.yml` also avoids deleting `.dSYM` debug symbols.)
- **`[MED]` `[Clean code / Bug]`** `scripts/amalgamate.rb:45-46`:
  - `names = text.scan(/^static [^;=]*?\b_(\w+)\(/).flatten.uniq` followed unconditionally by `text.gsub(/\b_(#{names.join('|')})\b/)`: if an amalgamated `.c` file has no `static ... _name(` functions, `names` is empty and `/\b_()\b/` rewrites every standalone `_` token in that file to `_<basename>_`.
  - `build/nest_runtime.c` inlines `src/xmalloc.h` (including `#ifdef XMALLOC_TRACE` declarations for `xcalloc_traced`, etc.) without amalgamating `src/xmalloc.c` (`config.in.rb:26`), so compiling a generated `<prefix>.h` with `-DXMALLOC_TRACE` fails to link.
- **`[MED]` `[Clean code]`** Dead/unused DSL remnants in `config.rb`:
  - `config.rb:5`: unused `require 'shellwords'`
  - `config.rb:19,179`: `$extra_defaults = []` (never populated)
  - `config.rb:38-40,158`: `ext_libs:` and `extra_objs:` on `exe` (never used in `config.in.rb`)
  - `config.rb:59-61`: `def ninja_raw` (never called)
  - `config.rb:74`: `IS_WINDOWS` (never used)
- **`[MED]` `[Clean code]`** Redundancies in `config.in.rb`:
  - `config.in.rb:22` includes `src/xmalloc.c` in `lib "ustr"`, yet 9 executables (`nest`, `test_aut_gen`, `test_vpa_gen`, `test_lexer`, `test_re`, `test_re_ir`, `test_parse`, `test_post_process`, `test_bootstrap`) depend on `ustr` and also list `src/xmalloc.c` directly in `srcs:`.
  - `config.in.rb:98-99`: `test_nest` links `src/xmalloc.c` despite never using `xmalloc`, and has no build dependency on `nest` despite invoking `BUILD_DIR "/nest"`.
- **`[LOW]` `[Clean code / Bug]`** `config.rb:90`: `$mode_cflags.fetch(MODE, "")` silently accepts misspelled modes (e.g. `ruby config.rb relase`) with empty flags instead of failing fast.
- **`[LOW]` `[Clean code]`** `config.rb:93`: `link_flags` forwards all of `EXTRA_CFLAGS` (including `-O0 -g -DXMALLOC_TRACE`) to the link rule instead of only linker flags.

---

### 4. End-to-End Example Tests (`specs/example_test.md`, `scripts/test_examples`, `test/examples/`)

- **`[MED]` `[Spec drift]`** `specs/example_test.md:122` requires printing directory name, case name, and a unified diff on failure. `scripts/test_examples:66` only prints `"nest p prints something else"` when `nest_p_differs?` fails, with no diff.
- **`[MED]` `[Tests]`** `scripts/test_examples:31, 60` discards the exit status of both the generated `<name>` binary (`output, = Open3.capture2e(...)`) and `nest p` (`actual_tree, actual_errors, = Open3.capture3(...)`), so wrong exit codes (e.g. non-zero on valid input or zero on error input) are never checked.
- **`[LOW]` `[Tests / Bug]`** `scripts/test_examples:20-22` extracts leaves with `section.scan(/^ *(@\S+)/)`, which truncates any literal token name containing whitespace (e.g. `@lit.a b` and `@lit.a c` both collapse to `@lit.a`).
- **`[LOW]` `[Clean code / Spec drift]`** `test/examples/kotlin/` contains three extraneous ANTLR4 files (`KotlinLexer.g4`, `KotlinParser.g4`, `UnicodeClasses.g4`) leftover from the dropped `.g4` importer, outside the `specs/example_test.md:8-15` directory layout.
- **`[LOW]` `[Tests]`** None of the 10 grammars in `test/examples/` exercise `sorry` scopes (so `print.c` and `main_gen.c` on `sorry` rules are untested end-to-end).
