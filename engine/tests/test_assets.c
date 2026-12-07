#include "jungle/assets.h"
#include "jungle/json.h"
#include "jungle/png.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif

/* Self-contained tests for the converted-asset leg: the JSON reader, the
   paletted PNG decoder and the manifest provider. Nothing here needs the
   shipped containers -- the PNG and the manifest are built in the test -- so
   this runs everywhere (except, for the PNG/manifest half, on a build without
   zlib, which is reported as skipped).

   The real corpus check is tests/assets_gate.py (export a container, render
   both ways, require identical bytes). */

/* ---- tiny PNG writer (stored deflate blocks, palette indices) ---------- */

static uint32_t crc_table[256];
static void crc_init(void) {
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}
static uint32_t crc32_of(const uint8_t *p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
static uint32_t adler32_of(const uint8_t *p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; i++) { a = (a + p[i]) % 65521; b = (b + a) % 65521; }
    return (b << 16) | a;
}

typedef struct { uint8_t *data; size_t n, cap; } buf;
static void buf_put(buf *b, const void *p, size_t n) {
    if (n == 0) return;                      /* memcpy(dst, NULL, 0) is UB */
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->n + n) cap *= 2;
        b->data = realloc(b->data, cap);
        b->cap = cap;
    }
    memcpy(b->data + b->n, p, n);
    b->n += n;
}
static void put_be32(buf *b, uint32_t v) {
    uint8_t t[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    buf_put(b, t, 4);
}
static void put_chunk(buf *b, const char *tag, const uint8_t *body, size_t n) {
    put_be32(b, (uint32_t)n);
    size_t at = b->n;
    buf_put(b, tag, 4);
    buf_put(b, body, n);
    put_be32(b, crc32_of(b->data + at, n + 4));
}

/* w x h paletted PNG with the given rows (one byte per pixel, row-major). */
static void build_png(buf *out, const uint8_t *rows, uint16_t w, uint16_t h) {
    crc_init();
    buf raw = { 0 };
    for (uint16_t y = 0; y < h; y++) {
        uint8_t filter = 0;
        buf_put(&raw, &filter, 1);
        buf_put(&raw, rows + (size_t)y * w, w);
    }
    /* zlib stream, deflate "stored" blocks only. */
    buf z = { 0 };
    uint8_t hdr[2] = { 0x78, 0x01 };
    buf_put(&z, hdr, 2);
    size_t off = 0;
    while (off < raw.n) {
        size_t n = raw.n - off;
        if (n > 65535) n = 65535;
        bool last = off + n == raw.n;
        uint8_t bh[5];
        bh[0] = (uint8_t)(last ? 1 : 0);
        bh[1] = (uint8_t)(n & 0xFF);
        bh[2] = (uint8_t)(n >> 8);
        bh[3] = (uint8_t)(~n & 0xFF);
        bh[4] = (uint8_t)((~n >> 8) & 0xFF);
        buf_put(&z, bh, 5);
        buf_put(&z, raw.data + off, n);
        off += n;
    }
    uint32_t ad = adler32_of(raw.data, raw.n);
    uint8_t at[4] = { (uint8_t)(ad >> 24), (uint8_t)(ad >> 16), (uint8_t)(ad >> 8), (uint8_t)ad };
    buf_put(&z, at, 4);
    free(raw.data);

    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    buf_put(out, sig, 8);
    uint8_t ihdr[13];
    ihdr[0] = 0; ihdr[1] = 0; ihdr[2] = (uint8_t)(w >> 8); ihdr[3] = (uint8_t)w;
    ihdr[4] = 0; ihdr[5] = 0; ihdr[6] = (uint8_t)(h >> 8); ihdr[7] = (uint8_t)h;
    ihdr[8] = 8;  ihdr[9] = 3; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    put_chunk(out, "IHDR", ihdr, sizeof ihdr);
    uint8_t plte[256 * 3];
    for (int i = 0; i < 256; i++) { plte[i*3] = (uint8_t)i; plte[i*3+1] = 0; plte[i*3+2] = 0; }
    put_chunk(out, "PLTE", plte, sizeof plte);
    put_chunk(out, "IDAT", z.data, z.n);
    put_chunk(out, "IEND", NULL, 0);
    free(z.data);
}

static void put_le32(buf *b, uint32_t v) {
    uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                     (uint8_t)(v >> 24) };
    buf_put(b, t, 4);
}

