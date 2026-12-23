# Fix progress

Findings of [report.md](report.md), checked against `64735b7`. All done or skipped: code in `bdcc1e4`, specs in the commit after it.

- 126 findings: 108 valid, 17 partly valid, 1 unconfirmed (6.7).
- Severity was too high: 24 HIGH in the report, 5 after checking (19 MED, 102 LOW).
- "ran": reproduced or tested by running code. "read": checked in the source only.
- Line: in `report.md`. Status: `todo`, `doing`, `done` + commit, `skip` + reason.

## Order

| Batch | What | Findings | Status |
|---|---|---|---|
| 1 | Wrong results, bad grammars accepted | 2.6, 3.4 + 5.15, 4.1, 5.9, 5.10 | done |
| 2 | Aborts, hangs, unreadable input | 1.5, 1.6, 1.11, 2.9, 6.8, 6.11 | done |
| 3 | `bootstrap.nest` = `parse.c`, before bootstrapping | 5.1, 5.2, 5.3 | done |
| 4 | Scripts and CI | N1, 6.10, 6.17, 6.18, 6.20, 6.27 | done |
| 5 | Missing tests | 1.7, 1.16, 1.19, 2.7, 2.14 | done |
| 6 | Delete unused code, fix specs | D2, D3 | done |
| 7 | The rest: names, includes, comments | | done |

Fixes of wrong behaviour in `src` come with a test.

## Decisions needed

| | Question | Proposal | Answer |
|---|---|---|---|
| D1 | How many effects may a hook have? It returns an `int32_t`. | at most 32, more is an error | yes, and hooks return `uint32_t` |
| D2 | Delete functions and fields that nothing but tests uses, also from the specs? | yes | yes |
| D3 | May I correct the specs where the code is right? | yes, all in one commit to review | yes |
| D4 | `scripts/test`: debug or release by default? | release, as `RULES.md` says | yes, release |
| D5 | A plural typedef for every darray, local variables too? | only for struct fields and parameters | yes, as proposed |
| D6 | What does a release contain? | `nest`, `README.md`, `LICENSE` | yes |
| D7 | Keep Kotlin's official `.g4` files next to the example? | keep | yes, keep |

## Not in the report

| # | Severity | What | Status |
|---|---|---|---|
| N2 | MED | `scripts/test` also ran stale binaries of older builds. It runs what `ninja` links now. | done |
| N1 | MED | `scripts/coverage` aborts in `test_nest`: `LLVM_PROFILE_FILE` is relative, but the test changes directory. Use an absolute path. | done |

## 1. Core Data Structures & Utilities

