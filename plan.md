# Refactor plan: remove → re-spec → re-implement

Read [status.md](status.md) for the pre-refactor audit. Specs are user area: propose spec changes, don't rewrite unilaterally.

## Goals

1. **LL(1) parser** replaces the PEG backend. No packrat memoization, no coloring, no token-array materialization for parsing.
2. **MIR code generator** replaces LLVM IR emission + clang: we emit [MIR](https://github.com/vnmakarov/mir), mir2c turns it into C. `nest c` output = one self-contained `<prefix>.h` (declarations + runtime + generated C). No clang anywhere, including nest's own bootstrap.
3. **Specs slimmed** to key ideas, data structures, interfaces.
4. **Syntax tweaks** so `.nest` grammars fit LL(1).

## Governing spec rules

Spec: key idea; key data structures & interfaces (a code sketch when it clarifies). Don't spec: anything inferable from the requirement; constraints nobody asked for; noise with no implementation effect. No C pseudocode of whole loops; no enum tables that duplicate headers 1:1; no transformation case-law (that belongs in code comments).

## Road

Each subsystem goes through the same three steps, never skipping:

1. **Remove** — delete the old code, spec, docs and tests. Don't port; old code is reference only.
2. **Update spec** — rewrite the spec to the target design, slim per the rules above. Decisions the spec can't settle go to the user, not into code.
3. **Re-implement** — build against the spec; tests assert spec invariants, not emitted text.

## Current state (verified)

- **Removed already:** PEG backend, LLVM IR backend, token tree, `nest` CLI, coloring, memtab, header_writer, dead specs.
- **Built and green:** `ustr`, `darray`, `bitset`, `symtab`, `xmalloc`, `re`, `re_ir`, `aut`, plus their tests. `ninja` succeeds.
- **Dormant, kept as reference:** `src/g4.c`, `src/g4.nest`.
- **Stale:** `specs/g4.md`, `doc/lex_tricks.md`. Old binaries in `build/*/` still get picked up by `scripts/test` and abort.
- **Missing:** runtime source, generators (`vpa_gen`, LL(1)), CLI. `codegen.c` only has the MIR → C step.

## Target architecture (end state)

```
.nest src → parse_nest (LL(1), self-hosted eventually) → ParseState
         → post_process (macro inline, VPA validation)
         → LL(1) analysis (FIRST/FOLLOW, conflict errors)
         → vpa_gen: per-scope DFA (NFA→DFA→minimize) → MIR
         → codegen: <prefix>.h = declarations + runtime + C translated from MIR (lexer + LL(1) parser)
         → runtime: embedded C (token streaming, parse stack, errors)
```

Survive: ustr/darray/bitset/symtab/xmalloc, re + re_ir, aut minus codegen, vpa core, parse + post_process cores, g4 (retargeted).

## Phases

State legend: `[ ] todo · [~] in progress · [x] done · [!] blocked (design decision needed)`. Update this table and append one-line notes under the phase as you work.

### Stage 1 — Remove

#### P0 — Clean the tree `[ ]`
- Delete stale build output (`rm -rf build`) so `scripts/test` stops running removed binaries; stale `.ll` / generated headers go with it.
- Delete stale specs: `g4.md` (18K of old case-law; rewrite from design).
- Delete the stale part of `doc/lex_tricks.md`, "Hooks" — it describes the PEG/clang world. Trial runs stay.
- Keep `src/g4.c` + `g4.nest` as dormant fixtures for later phases. Do not build or repair them.
- Keep `.tmp/reports/parser_stack.md` and `codegen_stack.md` until their phases land.

Accept: no live spec/doc mentions `irwriter`, `peg_*`, `clang`, `token_tree`, `memtab`, `coloring`; `ruby config.rb debug && ninja && scripts/test debug` green from a clean tree.

#### P1 — Verify survivor specs `[ ]`
Mechanical, no design: check each survivor still matches its implementation and fits the governing rules. Fix only drift, no behavior change.
- utils: `ustr.md`, `darray.md`, `bitset.md`, `symtab.md`, `xmalloc.md`
- regex: `re.md`, `re_ir.md`, `aut.md`
- front half: `parse.md`, `post_process.md` (drop PEG-only checks if any remain)

Accept: every built module has a spec that names its invariants; impl unchanged.

### Stage 2 — Update specs

#### P2 — New backend specs `[!]` (needs design decisions, see below)
Write, from the target design, not from old code:
- `vpa.md` — done.
- `codegen.md` — generated functions and MIR → C drafted. Runtime interface settled in `vpa.md`, `ll.md`, `tree.md`.
- `ll.md` — interface drafted. FIRST/FOLLOW analysis, conflict = compile error, parse program / token streaming, recovery.
- `tree.md` — drafted.
- `cli.md`, `example_test.md` — done.
- `g4.md` — slim to the mapping key ideas to the LL(1) form.
- `doc/nest_syntax.md` — done.

Blocked until the user settles: runtime interface, syntax tweaks, g4 emission target. Record answers in the spec itself; do not guess.

Accept: spec set complete; a reader can implement the backend from specs alone; no references to removed machinery.

### Stage 3 — Re-implement

#### P3 — Lexer codegen `[~]`
Done: `aut_gen.c` (DFAs → one MIR scanner), `vpa_gen.c` (scopes, actions), `lexer.c` (runtime). Edits reuse old scopes ([tree](specs/tree.md)). `parse.c` reads `.nest` files, `post_process.c` checks them. The parser generated from `bootstrap.nest` reads itself. `nest v` and `nest c` work (`header_gen.c`). `<PREFIX>_MAIN` (`main_gen.c`) and `scripts/test_examples` run the examples; `kotlin` is still `[[peg]]`. `nest l` and `nest p` run on the JIT (`run.c`, `print.c`), hooks through `%example`. `nest h` and `nest r` print the docs.

`vpa_gen`: scoped regex → NFA → DFA → minimize → MIR, run with MIR's JIT. Implement `nest l`.

Accept: `nest l` on calc/json token definitions prints the expected token list; differential test vs a reference matcher.

#### P4 — LL(1) parser `[~]`
Done: `ll.c` (table, grammar errors), `ll_gen.c` (MIR), `ll_parser.c` and `tree.c` (runtime), `tree_gen.c` (getters).

FIRST/FOLLOW with conflict errors carrying rule/line; prediction emitted as MIR; runtime parses the token stream. Implement `nest c`.

Accept: calc + clike + json parse via generated C; conflict grammars fail with rule/line; brute-force FIRST/FOLLOW cross-check.

#### P5 — Bootstrap `[ ]`
Rebuild nest itself with its own output: no clang, `nest_lex` generated at build time, then the full grammar. Sync `specs/bootstrap.nest` ↔ the implemented grammar.

Accept: nest builds from source with only cc; bootstrap grammar parses itself.

#### P6 — g4 retarget + kotlin `[!]` (blocked: P4, g4 emission target)
Emission half of `g4.c` targets the LL(1) form; regenerate the kotlin grammar. Compile and run it, or consciously drop it.

Kotlin is done by hand (`test/examples/kotlin`): 119 of the 174 official parser rules are not LL(1), and context moves into scopes of the lexer.
Open: whether an importer is still worth it.

#### P7 — Fixtures, tests, benchmarks `[x]`
Done: `examples/simple_nest`, `scripts/test_examples`, `benchmark/run.rb`.

Restore `examples/`, `test/examples/`, `benchmark/` against the new pipeline. Test bar from status.md "Lessons for the new backend": property/differential tests on spec invariants; execute generated code; no text-grep, presence-only, new/del tests. Fix stale link lines in the example/bench runners; decide the comparison set.

Accept: `scripts/test`, `scripts/test_examples`, `benchmark/run.rb` green in debug and release, ASAN clean, coverage reviewed.

#### P8 — Close-out `[ ]`
Regenerate AGENTS.md (fix drift noted in status.md), rewrite README (drop GVN/clang story), final spec review pass, close status.md.

Accept: docs describe only the shipped pipeline; status.md closed.

## Working method

- Read status.md → plan.md → the phase's specs before editing. Update the phase state and notes as you go.
- Hit an unspecified behavior? Ask the user; specs are user area. Don't infer design from deleted code.
- Big investigations: spawn a sub-agent (`pi -p --no-session "<read-only task>"`) writing a report under `.tmp/reports/`, then build on it.
- Tests for surviving code (ustr/re/aut/...) are the template for the new backend: boundary tables, error messages + position, property checks.
