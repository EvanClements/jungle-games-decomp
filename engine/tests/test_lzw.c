#include "jungle/lzw.h"
#include "lzw_encode.h"
#include "test_util.h"
#include <string.h>

static int roundtrip(const uint8_t *data, size_t n, int width) {
    uint8_t enc[8192];
    size_t elen = jg_lzw_encode(data, n, width, enc, sizeof enc);
    CHECK(elen > 0);
    uint8_t dec[8192];
    size_t dlen = 0;
    jg_error e;
    CHECK(jg_lzw_decode(enc, elen, width, dec, sizeof dec, &dlen, &e) == JG_OK);
    CHECK(dlen == n);
    CHECK(memcmp(dec, data, n) == 0);
    return 0;
}

int main(void) {
    /* Round-trip at both widths the container uses, plus the clamp edges. */
    uint8_t buf[2000];
    for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)((i * 37 + 11) & 0xFF);
    for (int w = 9; w <= 12; w++) if (roundtrip(buf, sizeof buf, w)) return 1;

    /* KwKwK: a repeated pattern forces the "code == next" case. */
    uint8_t kw[64];
    memset(kw, 0xAB, sizeof kw);
    if (roundtrip(kw, sizeof kw, 11)) return 1;

    /* Empty input: encoder emits only EOI; decoder yields zero bytes. */
    if (roundtrip((const uint8_t *)"", 0, 11)) return 1;

    /* Overflow refusal: decode into a buffer too small must fail, not write past. */
    {
        uint8_t enc[512];
        size_t elen = jg_lzw_encode(buf, 100, 11, enc, sizeof enc);
        CHECK(elen > 0);
        uint8_t tiny[10];
        size_t dlen = 0;
        jg_error e;
        CHECK(jg_lzw_decode(enc, elen, 11, tiny, sizeof tiny, &dlen, &e) == JG_ERR);
    }

    /* Truncated stream (no EOI) must fail cleanly. */
    {
        uint8_t enc[512];
        size_t elen = jg_lzw_encode(buf, 100, 11, enc, sizeof enc);
        uint8_t dec[512];
        size_t dlen = 0;
        jg_error e;
        CHECK(jg_lzw_decode(enc, elen - 2, 11, dec, sizeof dec, &dlen, &e) == JG_ERR);
    }

    /* Bad width rejected. */
    {
        uint8_t dec[16];
        size_t dlen = 0;
        jg_error e;
        CHECK(jg_lzw_decode((const uint8_t *)"\0", 1, 8, dec, sizeof dec, &dlen, &e) == JG_ERR);
        CHECK(jg_lzw_decode((const uint8_t *)"\0", 1, 13, dec, sizeof dec, &dlen, &e) == JG_ERR);
    }
    return 0;
}
