#include "jungle/res.h"
#include <stdlib.h>

#define JG_MAX_PROVIDERS 8

struct jg_res {
    jg_provider providers[JG_MAX_PROVIDERS];
    int count;
};

jg_res *jg_res_open(void) {
    jg_res *r = calloc(1, sizeof *r);
    return r;
}

void jg_res_push(jg_res *r, jg_provider p) {
    if (r->count < JG_MAX_PROVIDERS) r->providers[r->count++] = p;
}

bool jg_res_get(jg_res *r, jg_res_type type, uint16_t uid, jg_blob *out) {
    for (int i = r->count - 1; i >= 0; i--) {     /* highest priority last */
        jg_provider *p = &r->providers[i];
        if (p->get(p->ctx, type, uid, out)) return true;
    }
    return false;
}

void jg_res_close(jg_res *r) {
    if (!r) return;
    for (int i = 0; i < r->count; i++)
        if (r->providers[i].close) r->providers[i].close(r->providers[i].ctx);
    free(r);
}

static bool bin_get(void *ctx, jg_res_type type, uint16_t uid, jg_blob *out) {
    jg_container *c = ctx;
    size_t idx;
    jg_error e;
    if (!jg_container_find_uid(c, (uint16_t)type, uid, &idx)) return false;
    return jg_container_resource(c, idx, out, &e) == JG_OK;
}

jg_provider jg_bin_provider(jg_container *c) {
    jg_provider p = { bin_get, NULL, c };         /* close is NULL: borrows c */
    return p;
}