/* 16-bit mono WAV around the given PCM, as tools/audio7l.py writes it
   (chunk id first, then the little-endian length -- not the other way round). */
static void build_wav(buf *out, const void *pcm, uint32_t bytes, uint32_t rate) {
    buf_put(out, "RIFF", 4);
    put_le32(out, 36 + bytes);              /* size of everything after this */
    buf_put(out, "WAVE", 4);
    buf_put(out, "fmt ", 4);
    put_le32(out, 16);
    uint8_t fmt[16];
    memset(fmt, 0, sizeof fmt);
    fmt[0] = 1;                             /* PCM */
    fmt[2] = 1;                             /* mono */
    fmt[4] = (uint8_t)rate; fmt[5] = (uint8_t)(rate >> 8);
    fmt[6] = (uint8_t)(rate >> 16); fmt[7] = (uint8_t)(rate >> 24);
    uint32_t bytesec = rate * 2;
    fmt[8] = (uint8_t)bytesec; fmt[9] = (uint8_t)(bytesec >> 8);
    fmt[10] = (uint8_t)(bytesec >> 16); fmt[11] = (uint8_t)(bytesec >> 24);
    fmt[12] = 2;                            /* block align */
    fmt[14] = 16;                           /* bits */
    buf_put(out, fmt, sizeof fmt);
    buf_put(out, "data", 4);
    put_le32(out, bytes);
    buf_put(out, pcm, bytes);
}

/* ---- JSON ------------------------------------------------------------- */

static int test_json(void) {
    const char *doc =
        "{ \"a\": [1, 2.5, -3e2, true, false, null],"
        "  \"s\": \"x\\ty\\u00e9\\u20ac\\\"q\\\\\","
        "  \"o\": { \"nested\": { \"deep\": 7 } },"
        "  \"empty\": [], \"sempty\": \"\" }";
    jg_error e;
    jg_json *root = jg_json_parse(doc, strlen(doc), &e);
    CHECK(root && root->kind == JG_JSON_OBJECT);

    const jg_json *a = jg_json_get(root, "a");
    CHECK(jg_json_count(a) == 6);
    CHECK(jg_json_int(jg_json_at(a, 0), -1) == 1);
    CHECK(jg_json_num(jg_json_at(a, 1), -1) == 2.5);
    CHECK(jg_json_num(jg_json_at(a, 2), 0) == -300.0);
    CHECK(jg_json_bool(jg_json_at(a, 3), false) == true);
    CHECK(jg_json_bool(jg_json_at(a, 4), true) == false);
    CHECK(jg_json_at(a, 5)->kind == JG_JSON_NULL);

    /* Tab, 2-byte UTF-8, 3-byte UTF-8, quote, backslash. */
    const char *s = jg_json_str(jg_json_get(root, "s"), NULL);
    CHECK(s && strcmp(s, "x\ty\xC3\xA9\xE2\x82\xAC\"q\\") == 0);

    CHECK(jg_json_int(jg_json_get(jg_json_get(jg_json_get(root, "o"),
                                             "nested"), "deep"), -1) == 7);
    CHECK(jg_json_count(jg_json_get(root, "empty")) == 0);
    CHECK(strcmp(jg_json_str(jg_json_get(root, "sempty"), "?"), "") == 0);
    CHECK(jg_json_at(a, 6) == NULL);
    CHECK(jg_json_get(root, "nope") == NULL);
    jg_json_free(root);

    /* Rejections: a machine-written manifest must not parse half way. */
    const char *bad[] = {
        "",                                        /* nothing */
        "{",                                       /* unterminated object */
        "{\"a\": }",                               /* missing value */
        "{\"a\" 1}",                               /* missing colon */
        "[1,]",                                    /* trailing comma */
        "[1] x",                                   /* trailing garbage */
        "\"\\q\"",                                 /* bad escape */
        "\"unterminated",                          /* unterminated string */
        "tru",                                     /* truncated literal */
        "01x",                                     /* bad number tail */
        "\"\\u00\"",                               /* short \\u */
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        jg_error err;
        jg_json *t = jg_json_parse(bad[i], strlen(bad[i]), &err);
        if (t) {
            fprintf(stderr, "case %zu parsed but should not: %s\n", i, bad[i]);
            jg_json_free(t);
            CHECK(0);
        }
    }

    /* Deep nesting is rejected rather than blowing the stack. */
    char deep[512];
    size_t n = 0;
    for (int i = 0; i < 100 && n < sizeof deep - 2; i++) deep[n++] = '[';
    for (int i = 0; i < 100 && n < sizeof deep - 1; i++) deep[n++] = ']';
    jg_error derr;
    jg_json *d = jg_json_parse(deep, n, &derr);
    CHECK(d == NULL);
    return 0;
}

