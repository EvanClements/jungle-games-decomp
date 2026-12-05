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

/* --- fake env: globals plus a descending local window --- */
static int32_t g_vars[64];
static int32_t g_locals[64];
static int32_t v_read(void *ctx, uint16_t uid) {
    (void)ctx;
    if (uid >= 0x13FE && uid < 0x159F) return g_locals[(uid - 0x13FE) & 63];
    return g_vars[uid & 63];
}
static void v_write(void *ctx, uint16_t uid, int32_t val) {
    (void)ctx;
    if (uid >= 0x13FE && uid < 0x159F) { g_locals[(uid - 0x13FE) & 63] = val; return; }
    g_vars[uid & 63] = val;
}
static int32_t v_builtin(void *ctx, uint16_t fn, const int32_t *args, uint16_t argc) {
    (void)ctx;
    if (fn == 0x2E) {           /* fake "sum" builtin */
        int32_t s = 0; for (uint16_t k = 0; k < argc; k++) s += args[k]; return s;
    }
    return -1;
}
static jg_expr_env FAKE = { v_read, v_write, v_builtin, NULL, NULL };

static void addr(asm_t *a, uint16_t uid) { a->b[a->n++] = 0x04; a->b[a->n++] = uid & 0xFF; a->b[a->n++] = uid >> 8; }
static void var(asm_t *a, uint16_t uid)  { a->b[a->n++] = 0x02; a->b[a->n++] = uid & 0xFF; a->b[a->n++] = uid >> 8; }

static int eval_env(asm_t *a, int32_t want) {
    jg_error e; int32_t out = 0x7FFFFFFF;
    if (jg_expr_eval(a->b, a->n, &FAKE, &out, &e) != JG_OK) { fprintf(stderr, "eval failed: %s\n", e.msg); return 0; }
    if (out != want) { fprintf(stderr, "got %d want %d\n", out, want); return 0; }
    return 1;
}

static int test_lvalue(void) {
    asm_t a;
    memset(g_vars, 0, sizeof g_vars);
    /* &v0001 42 = ;  then push v0001 -> 42 */
    memset(&a, 0, sizeof a); addr(&a, 1); imm(&a, 42); op(&a, 0x08); op(&a, 0x00);
    CHECK(eval_env(&a, 42));
    CHECK(g_vars[1] == 42);
    /* push.var reads it back: v0001 -> 42 */
    memset(&a, 0, sizeof a); var(&a, 1); op(&a, 0x00);
    CHECK(eval_env(&a, 42));
    /* deref via push.addr + deref: &v0001 * -> 42 */
    memset(&a, 0, sizeof a); addr(&a, 1); op(&a, 0x05); op(&a, 0x00);
    CHECK(eval_env(&a, 42));
    /* preinc: &v0001 ++pre -> 43, var now 43 */
    memset(&a, 0, sizeof a); addr(&a, 1); op(&a, 0x21); op(&a, 0x00);
    CHECK(eval_env(&a, 43)); CHECK(g_vars[1] == 43);
    return 0;
}

