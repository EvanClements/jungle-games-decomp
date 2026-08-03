#include "jungle/expr.h"
#include "test_util.h"
#include <stdio.h>
#include <string.h>

/* Assemble helpers: append opcodes/operands to a buffer. */
typedef struct { uint8_t b[256]; size_t n; } asm_t;
static void op(asm_t *a, uint8_t o) { a->b[a->n++] = o; }
static void imm(asm_t *a, uint16_t v) { a->b[a->n++] = 0x01; a->b[a->n++] = v & 0xFF; a->b[a->n++] = v >> 8; }

static int eval_ok(asm_t *a, int32_t want) {
    jg_error e;
    int32_t out = 0x7FFFFFFF;
    if (jg_expr_eval(a->b, a->n, NULL, &out, &e) != JG_OK) {
        fprintf(stderr, "eval failed: %s\n", e.msg);
        return 0;
    }
    if (out != want) { fprintf(stderr, "got %d want %d\n", out, want); return 0; }
    return 1;
}

static int test_arith(void) {
    asm_t a;
    /* 2 3 + -> 5 */
    memset(&a, 0, sizeof a); imm(&a, 2); imm(&a, 3); op(&a, 0x11); op(&a, 0x00);
    CHECK(eval_ok(&a, 5));
    /* 10 3 - -> 7 */
    memset(&a, 0, sizeof a); imm(&a, 10); imm(&a, 3); op(&a, 0x12); op(&a, 0x00);
    CHECK(eval_ok(&a, 7));
    /* 6 7 * -> 42 */
    memset(&a, 0, sizeof a); imm(&a, 6); imm(&a, 7); op(&a, 0x13); op(&a, 0x00);
    CHECK(eval_ok(&a, 42));
    /* 20 6 / -> 3 (integer) */
    memset(&a, 0, sizeof a); imm(&a, 20); imm(&a, 6); op(&a, 0x14); op(&a, 0x00);
    CHECK(eval_ok(&a, 3));
    /* 20 6 % -> 2 */
    memset(&a, 0, sizeof a); imm(&a, 20); imm(&a, 6); op(&a, 0x15); op(&a, 0x00);
    CHECK(eval_ok(&a, 2));
    /* 5 3 <= -> 0 ; 3 5 <= -> 1 */
    memset(&a, 0, sizeof a); imm(&a, 5); imm(&a, 3); op(&a, 0x17); op(&a, 0x00);
    CHECK(eval_ok(&a, 0));
    memset(&a, 0, sizeof a); imm(&a, 3); imm(&a, 5); op(&a, 0x17); op(&a, 0x00);
    CHECK(eval_ok(&a, 1));
    /* neg: 5 neg -> -5 */
    memset(&a, 0, sizeof a); imm(&a, 5); op(&a, 0x0E); op(&a, 0x00);
    CHECK(eval_ok(&a, -5));
    /* 16-bit wrap: 20000 20000 + -> -25536 (0x9C40 as int16) */
    memset(&a, 0, sizeof a); imm(&a, 20000); imm(&a, 20000); op(&a, 0x11); op(&a, 0x00);
    CHECK(eval_ok(&a, -25536));
    return 0;
}

static int test_errors(void) {
    asm_t a; jg_error e; int32_t out;
    /* div by zero */
    memset(&a, 0, sizeof a); imm(&a, 1); imm(&a, 0); op(&a, 0x14); op(&a, 0x00);
    CHECK(jg_expr_eval(a.b, a.n, NULL, &out, &e) == JG_ERR);
    /* underflow: `+` with empty stack */
    memset(&a, 0, sizeof a); op(&a, 0x11); op(&a, 0x00);
    CHECK(jg_expr_eval(a.b, a.n, NULL, &out, &e) == JG_ERR);
    return 0;
}

int main(void) {
    if (test_arith()) return 1;
    if (test_errors()) return 1;
    printf("expr: arith + errors ok\n");
    return 0;
}