| # | Line | Severity | Valid | Checked | What | Note | Status |
|---|---|---|---|---|---|---|---|
| 1.1 | 30 | MED → LOW | yes | read | `xmalloc.md`: tracker structs are not valid C and miss `fill` | drop the structs from the spec (D3) | done |
| 1.2 | 35 | MED → LOW | yes | read | `xmalloc`: abort on OOM, untraced wrappers, traced concat/insert/grow2 untested |  | done |
| 1.3 | 39 | LOW | yes | read | `xmalloc.c`, `test_xmalloc.c`: unused includes, unused `_count_str`, stale comments |  | done |
| 1.4 | 45 | LOW | yes | read | `test_xmalloc.c`: `_build_dir`, `snprintf` paths, `sh -c` |  | done |
| 1.5 | 52 | HIGH → MED | yes | ran | `darray_concat(NULL, b)` returns NULL, `(NULL, NULL)` aborts | no caller passes NULL as `a` today | done |
| 1.6 | 64 | HIGH → MED | yes | ran | `darray_grow` after a shrink leaves old bytes in the new space | 14 stale bytes in my probe | done |
| 1.7 | 68 | HIGH → MED | yes | read | no `test_darray.c` | write it with the two fixes above | done |
| 1.8 | 72 | MED → LOW | yes | read | `darray.c`: traced and untraced functions are copies |  | done |
| 1.9 | 76 | MED → LOW | yes | ran | `darray_insert` with `pos > size` corrupts memory | a precondition in the spec, one caller: an assert is enough | done |
| 1.10 | 79 | LOW | yes | read | `darray_grow2` is used only inside of `darray.c` | D2 | done |
| 1.11 | 82 | LOW → MED | yes | ran | `darray_push(a, _n)` pushes the wrong value; growing past 2 GiB never returns | so `nest p` hangs on more than 2 GiB of input | done |
| 1.12 | 90 | HIGH → LOW | yes | read | `test_bitset.c` lacks `bitset_or_into`, `bitset_equal`, edge cases | `test_ll.c` uses both, nothing tests them alone | done |
| 1.13 | 94 | MED → LOW | yes | read | `Bitset.n_chunks` breaks the naming rule |  | done |
| 1.14 | 97 | LOW | yes | read | `bitset_or`, `bitset_clear_bit` are used only by tests | D2. `bitset_equal` too, the report missed it | done |
| 1.15 | 104 | HIGH → LOW | yes | ran | `symtab_find_f` can't find names of 256 bytes or more | no callers: delete it (D2) | done |
| 1.16 | 107 | HIGH → MED | yes | read | `symtab_intern_f` has no unit test |  | done |
| 1.17 | 110 | LOW | yes | read | `symtab_find_f` unused, `test_init_free` and `test_init_fn` nearly equal |  | done |
| 1.18 | 114 | LOW | yes | read | `symtab.c`: implicit narrowing, `int len` |  | done |
| 1.19 | 122 | HIGH → MED | yes | ran | `ustr` tests lack 3/4-byte overlongs, SIMD-sized invalid text, `ustr_from_file`, `ustr_encode_utf8` | no bug behind it: 3 million random strings, NEON and AVX2 agree with the scalar code | done |
| 1.20 | 130 | HIGH → LOW | partly | ran | `ustr_iter_seek` with a negative offset gives a negative `cp_index` | true, but only the lexer calls it, and the spec has no negative offsets | done |
| 1.21 | 133 | MED → LOW | yes | read | `ustr.c`: `if (!heap)` behind `XCALLOC` can't happen |  | done |
| 1.22 | 136 | MED → LOW | yes | ran | negative slice offsets are not in the spec, `ustr_slice_cp(s, -1)` is empty | `ustr_slice_cp` is used only by tests: D2 | done |
| 1.23 | 141 | LOW | partly | ran | `test_ustr` links `ustr_naive.c` for nothing, NEON and AVX2 share tables, `memcpy` from NULL | link: yes. Tables: yes. `ustr_new(0, NULL)` gave no UBSan report here | done |
| 1.24 | 146 | LOW | yes | read | `ustr`: `int` instead of `int32_t`, names in `bench_ustr.c` |  | done |

## 2. Automata & Regex Engine

