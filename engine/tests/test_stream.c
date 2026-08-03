#include "jungle/stream.h"
#include "test_util.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* Build a record: tag (u16 LE) then payload bytes. */
static size_t put16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; return 2; }

static int test_record_size(void) {
    uint8_t b[64];
    uint16_t tag = 0, sz = 0;
    jg_error e;

    /* Fixed table: tag 0x05 -> 8 bytes. */
    memset(b, 0, sizeof b); put16(b, 0x05);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK);
    CHECK(tag == 0x05 && sz == 8);

    /* Fixed table: tag 0x2C (END) -> 2. */
    memset(b, 0, sizeof b); put16(b, 0x2C);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 2);

    /* Variable: tag 0x01 -> (b[5] + 3) * 2. b[5] = 4 -> 14. */
    memset(b, 0, sizeof b); put16(b, 0x01); b[5] = 4;
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 14);

    /* Variable: tag 0x4C -> u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x4C); put16(b + 2, 12);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 12);

    /* Variable: tag 0x4D -> u16 @ +4. */
    memset(b, 0, sizeof b); put16(b, 0x4D); put16(b + 4, 20);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 20);

    /* Variable: tag 0x4E -> u16 @ +6. */
    memset(b, 0, sizeof b); put16(b, 0x4E); put16(b + 6, 30);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 30);

    /* Variable: tag 0x59 -> u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x59); put16(b + 2, 10);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 10);

    /* Variable: tag 0x26 (if-compare) -> total u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x26); put16(b + 2, 10);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 10);

    /* Variable: tag 0x2B (switch) -> total u16 @ +6. */
    memset(b, 0, sizeof b); put16(b, 0x2B); put16(b + 6, 40);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 40);

    /* Unknown tag (not in the table) -> JG_ERR. */
    memset(b, 0, sizeof b); put16(b, 0x7000);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_ERR);

    /* Out of bounds (pos past end) -> JG_ERR. */
    CHECK(jg_record_size(b, 1, 0, &tag, &sz, &e) == JG_ERR);

    /* Variable: tag 0x4F (if-variant) -> u16 @ +4. */
    memset(b, 0, sizeof b); put16(b, 0x4F); put16(b + 4, 16);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 16);

    /* Declared size larger than the buffer -> JG_ERR (overrun path). */
    memset(b, 0, sizeof b); put16(b, 0x4C); put16(b + 2, 9999);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_ERR);

    return 0;
}

/* --- walk collector --- */
typedef struct { jg_walk_rec recs[64]; size_t n; } collector;
static void collect(void *ctx, const jg_walk_rec *r) {
    collector *c = ctx;
    if (c->n < 64) c->recs[c->n++] = *r;
}
static const jg_walk_rec *find_at(collector *c, int32_t off) {
    for (size_t i = 0; i < c->n; i++) if (c->recs[i].offset == off) return &c->recs[i];
    return NULL;
}

static int test_walk(void) {
    /* Layout (offsets):
       0x00: 0x25 jmp  +8   -> targets 0x08, no fall-through
       0x04: 0x05 sprite (8 bytes)   [UNREACHABLE - jmp skips it]
       0x08: 0x4D if  skip=+12 size=6  -> succ 0x14 (false), fall-through 0x0E
       0x0E: 0x05 sprite (8 bytes)   [true arm, offset 0x0E, ends at 0x16]
       0x14: 0x2C END (2)            [false arm target]  */
    uint8_t b[64];
    memset(b, 0, sizeof b);
    put16(b + 0x00, 0x25); put16(b + 0x02, 8);          /* jmp +8 -> 0x08 */
    put16(b + 0x04, 0x05);                               /* unreachable sprite */
    put16(b + 0x08, 0x4D); put16(b + 0x0A, 12); put16(b + 0x0C, 6); /* if skip+12,size6 */
    put16(b + 0x0E, 0x05);                               /* true-arm sprite (8) */
    put16(b + 0x14, 0x2C);                               /* END */

    collector c = {0};
    size_t stops = 99;
    jg_error e;
    CHECK(jg_stream_walk(b, sizeof b, 0, collect, &c, &stops, &e) == JG_OK);
    CHECK(stops == 0);

    const jg_walk_rec *r;
    r = find_at(&c, 0x00); CHECK(r && r->tag == 0x25 && r->size == 4);
    CHECK(r->succ_count == 1 && r->succ[0] == 0x08);     /* jmp target */

    r = find_at(&c, 0x08); CHECK(r && r->tag == 0x4D && r->size == 6);
    CHECK(r->succ_count == 1 && r->succ[0] == 0x14);     /* if false arm */

    CHECK(find_at(&c, 0x0E) != NULL);                    /* true arm reached */
    CHECK(find_at(&c, 0x14) != NULL);                    /* END reached */
    CHECK(find_at(&c, 0x04) == NULL);                    /* jmp skipped it */
    return 0;
}

int main(void) {
    if (test_record_size()) return 1;
    if (test_walk()) return 1;
    printf("stream: record_size + walk ok\n");
    return 0;
}
