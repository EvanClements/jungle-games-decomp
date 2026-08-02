#ifndef JG_RES_H
#define JG_RES_H
#include <stdbool.h>
#include <stdint.h>
#include "jungle/blob.h"
#include "jungle/container.h"

typedef enum { JG_RES_SPRITE = 1, JG_RES_AUDIO = 7 } jg_res_type;

typedef struct {
    bool (*get)(void *ctx, jg_res_type type, uint16_t uid, jg_blob *out);
    void (*close)(void *ctx);
    void *ctx;
} jg_provider;

typedef struct jg_res jg_res;

jg_res *jg_res_open(void);
void    jg_res_push(jg_res *r, jg_provider p);
bool    jg_res_get(jg_res *r, jg_res_type type, uint16_t uid, jg_blob *out);
void    jg_res_close(jg_res *r);

/* Provider backed by an already-open container. Borrows c; does not close it. */
jg_provider jg_bin_provider(jg_container *c);

#endif