/* ---- PNG -------------------------------------------------------------- */

static void write_file(const char *path, const void *data, size_t n);

static int test_png(void) {
    CHECK(jg_png_supported());
    const uint16_t w = 4, h = 3;
    const uint8_t rows[4 * 3] = {
        10, 11, 12, 13,
        20, 21, 22, 23,
        30, 31, 32, 33,
    };
    buf png = { 0 };
    build_png(&png, rows, w, h);

    jg_png p;
    jg_error e;
    if (jg_png_decode(png.data, png.n, &p, &e) != JG_OK) {
        fprintf(stderr, "png decode: %s\n", e.msg);
        CHECK(0);
    }
    CHECK(p.width == w && p.height == h && p.count == (size_t)w * h);
    CHECK(memcmp(p.indices, rows, sizeof rows) == 0);
    jg_png_free(&p);

    /* Rejections. */
    {
        uint8_t broken[64];
        memcpy(broken, png.data, 8);
        broken[0] = 0;
        jg_error err;
        CHECK(jg_png_decode(broken, 8, &p, &err) == JG_ERR);
    }
    {
        /* Not a palette PNG: colour type 2 (truecolour) is out of scope. */
        buf copy = { 0 };
        buf_put(&copy, png.data, png.n);
        copy.data[8 + 8 + 9] = 2;                 /* IHDR colour type */
        jg_error err;
        CHECK(jg_png_decode(copy.data, copy.n, &p, &err) == JG_ERR);
        free(copy.data);
    }
    {
        buf copy = { 0 };
        buf_put(&copy, png.data, png.n);
        copy.data[8 + 8 + 12] = 1;                /* IHDR interlace */
        jg_error err;
        CHECK(jg_png_decode(copy.data, copy.n, &p, &err) == JG_ERR);
        free(copy.data);
    }
    {
        /* Truncated after the signature. */
        jg_error err;
        CHECK(jg_png_decode(png.data, 8, &p, &err) == JG_ERR);
    }
    free(png.data);
    return 0;
}

/* ---- manifest provider ------------------------------------------------ */

/* Leave nothing behind: ctest runs in the build directory, but a developer
   running the binary by hand usually runs it in the repository. */
static void remove_dir_with(const char *dir, const char *const *names) {
    char path[256];
    for (size_t i = 0; names[i]; i++) {
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        remove(path);
    }
#ifdef _WIN32
    _rmdir(dir);
#else
    rmdir(dir);
#endif
}

static void make_dir(const char *path) {
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0777);
#endif
}

static void write_file(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(data, 1, n, f);
    fclose(f);
}

