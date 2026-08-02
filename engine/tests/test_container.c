#include "jungle/container.h"
#include "test_util.h"
#include <string.h>
#include <stdlib.h>

/* Build a minimal but valid container in memory:
   - header magic "7L", version 1
   - slot 0 (index): two 10-byte records
   - slot 5 (dir heap): holds a type-9 record's bytes (relative addressing)
   - slot 6 (palette): 2 entries
   - a type-1 media resource at an absolute offset with uid 0x1234 at +0x0E
*/
static size_t build(uint8_t *b, size_t cap) {
    memset(b, 0, cap);
    b[0] = '7'; b[1] = 'L';
    b[2] = 1; b[3] = 0;                       /* version */

    size_t slot = 0xBE;
    /* We'll lay out: [header..0x110) reserved region, then heap. */
    size_t cursor = 0x200;

    /* --- type-1 media resource (absolute) --- */
    size_t r1_off = cursor;
    size_t r1_size = 0x10;                    /* enough to hold uid at +0x0E */
    b[r1_off + 0x0E] = 0x34; b[r1_off + 0x0F] = 0x12;   /* uid = 0x1234 */
    cursor += r1_size;

    /* --- slot 5 directory heap: one type-9 record, relative off 0 --- */
    size_t heap_off = cursor;
    size_t heap_size = 4;
    b[heap_off + 0] = 0xAA; b[heap_off + 1] = 0xBB;
    b[heap_off + 2] = 0xCC; b[heap_off + 3] = 0xDD;
    cursor += heap_size;

    /* --- slot 6 palette: 2 entries (8 bytes) --- */
    size_t pal_off = cursor;
    size_t pal_size = 8;
    b[pal_off + 0] = 10; b[pal_off + 1] = 20; b[pal_off + 2] = 30;
    b[pal_off + 4] = 40; b[pal_off + 5] = 50; b[pal_off + 6] = 60;
    cursor += pal_size;

    /* --- slot 0 index: 2 records of 10 bytes --- */
    size_t idx_off = cursor;
    /* record 0: type 1, absolute off r1_off, size r1_size */
    uint8_t *r = b + idx_off;
    r[0]=1; r[1]=0;
    r[2]=(uint8_t)r1_off; r[3]=(uint8_t)(r1_off>>8); r[4]=0; r[5]=0;
    r[6]=(uint8_t)r1_size; r[7]=0; r[8]=0; r[9]=0;
    /* record 1: type 9, relative off 0, size 4 */
    r += 10;
    r[0]=9; r[1]=0;
    r[2]=0; r[3]=0; r[4]=0; r[5]=0;
    r[6]=4; r[7]=0; r[8]=0; r[9]=0;
    size_t idx_size = 20;
    cursor += idx_size;

    /* --- write slot table --- */
    #define PUT32(p,v) do{ b[p]=(uint8_t)(v); b[p+1]=(uint8_t)((v)>>8); \
                           b[p+2]=(uint8_t)((v)>>16); b[p+3]=(uint8_t)((v)>>24);}while(0)
    PUT32(slot + 0*8,     idx_off);  PUT32(slot + 0*8 + 4, idx_size);   /* slot 0 */
    PUT32(slot + 5*8,     heap_off); PUT32(slot + 5*8 + 4, heap_size);  /* slot 5 */
    PUT32(slot + 6*8,     pal_off);  PUT32(slot + 6*8 + 4, pal_size);   /* slot 6 */
    #undef PUT32
    return cursor;
}

int main(void) {
    uint8_t buf[1024];
    size_t n = build(buf, sizeof buf);

    jg_container c;
    jg_error e;
    CHECK(jg_container_open_mem(buf, n, &c, &e) == JG_OK);
    CHECK(c.index_count == 2);
    CHECK(c.palette.size == 8);
    CHECK(c.palette.data[0] == 10);

    /* type-1 resolves absolute */
    jg_blob r0;
    CHECK(jg_container_resource(&c, 0, &r0, &e) == JG_OK);
    CHECK(r0.size == 0x10);
    CHECK(r0.data[0x0E] == 0x34 && r0.data[0x0F] == 0x12);

    /* type-9 resolves relative to slot 5 */
    jg_blob r1;
    CHECK(jg_container_resource(&c, 1, &r1, &e) == JG_OK);
    CHECK(r1.size == 4 && r1.data[0] == 0xAA && r1.data[3] == 0xDD);

    /* uid lookup on type 1 */
    size_t found;
    CHECK(jg_container_find_uid(&c, 1, 0x1234, &found) && found == 0);
    CHECK(!jg_container_find_uid(&c, 1, 0x9999, &found));

    jg_container_close(&c);

    /* malformed: magic wrong */
    buf[0] = 'X';
    CHECK(jg_container_open_mem(buf, n, &c, &e) == JG_ERR);
    buf[0] = '7';

    /* malformed: truncated before slot table */
    CHECK(jg_container_open_mem(buf, 0x10, &c, &e) == JG_ERR);

    /* malformed: index offset past EOF */
    {
        uint8_t bad[1024];
        memcpy(bad, buf, n);
        /* corrupt slot 0 offset to way past EOF */
        bad[0xBE] = 0xFF; bad[0xBF] = 0xFF; bad[0xC0] = 0x00; bad[0xC1] = 0x00;
        CHECK(jg_container_open_mem(bad, n, &c, &e) == JG_ERR);
    }
    return 0;
}
