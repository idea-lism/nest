- Use Ruby to config -- `config.rb` loads `config.in.rb`, create `build.ninja` by environment
  - `config.rb` should be universal -- as if it can be used in other projects
  - `config.in.rb` should be simple, just:
    - what target wants what sources
    - what extra flags / cflags should be used in different envs
  - controls: `config.rb debug` and `config.rb release` generates different results
  - for download task, use Ruby's builtin open-uri to download

Additional verifications:

- ASAN
- OOM & leak tracing with XMALLOC / XFREE (see also xmalloc.md)
- Test coverage

CI:

- .github/workflows/ci.yml runs `scripts/test` on macOS, Linux and Windows
- a release takes two tags on the same commit:
  1. `vX.Y.Z-rc.N`, a candidate: .github/workflows/prove.yml runs `scripts/prove` on Linux, nothing else
  2. `vX.Y.Z`: ci.yml makes the release, with `nest`, `README.md` and `LICENSE`. It fails if no candidate has passed