| # | Line | Severity | Valid | Checked | What | Note | Status |
|---|---|---|---|---|---|---|---|
| 2.1 | 161 | HIGH → LOW | partly | ran | an empty `Aut` breaks `aut_merge` and `aut_dfa_nstates` | `aut_merge` overflows, but `re_new` always adds states, so no grammar gets there. `max_state = 0` is a simple fix | done |
| 2.2 | 169 | LOW | yes | read | `aut_gen`: edges at `INT32_MIN + 1` and `INT32_MAX` | not reachable, codepoints end at 10FFFF. I'd skip it | skip: not reachable, codepoints end at 10FFFF |
| 2.3 | 174 | LOW | yes | read | `DebugInfo`, `NfaTrans.line/col` are never read | D2 | done |
| 2.4 | 177 | LOW | yes | read | `aut`: parameter `dfa`, `nstates`, `int optimized`, typedefs, unused includes |  | done, but `aut_gen_runtime.h` needs its `stdio.h` |
| 2.5 | 185 | LOW | yes | read | `test_aut.c`, `test_aut_gen.c`: small gaps |  | done |
| 2.6 | 194 | HIGH | yes | ran | `re_range_ic` skips intervals | `i/[ac]/` doesn't match `C`, `i/[^ac]/` does; also `nest l -m i`. The "heap OOB" part is wrong: it reads stale data within the allocation | done |
| 2.7 | 207 | HIGH → MED | yes | read | `test_re.c` tests only ranges, not the ignore-case or the builder | `test_parse.c` covers part of it, but no class with two letters | done |
| 2.8 | 211 | MED → LOW | yes | ran | `re_c_escape('0')` is 0, the spec says -1 | no caller passes `0` | done |
| 2.9 | 214 | MED | partly | ran | an empty range aborts in `re_append_range` | worse: release aborts too, there is no `-DNDEBUG`. `nest v` accepts `/[^\{0}-\{10FFFF}]/`, `nest p` and `nest c` abort. The report's `/[^.\n]/` is fine, a `.` in a class is a plain dot | done, it matches nothing now |
| 2.10 | 217 | LOW | yes | ran | `re_hex_to_codepoint("4z")` is 0x40 | `parse.c` only passes hex digits | skip: `parse.c` only passes hex digits |
| 2.11 | 220 | LOW | yes | read | `re.md` allows negative codepoints for sentinels, which nothing uses | D3 | done |
| 2.12 | 223 | LOW | yes | read | `re_cur_state` is unused | D2 | done |
| 2.13 | 226 | LOW | yes | read | `re`: darrays without plural typedefs | D5 | done |
| 2.14 | 233 | HIGH → MED | partly | read | `test_re_ir.c` never runs `re_ir_exec`, some tests pass with a stub | right for this file, but `test_parse.c` and `test_aut_gen.c` do run it | done |
| 2.15 | 240 | MED → LOW | yes | read | `ReIrValidateResult` uses `int` |  | done |
| 2.16 | 243 | MED → LOW | yes | ran | a fragment without ops is valid, the spec calls it missing | the grammar has no empty regexps, so fix the spec's comment (D3) | done |
| 2.17 | 246 | MED → LOW | yes | ran | `re_ir_exec`: a class outside of a range does nothing | `parse.c` always writes a range: assert instead of `if (range)` | done |
| 2.18 | 251 | LOW | yes | read | `re_ir`: ops and functions that only tests use, duplicate includes | D2 | done |
| 2.19 | 256 | LOW | yes | read | `re_ir.c`: redundant checks |  | done |
| 2.20 | 260 | LOW | yes | read | `re_ir.c`: `n_frags`, typedef |  | done |

## 3. VPA Lexer & Runtime

