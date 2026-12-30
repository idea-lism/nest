- Use Ruby to config -- `config.rb` loads `config.in.rb`, create `build.ninja` by environment
  - `config.rb` should be universal -- as if it can be used in other projects
  - `config.in.rb` should be simple, just:
    - what target wants what sources
    - what extra flags / cflags should be used in different envs
  - controls: `config.rb debug` and `config.rb release` generates different results
  - for download task, use Ruby's builtin open-uri to download
- `nest` contains the runtime as a wasm module ([wasm](wasm.md)). `$CC`, a clang with target wasm64, compiles it, and
  `wasm-ld`, next to that clang or in `PATH`, links it. That is part of LLVM's `lld`. No libc or SDK for wasm is needed.
  - only for building `nest`: a released `nest` needs neither of them

Additional verifications:

- ASAN
- OOM & leak tracing with XMALLOC / XFREE (see also xmalloc.md)
- Test coverage

CI:

- .github/workflows/ci.yml runs `scripts/test` on macOS, Linux and Windows, and `scripts/test_wasm` on Linux
- a release takes two tags on the same commit:
  1. `vX.Y.Z-rc.N`, a candidate, on Linux: .github/workflows/prove.yml runs `scripts/prove`, .github/workflows/wasm.yml the
     tests of the VS Code extension, and `tsc` on the types of `nest w`
  2. `vX.Y.Z`: ci.yml makes the release, with `nest`, `README.md` and `LICENSE`. It fails if no candidate has passed both
