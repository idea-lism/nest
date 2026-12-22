// Runtime for test_codegen: called by the JIT code, and prepended to the generated C.
#include <stdint.h>
#include <stdio.h>

typedef struct {
  const char* input;
  int32_t pos;
  int32_t end; // last accepting position
} Lexer;

int32_t rt_next(int64_t lexer) {
  Lexer* l = (Lexer*)lexer;
  return l->input[l->pos] ? l->input[l->pos++] : -1;
}

void rt_accept(int64_t lexer) {
  Lexer* l = (Lexer*)lexer;
  l->end = l->pos;
}

// Print `<action_id>:<text>` per match; a rejected char has action 0.
void rt_run(int32_t (*scan)(int64_t), const char* input, FILE* out) {
  Lexer l = {input, 0, 0};
  while (input[l.pos]) {
    int32_t start = l.pos;
    int32_t action_id = scan((int64_t)&l);
    l.pos = action_id ? l.end : start + 1;
    fprintf(out, "%d:%.*s|", action_id, (int)(l.pos - start), input + start);
  }
}