| # | Line | Severity | Valid | Checked | What | Note | Status |
|---|---|---|---|---|---|---|---|
| 3.1 | 283 | MED → LOW | yes | read | `vpa.md`: "smallest id wins", but the first line of the scope does | the code is right: D3 | done |
| 3.2 | 287 | MED → LOW | yes | read | `vpa.md`: entry 0 is "no action", not "the empty action" | D3 | done |
| 3.3 | 291 | MED → LOW | yes | read | `Action` and `VpaScope.eof_action` belong in `vpa_gen.c` | D3 | done |
| 3.4 | 295 | MED → HIGH | yes | ran | nothing limits the effects of a hook | 32 abort with "undeclared effect". 33 are worse: `nest p` emits another token without an error. D1 | done, hooks return `uint32_t` |
| 3.5 | 299 | LOW | yes | read | `vpa.md` lacks `vpa_main_scope_id` | D3 | done |
| 3.6 | 302 | LOW | partly | read | `vpa.md` gives `lex_try`, but not the other callbacks | a matter of taste | skip: a matter of taste |
| 3.7 | 311 | LOW | partly | read | `vpa_main_scope_id` has no unit test | `nest p` and `nest c` tests run it | skip: covered by `test_nest` |
| 3.8 | 313 | LOW | yes | read | untested: edits without `save`/`load`, negative hook results |  | done |
| 3.9 | 327 | MED → LOW | yes | read | `binary_mode`, `source_file_name` are never used | D2 | done |
| 3.10 | 329 | LOW | yes | read | `vpa_gen.c`: unused `stdio.h` |  | done |
| 3.11 | 331 | LOW | yes | read | stale: "LLVM IR" in `vpa.h`, "`end_scope_name` is gone" in `vpa.md` | D3 | done |
| 3.12 | 334 | LOW | yes | read | `[[maybe_unused]]` on `_random_scopes` isn't needed |  | done |
| 3.13 | 336 | LOW | yes | read | `lex_look` and `lex_act` have a branch for action 0, which never comes | harmless | skip: harmless |
| 3.14 | 343 | MED → LOW | yes | read | `vpa`, `lexer`: darrays without plural typedefs | D5 | done |
| 3.15 | 347 | LOW | yes | read | `HOOK_ID_BUILTIN_COUNT` is 4, for 3 hooks | rename to `HOOK_ID_FIRST_USER` | done |
| 3.16 | 349 | LOW | yes | read | `vpa_gen_runtime.h`: static functions without `_` |  | done |
| 3.17 | 351 | LOW | yes | read | `lexer.c`: `(int)hook_id` |  | done |

## 4. LL(1) Parser & Parse Tree

| # | Line | Severity | Valid | Checked | What | Note | Status |
|---|---|---|---|---|---|---|---|
| 4.1 | 368 | HIGH | yes | ran | colliding names give C that doesn't compile, `nest v` accepts them | ran: `foo_bar`/`fooBar`; rules `tree`, `span`, `ref`, `version`, `slice`, `user`, `edit`, `error`, `error_kind`; token `is`. The report missed tokens `@fooBar`/`@foobar`: same enum name | done |
| 4.2 | 377 | MED → LOW | yes | read | `ll.md` uses `TreeChild` without defining it | D3 | done |
| 4.3 | 380 | LOW | yes | read | `Span` is defined in `ll.md`, but lives in `tree.h` | D3 | done |
| 4.4 | 391 | HIGH → LOW | partly | read | `ll_unclosed`, `ll_reuse` have no unit tests | true, but `test_lexer.c` checks them with random edits | skip: covered by the random edits of `test_lexer` |
| 4.5 | 395 | MED → LOW | yes | read | no `test_tree.c` | covered through other tests, but varint limits are not | done |
| 4.6 | 399 | MED → LOW | yes | read | `test_tree_gen.c`: no collisions, no names with `_` | with the collision fix | done |
| 4.7 | 403 | LOW | yes | ran | `test_ll.c`: helpers untested; `test_ll_parser.c` tests `[a\|b]?`, which grammars can't say |  | done |
| 4.8 | 412 | LOW | yes | read | `tree_gen.c`: `memset` behind `darray_new` |  | done |
| 4.9 | 419 | LOW | yes | read | `tree_gen.c`: unused `ctype.h` |  | done |
| 4.10 | 422 | LOW | yes | read | `tree_gen.c`: comment about `#`, which doesn't exist |  | done |
| 4.11 | 425 | LOW | yes | read | `ll_gen.c`: the last range is the default, not the last production | still rejects, only the comment is wrong | done |
| 4.12 | 429 | LOW | partly | read | `ll_intern.h` also has helpers for rules | a matter of taste | done |
| 4.13 | 432 | LOW | yes | read | `ll.c` `_predict`: repeated lookups |  | done |
| 4.14 | 435 | LOW | partly | read | `tree.c:177`: signed subtraction | same result, only the style differs | done |
| 4.15 | 443 | LOW | yes | read | `tree`, `ll`: darrays without plural typedefs | D5 | done |
| 4.16 | 446 | LOW | yes | read | `ll_group_bitsize` takes a non-const pointer |  | done |

