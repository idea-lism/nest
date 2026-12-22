#include "ll_gen.h"
#include "darray.h"
#include "ll_intern.h"
#include "ll_parser.h"

#include <stdlib.h>

// Values up to `last` (and above the previous range) go to `target`.
typedef struct {
  int32_t last;
  MIR_label_t target;
} Range;
typedef Range* Ranges;

typedef struct {
  MIR_item_t proto;
  MIR_item_t import;
} Callee;

typedef struct {
  MIR_context_t ctx;
  Bitset* literals;
  MIR_item_t func;
  MIR_op_t parser;
  MIR_op_t symbol;
  MIR_op_t term_id;
  MIR_reg_t symbols; // what ll_push returns
  Callee push;
  Callee enter;
  Callee choose;
  Callee drop;
} Gen;

static void _emit(Gen* g, MIR_insn_t insn) { MIR_append_insn(g->ctx, g->func, insn); }

static MIR_op_t _int(Gen* g, int64_t value) { return MIR_new_int_op(g->ctx, value); }

static Callee _callee(MIR_context_t ctx, const char* name, const char* proto_name, size_t ret_size, size_t arg_size) {
  MIR_type_t ret = MIR_T_I64;
  MIR_var_t args[] = {{MIR_T_I64, "parser", 0}, {MIR_T_I64, "a", 0}, {MIR_T_I64, "b", 0}};
  return (Callee){MIR_new_proto_arr(ctx, proto_name, ret_size, &ret, arg_size, args), MIR_new_import(ctx, name)};
}

// Binary search over ranges[from..to].
static void _dispatch(Gen* g, MIR_op_t value, Ranges ranges, size_t from, size_t to) {
  if (from == to) {
    _emit(g, MIR_new_insn(g->ctx, MIR_JMP, MIR_new_label_op(g->ctx, ranges[from].target)));
    return;
  }
  size_t mid = (from + to) / 2;
  MIR_label_t low = MIR_new_label(g->ctx);
  _emit(g, MIR_new_insn(g->ctx, MIR_BLE, MIR_new_label_op(g->ctx, low), value, _int(g, ranges[mid].last)));
  _dispatch(g, value, ranges, mid + 1, to);
  _emit(g, low);
  _dispatch(g, value, ranges, from, mid);
}

static void _production(Gen* g, LlRow* row, LlProduction* production, bool is_scope) {
  MIR_context_t ctx = g->ctx;
  if (production->choice) {
    _emit(g, MIR_new_call_insn(ctx, 5, MIR_new_ref_op(ctx, g->choose.proto), MIR_new_ref_op(ctx, g->choose.import),
                               g->parser, _int(g, row->choice_offset), _int(g, production->choice)));
  }
  if (production->is_node) {
    _emit(g, MIR_new_call_insn(ctx, 4, MIR_new_ref_op(ctx, g->enter.proto), MIR_new_ref_op(ctx, g->enter.import),
                               g->parser, _int(g, (row->choice_bitsize + 7) / 8)));
  }
  size_t symbol_size = darray_size(production->symbols);
  size_t leave_size = production->is_node && !is_scope; // ll_end closes scopes
  if (symbol_size + leave_size) {
    _emit(g,
          MIR_new_call_insn(ctx, 5, MIR_new_ref_op(ctx, g->push.proto), MIR_new_ref_op(ctx, g->push.import),
                            MIR_new_reg_op(ctx, g->symbols), g->parser, _int(g, (int64_t)(symbol_size + leave_size))));
  }
  for (size_t i = 0; i < symbol_size + leave_size; i++) {
    int32_t symbol = LL_LEAVE;
    if (i >= leave_size) {
      size_t at = symbol_size + leave_size - 1 - i;
      symbol = production->symbols[at];
      if (symbol > 0 && bitset_contains(g->literals, (uint32_t)symbol) && (int32_t)at != production->lhs_at) {
        symbol |= LL_NOT_STORED;
      }
    }
    MIR_op_t slot = MIR_new_mem_op(ctx, MIR_T_I32, (MIR_disp_t)(i * sizeof(int32_t)), g->symbols, 0, 1);
    _emit(g, MIR_new_insn(ctx, MIR_MOV, slot, _int(g, symbol)));
  }
}