static int test_shortcircuit(void) {
    asm_t a;
    /* 1 sc.or(skip past "0") 0  -> should short-circuit to 1.
       layout: imm(1) [0x25 skip] imm(0) end
       The distance counts from the byte after the opcode (FUN_1008_1bf2 case
       0x25: target = opcode + 1 + skip), so skipping the 2-byte operand plus
       the 3-byte imm(0) is 5, landing on `end`. */
    memset(&a, 0, sizeof a);
    imm(&a, 1);
    a.b[a.n++] = 0x25; a.b[a.n++] = 5; a.b[a.n++] = 0;   /* sc.or skip=5 */
    imm(&a, 0);                                          /* right operand (3 bytes) */
    op(&a, 0x00);
    CHECK(eval_ok(&a, 1));

    /* 0 sc.or(5) 7  -> falls through, result 7 */
    memset(&a, 0, sizeof a);
    imm(&a, 0);
    a.b[a.n++] = 0x25; a.b[a.n++] = 5; a.b[a.n++] = 0;
    imm(&a, 7);
    op(&a, 0x00);
    CHECK(eval_ok(&a, 7));

    /* 0 sc.and(5) 9 -> short-circuit to 0 */
    memset(&a, 0, sizeof a);
    imm(&a, 0);
    a.b[a.n++] = 0x26; a.b[a.n++] = 5; a.b[a.n++] = 0;
    imm(&a, 9);
    op(&a, 0x00);
    CHECK(eval_ok(&a, 0));

    /* 0 sc.or(5) 1 || -> 0 || 1 = 1. The left operand (0) must survive the
       non-short-circuit path so the combining `||` can consume it. */
    memset(&a, 0, sizeof a);
    imm(&a, 0);
    a.b[a.n++] = 0x25; a.b[a.n++] = 5; a.b[a.n++] = 0;   /* skip imm(1)+lor */
    imm(&a, 1);
    op(&a, 0x1D);
    op(&a, 0x00);
    CHECK(eval_ok(&a, 1));

    /* short-circuit skip jumps past the terminating `end` to buffer end
       (2-byte operand + imm(7) + end = 6 from opcode+1) */
    memset(&a, 0, sizeof a);
    imm(&a, 1);
    a.b[a.n++] = 0x25; a.b[a.n++] = 6; a.b[a.n++] = 0;
    imm(&a, 7);
    op(&a, 0x00);
    CHECK(eval_ok(&a, 1));

    /* Shipped encoding (JUNGHIPP res0463): the skip counts from the byte AFTER
       the opcode, so it INCLUDES its own 2-byte operand, and the target is the
       `&&` that recombines the short-circuit constant with the kept operand:

           0 26(+9) [v13FE==0: 7 bytes] 1c 26(+6) [..] 1c 00

       With A = 0 (short-circuit) the result must be 0 with the stack
       balanced, i.e. no underflow at the first `&&`. The pre-2026-12-04 engine
       popped the operand, skipped 2 bytes short and pushed the constant, which
       mis-executed shipped JUNGHIPP streams. */
    memset(&a, 0, sizeof a);
    imm(&a, 0);                                       /* A, already on stack */
    a.b[a.n++] = 0x26;                                /* sc.and            */
    a.b[a.n++] = 5; a.b[a.n++] = 0;                   /* skip = 2+3 = 5    */
    imm(&a, 5);                                       /* B (3 bytes)       */
    a.b[a.n++] = 0x1C;                                /* &&  (target)      */
    imm(&a, 6);                                       /* C (3 bytes)       */
    a.b[a.n++] = 0x1C;                                /* &&                */
    op(&a, 0x00);
    CHECK(eval_ok(&a, 0));

    /* Same shape with A != 0: the operator falls through, B is evaluated and
       the trailing `&&` combines them. B == 5 is truthy, so the result is 1. */
    memset(&a, 0, sizeof a);
    imm(&a, 1);
    a.b[a.n++] = 0x26;
    a.b[a.n++] = 5; a.b[a.n++] = 0;
    imm(&a, 5);
    a.b[a.n++] = 0x1C;
    imm(&a, 6);
    a.b[a.n++] = 0x1C;
    op(&a, 0x00);
    CHECK(eval_ok(&a, 1));

    /* sc.or with the shipped base: A = 1 short-circuits to the constant 1 and
       lands on the `||`, which combines it with the kept operand: 1. */
    memset(&a, 0, sizeof a);
    imm(&a, 1);
    a.b[a.n++] = 0x25;
    a.b[a.n++] = 5; a.b[a.n++] = 0;
    imm(&a, 0);
    a.b[a.n++] = 0x1D;
    imm(&a, 0);
    a.b[a.n++] = 0x1D;
    op(&a, 0x00);
    CHECK(eval_ok(&a, 1));
    return 0;
}

static int test_builtin(void) {
    asm_t a;
    /* call fake sum builtin (fn 0x2E) with args 4,5,6 -> 15.
       stack layout: push fn_id (0x2E), push 4,5,6, then call.builtin argc=3 */
    memset(&a, 0, sizeof a);
    imm(&a, 0x2E);                 /* fn id (below args) */
    imm(&a, 4); imm(&a, 5); imm(&a, 6);
    a.b[a.n++] = 0x0C;             /* call.builtin */
    a.b[a.n++] = 0; a.b[a.n++] = 0;      /* unused u16 */
    a.b[a.n++] = 3; a.b[a.n++] = 0;      /* argc = 3 */
    op(&a, 0x00);
    CHECK(eval_env(&a, 15));
    return 0;
}

/* Script arrays are indexed in *uid* space: the original adds 2*idx to the
   variable's byte address, and the local window descends, so a global base
   steps +idx and a local base steps -idx (findings/script_frames.md §1). */
static int test_array(void) {
    asm_t a;
    memset(g_vars, 0, sizeof g_vars);
    memset(g_locals, 0, sizeof g_locals);
    /* global base: var_read(10 + 3) = g_vars[13] */
    g_vars[13] = 555;
    g_vars[16] = 777;                       /* the old (wrong) slot */
    memset(&a, 0, sizeof a);
    addr(&a, 10); imm(&a, 3); op(&a, 0x03); op(&a, 0x00);
    CHECK(eval_env(&a, 555));

    /* idx.addr alone: &v10 [3] -> the uid 13 */
    memset(&a, 0, sizeof a);
    addr(&a, 10); imm(&a, 3); op(&a, 0x06); op(&a, 0x05); op(&a, 0x00);
    CHECK(eval_env(&a, 555));

    /* local base descends: &v1400 [2] -> uid 0x13FE = local slot 0 */
    g_locals[0] = 999;
    g_locals[2] = 111;                      /* the base's own slot */
    memset(&a, 0, sizeof a);
    addr(&a, 0x1400); imm(&a, 2); op(&a, 0x03); op(&a, 0x00);
    CHECK(eval_env(&a, 999));
    memset(&a, 0, sizeof a);
    addr(&a, 0x1400); imm(&a, 2); op(&a, 0x06); op(&a, 0x05); op(&a, 0x00);
    CHECK(eval_env(&a, 999));
    return 0;
}

int main(void) {
    if (test_arith()) return 1;
    if (test_errors()) return 1;
    if (test_lvalue()) return 1;
    if (test_shortcircuit()) return 1;
    if (test_builtin()) return 1;
    if (test_array()) return 1;
    printf("expr: all opcodes ok\n");
    return 0;
}
