#include "jungle/res.h"
#include "test_util.h"
#include <string.h>

/* Two fake providers, so we can prove last-pushed wins without a container. */
static const uint8_t A[] = { 0xA0 };
static const uint8_t B[] = { 0xB0 };

static bool get_a(void *ctx, jg_res_type t, uint16_t uid, jg_blob *o) {
    (void)ctx;
    if (t == JG_RES_SPRITE && uid == 1) { o->data = A; o->size = 1; return true; }
    return false;
}
static bool get_b(void *ctx, jg_res_type t, uint16_t uid, jg_blob *o) {
    (void)ctx;
    if (t == JG_RES_SPRITE && uid == 1) { o->data = B; o->size = 1; return true; }
    return false;
}

int main(void) {
    jg_res *r = jg_res_open();
    CHECK(r != NULL);

    jg_provider pa = { get_a, NULL, NULL };
    jg_provider pb = { get_b, NULL, NULL };
    jg_res_push(r, pa);
    jg_res_push(r, pb);      /* pushed last -> higher priority */

    jg_blob out;
    CHECK(jg_res_get(r, JG_RES_SPRITE, 1, &out));
    CHECK(out.data[0] == 0xB0);              /* B shadows A */

    CHECK(!jg_res_get(r, JG_RES_SPRITE, 999, &out));   /* miss */

    jg_res_close(r);
    return 0;
}
