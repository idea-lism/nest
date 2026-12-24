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
- a tag makes a release: `nest`, `README.md` and `LICENSE`
  - `vX.Y.Z-rc.N`, a candidate: `scripts/prove` runs first, on Linux. Nothing is built if it fails
  - `vX.Y.Z`: only on the commit of a published candidate
