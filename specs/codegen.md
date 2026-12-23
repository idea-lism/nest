# Code generation

Lexers and parsers are generated as [MIR](https://github.com/vnmakarov/mir). The runtime is plain C.

- `nest c`: one header. Declarations, then under `<PREFIX>_IMPLEMENTATION` the runtime source + the MIR module as C, by mir2c.
- `nest l`, `nest p`: the same module, by MIR's JIT.
- The runtime is `ustr`, `darray`, `tree`, `ll_parser` and `lexer`. In the header it is `static`, and the user only sees functions with the prefix ([cli](cli.md)), so two parsers fit in one program.
- DFAs and the LL(1) prediction table become branches, not data tables.

```c
void codegen_write_c(MIR_context_t ctx, MIR_module_t module, FILE* out); // behind the runtime

// Values up to `last`, and above the previous range, go to `target`.
typedef struct {
  int32_t last;
  MIR_label_t target;
} CodegenRange;
typedef CodegenRange* CodegenRanges;

// Jump by value, with a binary search. Ranges are ascending, the last one also takes everything above.
void codegen_branch(MIR_context_t ctx, MIR_item_t func, MIR_op_t value, CodegenRanges ranges);

// Write a piece of C: `$` stands for the prefix, `@` for the prefix in camel case.
void codegen_template(FILE* out, const char* prefix, const char* text);
void codegen_camel(FILE* out, const char* name); // foo_bar => FooBar
```

## mir2c limits

- Pass pointers as `i64`; runtime functions take `int64_t`.
- No `switch`.
- No `uge`: it is printed as `>`. The branch `ubge` is fine.

## Tests

- A module behaves the same through the JIT and as compiled C.
- Generated scanners agree with a reference matcher on random regexps and inputs.
