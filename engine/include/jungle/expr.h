#ifndef JG_EXPR_H
#define JG_EXPR_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

typedef struct jg_expr_env {
    int32_t (*var_read)(void *ctx, uint16_t uid);
    void    (*var_write)(void *ctx, uint16_t uid, int32_t val);
    int32_t (*call_builtin)(void *ctx, uint16_t fn_id,
                            const int32_t *args, uint16_t argc);
    void *ctx;
} jg_expr_env;

/* Evaluate one RPN expression. env may be NULL for expressions that touch no
   variables or builtins. Result (value on top at the terminating `end`) in
   *out. Returns JG_ERR on stack over/underflow, div-by-0, or malformed input. */
jg_status jg_expr_eval(const uint8_t *buf, size_t len,
                       const jg_expr_env *env, int32_t *out, jg_error *e);

#endif
