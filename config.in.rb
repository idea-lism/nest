fetch "build",
  from: "https://raw.githubusercontent.com/sheredom/subprocess.h/b49c56e9fe214488493021017bf3954b91c7c1f5",
  files: %w[subprocess.h]

MIR_COMMIT = "c2ae8a86c62969899af3d5bdfa2d4b56afe1eb31"
MIR_DIR = "build/mir-#{MIR_COMMIT[0, 8]}" # a new commit gets a new download

fetch MIR_DIR,
  from: "https://raw.githubusercontent.com/vnmakarov/mir/#{MIR_COMMIT}",
  files: %w[
    LICENSE
    mir.c mir.h mir-interp.c mir-alloc.h mir-alloc-default.c mir-code-alloc.h mir-code-alloc-default.c
    mir-bitmap.h mir-dlist.h mir-hash.h mir-htab.h mir-reduce.h mir-varr.h
    mir-aarch64.c mir-aarch64.h mir-x86_64.c mir-x86_64.h
    mir-gen.c mir-gen.h mir-gen-aarch64.c mir-gen-x86_64.c real-time.h
    mir2c/mir2c.c mir2c/mir2c.h
  ]

lib "mir",
  srcs: %W[#{MIR_DIR}/mir.c #{MIR_DIR}/mir-gen.c #{MIR_DIR}/mir2c/mir2c.c],
  cflags: "-std=gnu11 -w -fno-sanitize=alignment", # it loads misaligned ints on x86, where that is fine
  includes: [MIR_DIR]

lib "ustr",
  srcs: %w[src/ustr.c src/ustr_neon.c src/ustr_avx.c src/xmalloc.c]

amalgamate "build/nest_runtime.c",
  src: %w[src/xmalloc.c src/ustr.c src/ustr_neon.c src/ustr_avx.c src/darray.c src/tree.c src/ll_parser.c src/lexer.c],
  include_dirs: %w[src],
  static: true

gen_str_header "build/nest_runtime.inc", from: "build/nest_runtime.c"
gen_str_header "build/nest_syntax.inc", from: "doc/nest_syntax.md"
gen_str_header "build/nest_tricks.inc", from: "doc/lex_tricks.md"
gen_str_header "build/nest_usage.inc", from: "doc/usage.md"
gen_str_header "build/nest_reference.inc", from: "specs/bootstrap.nest"

exe "nest",
  srcs: %w[src/nest.c src/run.c src/print.c src/lexer.c src/ll_parser.c src/tree.c src/header_gen.c src/main_gen.c src/tree_gen.c src/post_process.c src/parse.c src/c_keyword.c src/vpa_gen.c src/ll.c src/ll_gen.c src/aut_gen.c src/aut.c src/re.c src/re_ir.c src/symtab.c src/codegen.c src/bitset.c src/darray.c],
  deps: %w[ustr mir],
  order_deps: %w[build/nest_runtime.inc build/nest_syntax.inc build/nest_tricks.inc build/nest_usage.inc build/nest_reference.inc]

exe "bench_ustr",
  srcs: %w[test/bench_ustr.c src/ustr_naive.c],
  deps: %w[ustr]

exe "test_ustr",
  srcs: %w[test/test_ustr.c],
  deps: %w[ustr]

exe "test_xmalloc",
  srcs: %w[test/test_xmalloc.c src/xmalloc.c]

exe "test_darray",
  srcs: %w[test/test_darray.c src/darray.c src/xmalloc.c]

exe "test_bitset",
  srcs: %w[test/test_bitset.c src/bitset.c src/xmalloc.c]

exe "test_symtab",
  srcs: %w[test/test_symtab.c src/symtab.c src/darray.c src/xmalloc.c]

exe "test_aut",
  srcs: %w[test/test_aut.c src/bitset.c src/darray.c src/xmalloc.c]

exe "test_aut_gen",
  srcs: %w[test/test_aut_gen.c src/aut_gen.c src/aut.c src/re.c src/re_ir.c src/codegen.c src/bitset.c src/darray.c],
  deps: %w[ustr mir]

exe "test_vpa_gen",
  srcs: %w[test/test_vpa_gen.c src/vpa_gen.c src/lexer.c src/tree.c src/aut_gen.c src/aut.c src/re.c src/re_ir.c src/symtab.c src/codegen.c src/bitset.c src/darray.c],
  deps: %w[ustr mir]

exe "test_lexer",
  srcs: %w[test/test_lexer.c src/lexer.c src/vpa_gen.c src/ll_parser.c src/tree.c src/ll.c src/ll_gen.c src/aut_gen.c src/aut.c src/re.c src/re_ir.c src/symtab.c src/codegen.c src/bitset.c src/darray.c],
  deps: %w[ustr mir]

exe "test_re",
  srcs: %w[test/test_re.c src/re.c src/aut.c src/bitset.c src/darray.c],
  deps: %w[ustr]

exe "test_re_ir",
  srcs: %w[test/test_re_ir.c src/re.c src/re_ir.c src/aut.c src/bitset.c src/darray.c],
  deps: %w[ustr]

exe "test_c_keyword",
  srcs: %w[test/test_c_keyword.c src/c_keyword.c]

exe "test_ll",
  srcs: %w[test/test_ll.c src/bitset.c src/darray.c src/xmalloc.c]

exe "test_ll_parser",
  srcs: %w[test/test_ll_parser.c src/tree.c src/ll.c src/ll_gen.c src/codegen.c src/bitset.c src/darray.c src/xmalloc.c],
  deps: %w[mir]

exe "test_tree",
  srcs: %w[test/test_tree.c src/tree.c src/darray.c src/xmalloc.c]

exe "test_tree_gen",
  srcs: %w[test/test_tree_gen.c src/tree_gen.c src/symtab.c src/ll_parser.c src/tree.c src/ll.c src/ll_gen.c src/codegen.c src/bitset.c src/darray.c src/xmalloc.c],
  deps: %w[mir]

exe "test_parse",
  srcs: %w[test/test_parse.c src/parse.c src/ll.c src/aut_gen.c src/aut.c src/re.c src/re_ir.c src/symtab.c src/codegen.c src/bitset.c src/darray.c],
  deps: %w[ustr mir]

exe "test_post_process",
  srcs: %w[test/test_post_process.c src/post_process.c src/parse.c src/c_keyword.c src/ll.c src/aut.c src/re.c src/re_ir.c src/symtab.c src/bitset.c src/darray.c],
  deps: %w[ustr]

generate "#{BUILDDIR}/boot.h",
  from: %W[#{BUILDDIR}/nest specs/bootstrap.nest],
  cmd: "cd #{BUILDDIR} && ./nest c ../../specs/bootstrap.nest -p boot"

lib "bootstrap_dump",
  srcs: %w[test/bootstrap_dump_generated.c test/boot.c],
  cflags: "#{BASE_CFLAGS} -I#{BUILDDIR}",
  order_deps: %W[#{BUILDDIR}/boot.h]

exe "test_bootstrap",
  srcs: %w[test/test_bootstrap.c test/bootstrap_dump.c src/parse.c src/aut.c src/re.c src/re_ir.c src/symtab.c src/bitset.c src/darray.c],
  deps: %w[bootstrap_dump ustr]

exe "test_nest", # runs `nest`
  srcs: %w[test/test_nest.c],
  order_deps: %W[#{BUILDDIR}/nest]

exe "test_codegen",
  srcs: %w[test/test_codegen.c src/codegen.c src/darray.c src/xmalloc.c],
  deps: %w[mir]

debug    cflags: "-O0 -g -fsanitize=address -fsanitize=undefined -DXMALLOC_TRACE"
release  cflags: "-O2"
coverage cflags: "-O0 -g -fprofile-instr-generate -fcoverage-mapping"
