#include "jungle/expr.h"

#define STK 64

typedef struct {
    int32_t s[STK];
    int sp;
    jg_error *e;
    int err;
} vm;

static int push(vm *m, int32_t v) {
    if (m->sp >= STK) { jg_error_set(m->e, "expr: stack overflow"); m->err = 1; return 0; }
    m->s[m->sp++] = v; return 1;
}
static int pop(vm *m, int32_t *v) {
    if (m->sp <= 0) { jg_error_set(m->e, "expr: stack underflow"); m->err = 1; return 0; }
    *v = m->s[--m->sp]; return 1;
}
static int16_t w16(int32_t v) { return (int16_t)v; }   /* engine word truncation */

static uint16_t rd16(const uint8_t *b, size_t p) {
    return (uint16_t)(b[p] | (uint16_t)(b[p + 1] << 8));
}

jg_status jg_expr_eval(const uint8_t *buf, size_t len,
                       const jg_expr_env *env, int32_t *out, jg_error *e) {
    vm m = { .sp = 0, .e = e, .err = 0 };
    size_t i = 0;
    int32_t a, b;
    (void)env;   /* used in Task 5 opcodes */

    while (i < len) {
        uint8_t opc = buf[i++];
        switch (opc) {
        case 0x00:                                  /* end */
            if (m.sp < 1) { jg_error_set(e, "expr: end with empty stack"); return JG_ERR; }
            *out = m.s[m.sp - 1];
            return JG_OK;
        case 0x01:                                  /* push.imm u16 (sign-extended) */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated imm"); return JG_ERR; }
            if (!push(&m, (int16_t)rd16(buf, i))) return JG_ERR;
            i += 2; break;
        case 0x07: case 0x09: case 0x0A: case 0x0B: /* nop */
            break;
        case 0x0E: {                                /* neg */
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, w16(-a))) return JG_ERR;
            break;
        }
        case 0x0F: {                                /* logical not */
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, a == 0)) return JG_ERR;
            break;
        }
        case 0x10: {                                /* bitwise not */
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, w16(~a))) return JG_ERR;
            break;
        }
        case 0x11: case 0x12: case 0x13: case 0x14: case 0x15:   /* + - * / % */
        case 0x16: case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: /* == <= < >= > != */
        case 0x1C: case 0x1D: case 0x1E: case 0x1F: case 0x20: { /* && || & | ^ */
            if (!pop(&m, &b) || !pop(&m, &a)) return JG_ERR;
            int32_t r;
            switch (opc) {
            case 0x11: r = w16(a + b); break;
            case 0x12: r = w16(a - b); break;
            case 0x13: r = w16(a * b); break;
            case 0x14: if (b == 0) { jg_error_set(e, "expr: div by zero"); return JG_ERR; }
                       r = w16(a / b); break;
            case 0x15: if (b == 0) { jg_error_set(e, "expr: mod by zero"); return JG_ERR; }
                       r = w16(a % b); break;
            case 0x16: r = (a == b); break;
            case 0x17: r = (a <= b); break;
            case 0x18: r = (a <  b); break;
            case 0x19: r = (a >= b); break;
            case 0x1A: r = (a >  b); break;
            case 0x1B: r = (a != b); break;
            case 0x1C: r = (a && b); break;
            case 0x1D: r = (a || b); break;
            case 0x1E: r = w16(a & b); break;
            case 0x1F: r = w16(a | b); break;
            default:   r = w16(a ^ b); break;       /* 0x20 */
            }
            if (!push(&m, r)) return JG_ERR;
            break;
        }
        default:
            jg_error_set(e, "expr: opcode %#x not handled (v1 core)", opc);
            return JG_ERR;
        }
        if (m.err) return JG_ERR;
    }
    jg_error_set(e, "expr: ran off the end without `end`");
    return JG_ERR;
}
