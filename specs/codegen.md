# Code generation

Lexers and parsers are generated as [MIR](https://github.com/vnmakarov/mir). The runtime is plain C.

- `nest c`: one header. Declarations, then under `<PREFIX>_IMPLEMENTATION` the runtime source + the MIR module as C, by mir2c.
- `nest l`, `nest p`: the same module, by MIR's JIT.
- The runtime is `ustr`, `darray`, `tree`, `ll_parser` and `lexer`. In the header it is `static`, and the user only sees functions with the prefix: `calc_tree_new`, `calc_tree_del`, `calc_ustr_new`, `calc_ustr_del`, `calc_parse`, `calc_edit`, and the getters.
- DFAs and the LL(1) prediction table become branches, not data tables.

```c
void codegen_write_c(MIR_context_t ctx, MIR_module_t module, const char* runtime, FILE* out);
```

## mir2c limits

- Pass pointers as `i64`; runtime functions take `int64_t`.
- No `switch`.
- No `uge`: it is printed as `>`. The branch `ubge` is fine.

## Tests

- A module behaves the same through the JIT and as compiled C.
- Generated scanners agree with a reference matcher on random regexps and inputs.