## 5. Grammar Frontend, Post-Processing & Bootstrap

| # | Line | Severity | Valid | Checked | What | Note | Status |
|---|---|---|---|---|---|---|---|
| 5.1 | 462 | HIGH → MED | yes | ran | `bootstrap.nest` accepts `/[a/` | `parse.c` rejects it. Matters for bootstrapping | done |
| 5.2 | 465 | HIGH → MED | yes | ran | `bootstrap.nest` accepts `@a :` without a tag, and `\{}` | same | done |
| 5.3 | 470 | HIGH → MED | yes | read | `test_bootstrap.c` skips these three | I did that on purpose, wrongly: remove them with the two fixes above | done |
| 5.4 | 473 | LOW | yes | read | `test_bootstrap.c`: copy of `_rand` |  | done |
| 5.5 | 480 | MED → LOW | yes | read | `parse.md` lacks `HookExamples`, `parse_regexp`, `parse_scope_free`, `parse_error`, and that `src` is a ustr | D3 | done |
| 5.6 | 485 | MED → LOW | yes | read | `parse.md`: hooks get `Token tok`, really a `Span` | D3 | done |
| 5.7 | 488 | MED → LOW | partly | read | `parse_regexp` has no unit test | `test_nest.c` tests its errors through `nest l` | skip: covered by `test_nest` |
| 5.8 | 491 | LOW | yes | read | `parse`: darrays without plural typedefs | D5 | done |
| 5.9 | 499 | HIGH | yes | ran | a macro defined twice: the second is ignored without an error |  | done |
| 5.10 | 502 | HIGH → MED | yes | ran | `.fail .end @b` counts as emitting `@b` | `nest v` accepts a rule that can never get its token | done |
| 5.11 | 505 | MED → LOW | yes | read | the 32-bit check is in `pp_check_ll1_conflicts` | the spec has it one pass earlier: D3 | done, spec moved to the pass that does it |
| 5.12 | 508 | MED → LOW | yes | read | `post_process.md` lacks `post_process`, `pp_hook_without_example` | D3 | done |
| 5.13 | 511 | MED → LOW | partly | read | `test_post_process.c` lacks some acceptance cases | `test_ll.c` has "never finishes" through rules and scopes | done |
| 5.14 | 515 | LOW | yes | ran | `post_process.md`: a call to a macro is rejected by `parse.c` | "undefined scope m": D3 | done |
| 5.15 | 518 | LOW → HIGH | yes | ran | `_effect_bits`: shift overflow from 32 effects on | the cause of the wrong token in 3.4, fix together | done |
| 5.16 | 521 | LOW | yes | ran | `_clone_actions`: NULL check can't trigger | `test_post_process` never gets there | done |
| 5.17 | 524 | LOW | yes | read | `_expand` copies macros again, `pp_is_recursive_trial` does unneeded work | harmless | skip: harmless |
| 5.18 | 528 | LOW | yes | read | `test_post_process.c`: relies on scope order, skips scope `u` |  | done |
| 5.19 | 532 | LOW | yes | read | `post_process.c`: an index named `scope_id`, typedefs |  | done |

## 6. Codegen, CLI, Build & End-to-End Tests

