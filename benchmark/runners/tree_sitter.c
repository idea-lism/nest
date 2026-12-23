// -DLANG=tree_sitter_<name>
#include "bench.h"

#include <tree_sitter/api.h>

const TSLanguage* LANG(void);

static const int bench_has_edits = 1;

static TSParser* parser;
static TSTree* tree;

static void parse(const char* s, size_t size) {
  TSTree* old = tree;
  tree = ts_parser_parse_string(parser, old, s, (uint32_t)size);
  ts_tree_delete(old);
  if (ts_node_has_error(ts_tree_root_node(tree))) {
    bench_fail();
  }
}

static void bench_open(const char* s, size_t size) {
  parser = ts_parser_new();
  if (!ts_parser_set_language(parser, LANG())) {
    fputs("wrong tree-sitter version\n", stderr);
    exit(1);
  }
  tree = NULL;
  parse(s, size);
}

static void bench_close(void) {
  ts_tree_delete(tree);
  ts_parser_delete(parser);
}

static void bench_parse(const char* s, size_t size) {
  bench_open(s, size);
  bench_close();
}

static void bench_edit(const char* s, size_t size, BenchEdit e) {
  TSInputEdit edit = {
      .start_byte = (uint32_t)e.at,
      .old_end_byte = (uint32_t)e.at,
      .new_end_byte = (uint32_t)e.at + 1,
      .start_point = {e.row, e.col},
      .old_end_point = {e.row, e.col},
      .new_end_point = {e.row, e.col + 1},
  };
  ts_tree_edit(tree, &edit);
  parse(s, size);
}