static int test_manifest(void) {
    const char *dir = "jg_assets_test";
    make_dir(dir);

    /* Two sprites; the second has a padded stride (5 wide, 8 stride) so the
       loader's pad-zeroing is covered. Rows are written bottom-up, which is the
       export's DIB order, so the loader must hand them back flipped. */
    const uint16_t w0 = 5, h0 = 2;
    const uint8_t sp0[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    buf png0 = { 0 };
    build_png(&png0, sp0, w0, h0);
    char path0[256];
    snprintf(path0, sizeof path0, "%s/sp0.png", dir);
    write_file(path0, png0.data, png0.n);
    free(png0.data);

    const uint8_t sp1[6] = { 40, 41, 42, 43, 44, 45 };
    buf png1 = { 0 };
    build_png(&png1, sp1, 3, 2);
    char path1[256];
    snprintf(path1, sizeof path1, "%s/sp1.png", dir);
    write_file(path1, png1.data, png1.n);

    /* sp1's manifest entry claims a stride of 4 (padded) for its 3x2 image. */
    /* Sound 20 has a plain priority; 21 sets the high flag byte, which is the
       gate override and forces the priority to 0 (jg_audio_source's rule). */
    const int16_t pcm_a[4] = { 100, -200, 300, -32768 };
    const int16_t pcm_b[2] = { 7, -7 };
    buf wav0 = { 0 };
    build_wav(&wav0, pcm_a, (uint32_t)sizeof pcm_a, 22050);
    char wpath0[256];
    snprintf(wpath0, sizeof wpath0, "%s/s0.wav", dir);
    write_file(wpath0, wav0.data, wav0.n);
    free(wav0.data);
    buf wav1 = { 0 };
    build_wav(&wav1, pcm_b, (uint32_t)sizeof pcm_b, 22050);
    char wpath1[256];
    snprintf(wpath1, sizeof wpath1, "%s/s1.wav", dir);
    write_file(wpath1, wav1.data, wav1.n);
    free(wav1.data);

    const char *manifest =
        "{\n"
        "  \"container\": \"TEST.BIN\",\n"
        "  \"palette\": [[1,2,3], [4,5,6]],\n"
        "  \"sprites\": [\n"
        "    {\"res\": 7, \"uid\": \"0x8ad6\", \"w\": 5, \"h\": 2, \"stride\": 5,\n"
        "     \"hot\": [-3, 9], \"flags\": 32768, \"file\": \"sp0.png\"},\n"
        "    {\"res\": 12, \"uid\": \"0x8adb\", \"w\": 3, \"h\": 2, \"stride\": 4,\n"
        "     \"hot\": [0, 0], \"flags\": 0, \"file\": \"sp1.png\"}\n"
        "  ],\n"
        "  \"sounds\": [\n"
        "    {\"res\": 20, \"uid\": \"0x8ae3\", \"priority\": -3, \"flags\": 0,\n"
        "     \"coded\": true, \"rate\": 22050, \"bits\": 16, \"channels\": 1,\n"
        "     \"file\": \"s0.wav\"},\n"
        "    {\"res\": 21, \"uid\": \"0x8ae4\", \"priority\": 9, \"flags\": 256,\n"
        "     \"coded\": true, \"rate\": 22050, \"bits\": 16, \"channels\": 1,\n"
        "     \"file\": \"s1.wav\"}\n"
        "  ]\n"
        "}\n";
    char mpath[256];
    snprintf(mpath, sizeof mpath, "%s/manifest.json", dir);
    write_file(mpath, manifest, strlen(manifest));

    jg_error e;
    jg_assets *a = jg_assets_open(dir, &e);
    if (!a) {
        fprintf(stderr, "jg_assets_open: %s\n", e.msg);
        CHECK(0);
    }
    CHECK(jg_assets_sprite_count(a) == 2);

    jg_sprite_hdr h;
    CHECK(jg_assets_sprite_header(a, 7, &h));
    CHECK(h.width == 5 && h.stride == 5 && h.count == 2 && h.uid == 0x8AD6);
    CHECK(h.hot_x == -3 && h.hot_y == 9 && h.flags == 0x8000);
    CHECK(!jg_assets_sprite_header(a, 8, &h));   /* not in the set */
    CHECK(!jg_assets_has_sprite(a, 99));

    /* Decode: the loader flips DIB rows to display order. */
    uint8_t px[16];
    memset(px, 0xEE, sizeof px);
    CHECK(jg_assets_sprite_decode(a, 7, px, sizeof px, &h, &e) == JG_OK);
    const uint8_t want0[10] = { 6, 7, 8, 9, 10, 1, 2, 3, 4, 5 };
    CHECK(memcmp(px, want0, 10) == 0);

    /* Padded stride: rows zero-extended past width, still flipped. */
    uint8_t px1[8];
    memset(px1, 0xEE, sizeof px1);
    CHECK(jg_assets_sprite_decode(a, 12, px1, sizeof px1, &h, &e) == JG_OK);
    CHECK(h.stride == 4 && h.count == 2);
    const uint8_t want1[8] = { 43, 44, 45, 0, 40, 41, 42, 0 };
    CHECK(memcmp(px1, want1, 8) == 0);

    /* Short buffer is an error, not a partial write. */
    CHECK(jg_assets_sprite_decode(a, 7, px, 9, &h, &e) == JG_ERR);

    /* --- type-7 sounds: the WAV is already PCM, and the gate rules come from
       the manifest's fields, so the mixer sees the same voice fields either
       way. --- */
    CHECK(jg_assets_has_sound(a, 20) && jg_assets_has_sound(a, 21));
    CHECK(!jg_assets_has_sound(a, 22));
    jg_audio_src src;
    jg_audio_hdr ah;
    CHECK(jg_assets_sound(a, 20, &src, &ah, &e) == JG_OK);
    CHECK(src.bits == 16 && !src.coded && src.len == sizeof pcm_a);
    CHECK(memcmp(src.data, pcm_a, sizeof pcm_a) == 0);
    CHECK(!src.forced && src.priority == -3);
    CHECK(ah.uid == 0x8AE3 && ah.rate == 22050 && ah.bits == 16 && !ah.coded);
    CHECK(ah.flags == 0 && ah.param == -3 && ah.format == 1 && ah.channels == 1);
    /* High flag byte: gate override, and the priority is forced to 0. */
    CHECK(jg_assets_sound(a, 21, &src, &ah, &e) == JG_OK);
    CHECK(src.forced && src.priority == 0);
    CHECK(src.len == sizeof pcm_b && memcmp(src.data, pcm_b, sizeof pcm_b) == 0);
    /* uid -> resource index, the lookup a script pack needs (it has no media
       headers to read a uid out of). */
    size_t res = 0;
    CHECK(jg_assets_find_uid(a, 1, 0x8AD6, &res) && res == 7);
    CHECK(jg_assets_find_uid(a, 1, 0x8ADB, &res) && res == 12);
    CHECK(jg_assets_find_uid(a, 7, 0x8AE3, &res) && res == 20);
    CHECK(!jg_assets_find_uid(a, 1, 0x8AE3, &res));   /* a sound uid, type 1 */
    CHECK(!jg_assets_find_uid(a, 7, 0x8AD6, &res));   /* a sprite uid, type 7 */
    CHECK(!jg_assets_find_uid(a, 1, 0x1234, &res));   /* unknown */
    CHECK(!jg_assets_find_uid(a, 1, 0, &res));        /* uid 0 is "no uid" */
    CHECK(!jg_assets_find_uid(a, 15, 0x8AD6, &res));  /* only media types */

    /* The cache: a second call must return the same buffer, not re-read. */
    const uint8_t *first = src.data;
    CHECK(jg_assets_sound(a, 21, &src, &ah, &e) == JG_OK && src.data == first);

    const jg_blob *pal = jg_assets_palette(a);
    CHECK(pal && pal->size == 8 && pal->data[0] == 1 && pal->data[5] == 5 &&
          pal->data[6] == 6 && pal->data[7] == 0);
    jg_assets_close(a);

    /* A manifest with a broken sprite entry fails loudly. */
    write_file(mpath, "{\"sprites\":[{\"res\":1}]}", 24);
    jg_error err;
    CHECK(jg_assets_open(dir, &err) == NULL);
    /* And a missing file fails with a reason. */
    CHECK(jg_assets_open("no_such_assets_dir", &err) == NULL);

    free(png1.data);
    static const char *const leftovers[] = { "manifest.json", "sp0.png",
                                            "sp1.png", "s0.wav", "s1.wav",
                                            NULL };
    remove_dir_with(dir, leftovers);
    return 0;
}

int main(void) {
    if (test_json()) return 1;
    if (!jg_png_supported()) {
        /* The JSON reader is worth testing everywhere; the PNG/manifest half
           needs zlib, which a Windows (MSVC) build does not have by default. */
        fprintf(stderr, "json: ok; png/manifest: skipped (no zlib in this build)\n");
        return 77;
    }
    if (test_png()) return 1;
    if (test_manifest()) return 1;
    printf("assets: json, png and manifest provider ok\n");
    return 0;
}