| # | Line | Severity | Valid | Checked | What | Note | Status |
|---|---|---|---|---|---|---|---|
| 6.1 | 553 | MED → LOW | yes | read | `codegen_branch`, `codegen_template`, `codegen_camel` have no unit tests |  | done |
| 6.2 | 554 | MED → LOW | yes | read | `test_codegen.c` runs `cc`, not `$CC` | 7 test files do: also `aut_gen`, `ll_parser`, `nest`, `tree_gen`, `vpa_gen`, `xmalloc` | done |
| 6.3 | 555 | LOW | yes | read | `codegen.md` lists only `codegen_write_c` | D3 | done |
| 6.4 | 556 | LOW | yes | read | `codegen.c`: `unsigned char` cast |  | done |
| 6.5 | 563 | HIGH → LOW | yes | ran | `cli.md`: `nest v` reads no stdin and prints to stderr | the spec is wrong: D3 | done |
| 6.6 | 564 | HIGH → LOW | partly | ran | generated `main` says "usage" for invalid UTF-8, doesn't close the file | wrong message: yes. The leak ends with the process | done |
| 6.7 | 575 | HIGH → LOW | unconfirmed | ran | `test_bootstrap` in `test_nest.c` leaks | macOS `leaks` finds 0. Needs a run on Linux | done, frees all now, still to be seen on Linux |
| 6.8 | 576 | MED | partly | ran | `_read_ustr`: no `ferror`, `pos` not set; `_load` can't read pipes | `nest v <(...)` fails, errors have no file name. `pos` is never reached: more than 2 GiB hangs first (1.11) | done |
| 6.9 | 580 | MED → LOW | yes | read | `test_nest.c` runs `cc` | same as 6.2 | done |
| 6.10 | 581 | MED | yes | read | `<PREFIX>_MAIN` is only tested by `scripts/test_examples`, which nothing runs | add it to `scripts/test` and CI | done |
| 6.11 | 582 | LOW | yes | ran | `nest l`: with CRLF line ends the `\r` becomes part of the regexp |  | done |
| 6.12 | 583 | LOW | yes | read | `main_gen.c`: no `#undef lex_feed` | harmless | skip: harmless |
| 6.13 | 584 | LOW | yes | read | `test_nest.c`: unused `stdarg.h` |  | done |
| 6.14 | 585 | LOW | yes | read | `test_nest.c`: small gaps |  | done |
| 6.15 | 589 | LOW | yes | read | `ReIr* token_defs`: typedef | D5 | done |
| 6.16 | 596 | HIGH → LOW | yes | ran | `building.md` names `test/compat.c`, which doesn't exist | D3 | done |
| 6.17 | 597 | HIGH → MED | yes | read | `ci.yml` packages files that no longer exist, never runs the examples | D6 | done, to be seen in the next CI run |
| 6.18 | 598 | MED | yes | read | `scripts/test` defaults to debug, `RULES.md` and `README.md` say release | D4 | done |
| 6.19 | 599 | MED → LOW | yes | read | `unzip` is required, but nothing uses it | remove it from `README.md` and `ci.yml` | done |
| 6.20 | 600 | MED | partly | ran | `scripts/coverage` leaves out `nest`, runs `.dSYM` | first part right, no `.dSYM` appears. Worse: it aborts, see N1 | done |
| 6.21 | 603 | MED → LOW | partly | ran | `amalgamate.rb`: empty name list; `-DXMALLOC_TRACE` with a generated header doesn't link | linking: yes. Empty list: every file has names today | done |
| 6.22 | 606 | MED → LOW | yes | read | `config.rb`: five unused leftovers |  | done |
| 6.23 | 612 | MED → LOW | yes | read | `config.in.rb`: `xmalloc.c` listed twice in 9 programs, `test_nest` doesn't depend on `nest` |  | done |
| 6.24 | 615 | LOW | yes | ran | `ruby config.rb relase` is accepted |  | done |
| 6.25 | 616 | LOW | yes | read | `config.rb`: link rule gets all flags |  | done |
| 6.26 | 622 | MED → LOW | yes | read | `test_examples`: no diff if `nest p` differs |  | done |
| 6.27 | 623 | MED | yes | read | `test_examples` ignores exit codes |  | done |
| 6.28 | 624 | LOW | yes | ran | `test_examples`: token names with spaces are cut |  | done |
| 6.29 | 625 | LOW | partly | read | `.g4` files in `test/examples/kotlin` | I kept them on purpose, as the official syntax: D7 | skip: kept, D7 |
| 6.30 | 626 | LOW | yes | read | no example has a `sorry` rule |  | done |

