// Runs a program of grammar.nest and prints its variables: how to use a parser made by `nest c`.
#define CALC_IMPLEMENTATION
#include "calc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  CalcSlice name;
  int64_t value;
} Var;

static const char* text;
static Var vars[256];
static int32_t var_size;

static Var* find_var(CalcRef name) {
  CalcSlice s = calc_slice(text, calc_span(name));
  for (int32_t i = 0; i < var_size; i++) {
    if (vars[i].name.size == s.size && memcmp(vars[i].name.s, s.s, (size_t)s.size) == 0) {
      return &vars[i];
    }
  }
  if (var_size == sizeof(vars) / sizeof(vars[0])) {
    fputs("too many variables\n", stderr);
    exit(1);
  }
  vars[var_size] = (Var){s, 0};
  return &vars[var_size++];
}

static int64_t eval_expr(CalcRef ref);

static int64_t eval_factor(CalcRef ref) {
  CalcFactor factor = calc_factor_get(ref);
  if (factor.is.number) {
    return strtoll(calc_slice(text, calc_span(factor.number)).s, NULL, 10);
  }
  if (factor.is.name) {
    return find_var(factor.name)->value;
  }
  return factor.is.negative ? -eval_factor(factor.factor) : eval_expr(factor.expr);
}

// `factor+<product_op>`: one list, calc_next goes from factor to factor, or from operator to operator.
static int64_t eval_product(CalcRef ref) {
  CalcProduct product = calc_product_get(ref);
  int64_t value = eval_factor(product.factor);
  CalcRef factor = product.factor;
  for (CalcRef op = product.product_op; !op.empty; op = calc_next(op)) {
    factor = calc_next(factor);
    int64_t right = eval_factor(factor);
    CalcProductOp kind = calc_product_op_get(op);
    if (kind.is.mul) {
      value *= right;
    } else if (right == 0) {
      fputs("division by zero\n", stderr);
      exit(1);
    } else {
      value = kind.is.div ? value / right : value % right;
    }
  }
  return value;
}

static int64_t eval_sum(CalcRef ref) {
  CalcSum sum = calc_sum_get(ref);
  int64_t value = eval_product(sum.product);
  CalcRef product = sum.product;
  for (CalcRef op = sum.sum_op; !op.empty; op = calc_next(op)) {
    product = calc_next(product);
    int64_t right = eval_product(product);
    value = calc_sum_op_get(op).is.add ? value + right : value - right;
  }
  return value;
}

static int64_t eval_expr(CalcRef ref) {
  CalcExpr expr = calc_expr_get(ref);
  int64_t left = eval_sum(expr.sum);
  if (expr.compare.empty) {
    return left;
  }
  CalcCompare compare = calc_compare_get(expr.compare);
  int64_t right = eval_sum(compare.sum);
  CalcCompareOp op = calc_compare_op_get(compare.compare_op);
  return op.is.eq   ? left == right
         : op.is.ne ? left != right
         : op.is.lt ? left < right
         : op.is.gt ? left > right
         : op.is.le ? left <= right
                    : left >= right;
}

static bool holds(CalcRef condition) { return eval_expr(calc_condition_get(condition).expr) != 0; }

static void run(CalcRef stmt);

static void run_block(CalcRef block) { run(calc_block_get(block).stmt); }

// This statement and the ones behind it
static void run(CalcRef ref) {
  for (; !ref.empty; ref = calc_next(ref)) {
    CalcStmt stmt = calc_stmt_get(ref);
    if (stmt.is.assign) {
      int64_t value = eval_expr(stmt.expr);
      find_var(stmt.name)->value = value;
    } else if (stmt.is.while_stmt) {
      while (holds(stmt.condition)) {
        run_block(stmt.block);
      }
    } else if (holds(stmt.condition)) {
      run_block(stmt.block);
    } else if (!stmt.else_block.empty) {
      run_block(calc_else_block_get(stmt.else_block).block);
    }
  }
}

int main(void) {
  static char program[1 << 16];
  char* ustr = calc_ustr_new(fread(program, 1, sizeof(program), stdin), program);
  if (!ustr) {
    fputs("the program is not UTF-8\n", stderr);
    return 1;
  }
  text = ustr;
  CalcTree* tree = calc_tree_new();
  CalcVersion version = calc_parse(tree, text, (CalcUser){0});
  int32_t error_size;
  CalcError* errors = calc_errors(tree, version, &error_size);
  for (int32_t i = 0; i < error_size; i++) {
    CalcSlice before = calc_slice(text, (CalcSpan){0, errors[i].span.start});
    int32_t line = 1;
    for (int32_t j = 0; j < before.size; j++) {
      line += before.s[j] == '\n';
    }
    fprintf(stderr, "line %d: error in %s\n", line, calc_tok_name(errors[i].scope_id));
  }
  free(errors);
  if (!error_size) {
    run(calc_main_get(calc_root(tree, version)).stmt);
    for (int32_t i = 0; i < var_size; i++) {
      printf("%.*s = %lld\n", (int)vars[i].name.size, vars[i].name.s, (long long)vars[i].value);
    }
  }
  calc_tree_del(tree);
  calc_ustr_del(ustr);
  return error_size > 0;
}