// The last production is the default: a wrong term is then rejected by the first token symbol it meets.
static void _row(Gen* g, LlRow* row, int32_t term_size, bool is_scope) {
  size_t production_size = darray_size(row->productions);
  MIR_label_t* targets = darray_new(sizeof(MIR_label_t), production_size);
  for (size_t i = 0; i < production_size; i++) {
    targets[i] = MIR_new_label(g->ctx);
  }
  if (production_size > 1) {
    Ranges ranges = darray_new(sizeof(Range), 0);
    for (int32_t term_id = 0; term_id < term_size; term_id++) {
      size_t i = 0;
      while (i + 1 < production_size && !bitset_contains(row->productions[i].predict, (uint32_t)term_id)) {
        i++;
      }
      size_t range_size = darray_size(ranges);
      if (range_size && ranges[range_size - 1].target == targets[i]) {
        ranges[range_size - 1].last = term_id;
      } else {
        darray_push(ranges, ((Range){term_id, targets[i]}));
      }
    }
    _dispatch(g, g->term_id, ranges, 0, darray_size(ranges) - 1);
    darray_del(ranges);
  }
  for (size_t i = 0; i < production_size; i++) {
    _emit(g, targets[i]);
    _production(g, row, &row->productions[i], is_scope);
    _emit(g, MIR_new_ret_insn(g->ctx, 0));
  }
  darray_del(targets);
}

static int _compare_ranges(const void* a, const void* b) { return ((const Range*)a)->last - ((const Range*)b)->last; }

static int32_t _term_size(LlTable* t) {
  int32_t term_size = 1;
  for (size_t i = 0; i < darray_size(t->rows); i++) {
    for (size_t j = 0; j < darray_size(t->rows[i].productions); j++) {
      LlSymbols symbols = t->rows[i].productions[j].symbols;
      for (size_t k = 0; k < darray_size(symbols); k++) {
        term_size = symbols[k] >= term_size ? symbols[k] + 1 : term_size;
      }
    }
  }
  return term_size;
}

MIR_item_t ll_gen(MIR_context_t ctx, LlTable* table, Bitset* literals) {
  Gen g = {
      .ctx = ctx,
      .literals = literals,
      .push = _callee(ctx, "ll_push", "p_ll_push", 1, 2),
      .enter = _callee(ctx, "ll_enter", "p_ll_enter", 0, 2),
      .choose = _callee(ctx, "ll_choose", "p_ll_choose", 0, 3),
      .drop = _callee(ctx, "ll_drop", "p_ll_drop", 0, 1),
  };
  MIR_var_t args[] = {{MIR_T_I64, "parser", 0}, {MIR_T_I64, "symbol", 0}, {MIR_T_I64, "term_id", 0}};
  g.func = MIR_new_func_arr(ctx, "ll_expand", 0, NULL, 3, args);
  MIR_func_t func = g.func->u.func;
  g.parser = MIR_new_reg_op(ctx, MIR_reg(ctx, "parser", func));
  g.symbol = MIR_new_reg_op(ctx, MIR_reg(ctx, "symbol", func));
  g.term_id = MIR_new_reg_op(ctx, MIR_reg(ctx, "term_id", func));
  g.symbols = MIR_new_func_reg(ctx, func, MIR_T_I64, "symbols");

  // A scope's rule is expanded by scope id, any other row by its symbol.
  size_t row_size = darray_size(table->rows);
  Ranges ranges = darray_new(sizeof(Range), row_size);
  for (size_t i = 0; i < row_size; i++) {
    ranges[i] = (Range){-(int32_t)i - 1, MIR_new_label(ctx)};
  }
  for (size_t scope_id = 1; scope_id < darray_size(table->scope_rows); scope_id++) {
    if (table->scope_rows[scope_id]) {
      ranges[-table->scope_rows[scope_id] - 1].last = (int32_t)scope_id;
    }
  }
  Ranges sorted = darray_concat(darray_new(sizeof(Range), 0), ranges);
  qsort(sorted, row_size, sizeof(Range), _compare_ranges);
  _dispatch(&g, g.symbol, sorted, 0, row_size - 1);

  int32_t term_size = _term_size(table);
  for (size_t i = 0; i < row_size; i++) {
    LlRow* row = &table->rows[i];
    _emit(&g, ranges[i].target);
    if (darray_size(row->productions)) {
      _row(&g, row, term_size, ranges[i].last > 0);
      continue;
    }
    // sorry
    _emit(&g, MIR_new_call_insn(ctx, 4, MIR_new_ref_op(ctx, g.enter.proto), MIR_new_ref_op(ctx, g.enter.import),
                                g.parser, _int(&g, 0)));
    _emit(&g,
          MIR_new_call_insn(ctx, 3, MIR_new_ref_op(ctx, g.drop.proto), MIR_new_ref_op(ctx, g.drop.import), g.parser));
    _emit(&g, MIR_new_ret_insn(ctx, 0));
  }
  darray_del(sorted);
  darray_del(ranges);
  MIR_finish_func(ctx);
  return g.func;
}
