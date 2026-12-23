#include "re_ir.h"
#include "darray.h"

void re_ir_free(ReIr ir) { darray_del(ir); }

ReIr re_ir_new(void) { return darray_new(sizeof(ReIrOp), 0); }

ReIr re_ir_clone(ReIr src) {
  if (!src) {
    return NULL;
  }
  return darray_concat(re_ir_new(), src);
}

ReIr re_ir_emit(ReIr ir, ReIrKind kind, int32_t start, int32_t end, int32_t line, int32_t col) {
  darray_push(ir, ((ReIrOp){.kind = kind, .start = start, .end = end, .line = line, .col = col}));
  return ir;
}

// --- re_ir_validate: frag ref validation ---

typedef int32_t* FragIds;

typedef struct {
  ReFrags frags;
  FragIds ref_stack; // frag_ids for recursion detect
  ReIrValidateResult result;
} ValidateCtx;

static void _validate_ir(ValidateCtx* ctx, ReIr ir);

static void _validate_frag_ref(ValidateCtx* ctx, ReIrOp* op) {
  int32_t frag_id = op->start;
  if (frag_id < 0 || (size_t)frag_id >= darray_size(ctx->frags) || !ctx->frags[frag_id]) {
    ctx->result.err_type = RE_IR_ERR_MISSING_FRAG_ID;
    ctx->result.frag_id = frag_id;
    ctx->result.line = op->line;
    ctx->result.col = op->col;
    return;
  }
  // check recursion
  int32_t stack_size = (int32_t)darray_size(ctx->ref_stack);
  for (int32_t i = 0; i < stack_size; i++) {
    if (ctx->ref_stack[i] == frag_id) {
      ctx->result.err_type = RE_IR_ERR_RECURSION;
      ctx->result.frag_id = frag_id;
      ctx->result.line = op->line;
      ctx->result.col = op->col;
      return;
    }
  }
  darray_push(ctx->ref_stack, frag_id);
  _validate_ir(ctx, ctx->frags[frag_id]);
  // pop
  ctx->ref_stack = darray_grow(ctx->ref_stack, darray_size(ctx->ref_stack) - 1);
}

static void _validate_ir(ValidateCtx* ctx, ReIr ir) {
  for (size_t i = 0; i < darray_size(ir) && ctx->result.err_type == RE_IR_OK; i++) {
    ReIrOp* op = &ir[i];
    if (op->kind == RE_IR_FRAG_REF) {
      _validate_frag_ref(ctx, op);
    }
  }
}

ReIrValidateResult re_ir_validate(ReIr ir, ReFrags frags) {
  ValidateCtx ctx = {
      .frags = frags,
      .ref_stack = darray_new(sizeof(int32_t), 0),
      .result = {.err_type = RE_IR_OK},
  };
  _validate_ir(&ctx, ir);
  darray_del(ctx.ref_stack);
  return ctx.result;
}

// --- re_ir_exec: recursive interpreter with frag inlining ---

typedef struct {
  Re* re;
  ReFrags frags;
} ExecCtx;

static void _exec_ir(ExecCtx* ctx, ReIr ir) {
  ReRange* range = NULL;
  for (size_t i = 0; i < darray_size(ir); i++) {
    ReIrOp* op = &ir[i];
    switch (op->kind) {
    case RE_IR_RANGE_BEGIN:
      range = re_range_new();
      break;
    case RE_IR_RANGE_END:
      re_append_range(ctx->re, range);
      re_range_del(range);
      range = NULL;
      break;
    case RE_IR_RANGE_NEG:
      re_range_neg(range);
      break;
    case RE_IR_RANGE_IC:
      re_range_ic(range);
      break;
    case RE_IR_APPEND_CH:
      if (range) {
        re_range_add(range, op->start, op->end);
      } else {
        re_append_ch(ctx->re, op->start);
      }
      break;
    case RE_IR_APPEND_CH_IC:
      if (range) {
        re_range_add(range, op->start, op->end);
      } else {
        re_append_ch_ic(ctx->re, op->start);
      }
      break;
    case RE_IR_APPEND_GROUP_S:
      re_append_group_s(range);
      break;
    case RE_IR_APPEND_GROUP_W:
      re_append_group_w(range);
      break;
    case RE_IR_APPEND_GROUP_D:
      re_append_group_d(range);
      break;
    case RE_IR_APPEND_GROUP_H:
      re_append_group_h(range);
      break;
    case RE_IR_APPEND_GROUP_DOT:
      re_append_group_dot(range);
      break;
    case RE_IR_LPAREN:
      re_lparen(ctx->re);
      break;
    case RE_IR_RPAREN:
      re_rparen(ctx->re);
      break;
    case RE_IR_FORK:
      re_fork(ctx->re);
      break;
    case RE_IR_LOOP_BACK:
      re_loop_back(ctx->re);
      break;
    case RE_IR_FRAG_REF:
      _exec_ir(ctx, ctx->frags[op->start]);
      break;
    }
  }
}

void re_ir_exec(Re* re, ReIr ir, ReFrags frags) {
  ExecCtx ctx = {
      .re = re,
      .frags = frags,
  };
  _exec_ir(&ctx, ir);
}
