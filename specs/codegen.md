# Code generation

Lexers and parsers are generated as [MIR](https://github.com/idea-lism/mir), our fork with a wasm target. The runtime is
plain C.

- `nest c`: one header. Declarations, then under `<PREFIX>_IMPLEMENTATION` the runtime source + the MIR module as C, by mir2c.
- `nest l`, `nest p`, `nest s`: the same module, by MIR's JIT.
- `nest w`: the same module as a wasm module, ahead of time, inside a JS module ([wasm](wasm.md)).
- The runtime is `ustr`, `darray`, `tree`, `ll_parser` and `lexer`. In the header it is `static`, and the user only sees functions with the prefix ([cli](cli.md)), so two parsers fit in one program.
- DFAs and the LL(1) prediction table become branches, not data tables.

```c
void codegen_write_c(MIR_context_t ctx, MIR_module_t module, FILE* out); // behind the runtime
void codegen_write_wasm(MIR_context_t ctx, MIR_module_t module, FILE* out);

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

## MIR's wasm target

Only an output format next to mir2c. No JIT: MIR itself never runs as wasm.

```c
void MIR_module2wasm(MIR_context_t ctx, FILE* f, MIR_module_t m); // finished, not loaded or linked
```

- Out comes one complete wasm64 module, without a start function or data.
- Functions of the module are exported by name. Imports come from module `env`, with the type of their proto, and so
  does `memory`.
- `i64` stays `i64`. So is an address.
- Instructions that nest generates: `MOV`, also of an `i32` to memory, `AND`, `EQ`, `NE`, `BEQ`, `BLE`, `BF`, `JMP`,
  `CALL`, `RET`, and labels. Another one is a fatal error, not wrong code.
- Labels are jumped to in any order, forward and backward: DFA states form arbitrary graphs.
- One pass without optimization is enough. The kotlin grammar gives 360 KB, and the workbench compiles it after each
  change.

## Tests

- A module behaves the same through the JIT and as compiled C.
- Generated scanners agree with a reference matcher on random regexps and inputs.
