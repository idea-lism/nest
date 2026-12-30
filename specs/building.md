- Use Ruby to config -- `config.rb` loads `config.in.rb`, create `build.ninja` by environment
  - `config.rb` should be universal -- as if it can be used in other projects
  - `config.in.rb` should be simple, just:
    - what target wants what sources
    - what extra flags / cflags should be used in different envs
  - controls: `config.rb debug` and `config.rb release` generates different results
  - for download task, use Ruby's builtin open-uri to download
- `nest` contains the runtime as a wasm module ([wasm](wasm.md)). `$CC`, a clang with target wasm64, compiles it, and
  `scripts/mini-wasm-ld.rb` links it: LLVM's `lld` is not needed. No libc or SDK for wasm is needed.
  - only for building `nest`: a released `nest` doesn't need that clang

Additional verifications:

- ASAN
- OOM & leak tracing with XMALLOC / XFREE (see also xmalloc.md)
- Test coverage

CI:

- .github/workflows/ci.yml runs `scripts/test` on Linux and Windows, and `scripts/test_wasm` on Linux. macos.yml does macOS,
  only by hand
- `ninja package` makes the package of a platform, with `nest`, `README.md` and `LICENSE`
- `scripts/release vX.Y.Z` makes a release with the macOS package. Its tag starts ci.yml, which adds the others, prove.yml
  (`scripts/prove`) and wasm.yml (tests of the VS Code extension, and `tsc` on the types of `nest w`). None waits for
  another: a failed release is deleted by hand
