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
        case 0x02:                                  /* push.var u16 uid */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated push.var"); return JG_ERR; }
            if (!env || !env->var_read) { jg_error_set(e, "expr: push.var without env"); return JG_ERR; }
            if (!push(&m, env->var_read(env->ctx, rd16(buf, i)))) return JG_ERR;
            i += 2; break;
        case 0x04:                                  /* push.addr u16 uid (pushes the uid token) */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated push.addr"); return JG_ERR; }
            if (!push(&m, (int32_t)rd16(buf, i))) return JG_ERR;
            i += 2; break;
        case 0x05:                                  /* deref: TOS uid -> value */
            if (!env || !env->var_read) { jg_error_set(e, "expr: deref without env"); return JG_ERR; }
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, env->var_read(env->ctx, (uint16_t)a))) return JG_ERR;
            break;
        case 0x27:                                  /* dup.deref: push *TOS without popping */
            if (!env || !env->var_read) { jg_error_set(e, "expr: dup.deref without env"); return JG_ERR; }
            if (m.sp < 1) { jg_error_set(e, "expr: dup.deref underflow"); return JG_ERR; }
            if (!push(&m, env->var_read(env->ctx, (uint16_t)m.s[m.sp - 1]))) return JG_ERR;
            break;
        case 0x06:                                  /* idx.addr */
        case 0x03: {                                /* arr.read */
            /* FUN_1008_1bf2 case 0x2DD2 region: the token adds `2*idx` to
               the variable's *byte* address. The static table is
               `2*uid + 0x151E` and the local window descends
               (`[DS:0x10AC] + 0x27FC - 2*uid`), so in uid space the step is
               one word: `uid + idx` for a global base and `uid - idx` for a
               local one (findings/script_frames.md section 1, corollary).
               Handles (uid >= 0x159F) are not lvalues; the original's
               byte-address arithmetic degenerates to `value + idx` there. */
            int32_t idx, base;
            if (!pop(&m, &idx)) return JG_ERR;
            if (!pop(&m, &base)) return JG_ERR;
            int32_t addr = (base >= 0x13FE && base < 0x159F)
                               ? w16(base - idx) : w16(base + idx);
            if (opc == 0x06) {
                if (!push(&m, addr)) return JG_ERR;
            } else {
                if (!env || !env->var_read) {
                    jg_error_set(e, "expr: arr.read without env");
                    return JG_ERR;
                }
                if (!push(&m, env->var_read(env->ctx,
                                            (uint16_t)w16(addr)))) return JG_ERR;
            }
            break;
        }
        case 0x08:                                  /* store: pop value, pop uid, write, push value */
            if (!env || !env->var_write) { jg_error_set(e, "expr: store without env"); return JG_ERR; }
            if (!pop(&m, &b)) return JG_ERR;         /* value */
            if (!pop(&m, &a)) return JG_ERR;         /* uid */
            env->var_write(env->ctx, (uint16_t)a, w16(b));
            if (!push(&m, w16(b))) return JG_ERR;
            break;
        case 0x21: case 0x22: case 0x23: case 0x24: { /* pre/post inc/dec on a uid on TOS */
            if (!env || !env->var_read || !env->var_write) { jg_error_set(e, "expr: inc/dec without env"); return JG_ERR; }
            if (!pop(&m, &a)) return JG_ERR;          /* uid */
            int32_t old = env->var_read(env->ctx, (uint16_t)a);
            int32_t nw  = (opc == 0x21 || opc == 0x22) ? w16(old + 1) : w16(old - 1);
            env->var_write(env->ctx, (uint16_t)a, nw);
            if (!push(&m, (opc == 0x21 || opc == 0x23) ? nw : old)) return JG_ERR; /* pre pushes new, post pushes old */
            break;
        }
        case 0x25:                                  /* sc.or skip */
        case 0x26: {                                /* sc.and skip */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated short-circuit"); return JG_ERR; }
            uint16_t skip = rd16(buf, i);
            i += 2;
            /* FUN_1008_1bf2 cases '%' (0x25) / '&' (0x26) PEEK the top of
               stack -- the left operand is never popped and never
               re-pushed. When the operator short-circuits, the constant is
               pushed ON TOP of that operand (net +1) and the jump target is
               `opcode + 1 + skip`, i.e. the distance counts from the byte
               after the opcode and therefore INCLUDES the 2-byte operand
               itself. That target is usually the && / || that recombines the
               two values. Shipped content: JUNGHIPP res0463
               `... 26 09 00 ...` jumps back onto the `1c` that follows. */
            if (m.sp < 1) { jg_error_set(e, "expr: short-circuit underflow"); return JG_ERR; }
            a = m.s[m.sp - 1];
            int shorts = (opc == 0x25) ? (a != 0) : (a == 0);
            if (shorts) {
                if (!push(&m, opc == 0x25 ? 1 : 0)) return JG_ERR;
                i = (i - 2) + skip;              /* opcode + 1 + skip */
            }
            break;
        }
        case 0x0C: {                                /* call.builtin: u16 unused, u16 argc */
            if (i + 4 > len) { jg_error_set(e, "expr: truncated call.builtin"); return JG_ERR; }
            uint16_t argc = rd16(buf, i + 2);
            i += 4;
            if (!env || !env->call_builtin) { jg_error_set(e, "expr: call.builtin without env"); return JG_ERR; }
            if (argc > 16) { jg_error_set(e, "expr: builtin argc %u too large", argc); return JG_ERR; }
            int32_t args[16];
            for (int k = argc - 1; k >= 0; k--) if (!pop(&m, &args[k])) return JG_ERR;
            int32_t fn;
            if (!pop(&m, &fn)) return JG_ERR;
            if (!push(&m, env->call_builtin(env->ctx, (uint16_t)fn, args, argc))) return JG_ERR;
            break;
        }
        case 0x0D: {                                /* call.extern: {u16 frame_size, u16 argc} */
            if (i + 4 > len) { jg_error_set(e, "expr: truncated call.extern"); return JG_ERR; }
            uint16_t frame_size = rd16(buf, i);
            uint16_t argc = rd16(buf, i + 2);
            i += 4;
            if (argc > 16) { jg_error_set(e, "expr: extern argc %u too large", argc); return JG_ERR; }
            int32_t args[16];
            for (int k = argc - 1; k >= 0; k--) if (!pop(&m, &args[k])) return JG_ERR;
            int32_t fn;
            if (!pop(&m, &fn)) return JG_ERR;        /* script fn handle */
            int32_t result = 0;
            if (env && env->call_script)
                result = env->call_script(env->ctx, (uint16_t)fn, args, argc, frame_size);
            if (!push(&m, result)) return JG_ERR;
            break;
        }
        default:
            jg_error_set(e, "expr: opcode %#x not handled (v1 core)", opc);
            return JG_ERR;
        }
        if (m.err) return JG_ERR;
    }
    /* A short-circuit skip may jump past the terminating `end` to the very
       end of the buffer; the original VM treats that as normal termination
       with the top of stack as the result. */
    if (m.sp >= 1) {
        *out = m.s[m.sp - 1];
        return JG_OK;
    }
    jg_error_set(e, "expr: ran off the end without a result");
    return JG_ERR;
}
