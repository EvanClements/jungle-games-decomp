#include "jungle/container.h"
#include "jungle/sprite.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- builtin 57 (strcmp) site gate ----------------------------------- */

/* One shipped call site: findings/string_builtin.md section 2. `rpn` is the
   offset from the record start to its `push.imm 57`: the IF form's expression
   begins right after the 6-byte {tag, else, size} header, while the STMT form
   starts with push.addr (the 0x13FF result slot), so the builtin part is at
   +7. `a`,`b` are the two handle words, leftmost first. */
typedef struct {
    const char *file;
    size_t      res;
    size_t      off;
    uint16_t    tag;
    size_t      rpn;
    uint16_t    a, b;
} strcmp_site;

static const strcmp_site strcmp_sites[] = {
    /* Group A: IF strcmp(pool_a, pool_b) < 0 */
    { "JUNGBUGD.BIN", 133, 0x1d3, 0x4D, 6,  8,  9 },
    { "JUNGBUGD.BIN", 134, 0x0a4, 0x4D, 6,  8,  9 },
    { "JUNGBURP.BIN", 131, 0x1d3, 0x4D, 6,  8,  9 },
    { "JUNGBURP.BIN", 132, 0x0a4, 0x4D, 6,  8,  9 },
    { "JUNGHIPP.BIN", 132, 0x1d3, 0x4D, 6,  8,  9 },
    { "JUNGHIPP.BIN", 133, 0x0a4, 0x4D, 6,  8,  9 },
    { "JUNGPINB.BIN", 133, 0x1d3, 0x4D, 6,  8,  9 },
    { "JUNGPINB.BIN", 134, 0x0a4, 0x4D, 6,  8,  9 },
    { "JUNGSHOT.BIN", 131, 0x1d3, 0x4D, 6,  8,  9 },
    { "JUNGSHOT.BIN", 132, 0x0a4, 0x4D, 6,  8,  9 },
    /* SCOR's string variables are renumbered by one (section 2.1) */
    { "JUNGSCOR.BIN", 327, 0x1d3, 0x4D, 6,  9, 10 },
    { "JUNGSCOR.BIN", 328, 0x0a4, 0x4D, 6,  9, 10 },
    /* Group B: pool handle 11 against resource string 0x803E */
    { "JUNGBUGD.BIN", 418, 0x085, 0x4D, 6, 11, 0x803E },
    { "JUNGBURP.BIN", 416, 0x085, 0x4D, 6, 11, 0x803E },
    { "JUNGHIPP.BIN", 417, 0x085, 0x4D, 6, 11, 0x803E },
    { "JUNGPINB.BIN", 418, 0x085, 0x4D, 6, 11, 0x803E },
    { "JUNGSHOT.BIN", 416, 0x085, 0x4D, 6, 11, 0x803E },
    /* ... and the STMT form that stores the comparison in v13ff */
    { "JUNGBUGD.BIN", 424, 0x088, 0x4C, 7, 11, 0x803E },
    { "JUNGBURP.BIN", 422, 0x088, 0x4C, 7, 11, 0x803E },
    { "JUNGHIPP.BIN", 423, 0x088, 0x4C, 7, 11, 0x803E },
    { "JUNGPINB.BIN", 424, 0x088, 0x4C, 7, 11, 0x803E },
    { "JUNGSHOT.BIN", 422, 0x088, 0x4C, 7, 11, 0x803E },
};

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* The record must still be `push 57, push a, push b, call.builtin(argc=2)`: if
   the containers or the operand-stack model ever change, this fails. It
   deliberately does not check call.builtin's unused word (0x04 vs 0x03
   differs between the IF and STMT forms) and cannot notice a new 57 site
   outside this table. */
static int site_matches(const jg_container *c, const strcmp_site *s) {
    jg_blob res;
    jg_error e;
    if (jg_container_resource(c, s->res, &res, &e) != JG_OK) return 0;
    if (s->off + s->rpn + 14 > res.size) return 0;
    const uint8_t *rec = res.data + s->off;
    const uint8_t *x = rec + s->rpn;
    return rd16(rec) == s->tag
        && x[0] == 0x01 && rd16(x + 1) == 57
        && x[3] == 0x01 && rd16(x + 4) == s->a
        && x[6] == 0x01 && rd16(x + 7) == s->b
        && x[9] == 0x0C && rd16(x + 12) == 2;
}

static int check_strcmp_sites(const char *dir) {
    jg_container c;
    jg_error e;
    const char *open_file = NULL;
    bool is_open = false;
    char path[1024];
    int failed = 0;

    for (size_t i = 0; i < sizeof strcmp_sites / sizeof strcmp_sites[0]; i++) {
        const strcmp_site *s = &strcmp_sites[i];
        if (!open_file || strcmp(open_file, s->file) != 0) {
            if (is_open) jg_container_close(&c);
            is_open = false;
            snprintf(path, sizeof path, "%s/%s", dir, s->file);
            if (jg_container_open(path, &c, &e) != JG_OK) {
                fprintf(stderr, "open %s failed: %s\n", path, e.msg);
                return 1;
            }
            is_open = true;
            open_file = s->file;
        }
        if (!site_matches(&c, s)) {
            fprintf(stderr, "strcmp site lost: %s res%04zu +0x%04zx\n",
                    s->file, s->res, s->off);
            failed++;
        }
    }
    if (is_open) jg_container_close(&c);
    CHECK(failed == 0);
    printf("%zu strcmp call sites intact\n",
           sizeof strcmp_sites / sizeof strcmp_sites[0]);
    return 0;
}

/* The slot-4 names table, the only container text that could populate the
   string pool (findings/string_builtin.md section 5.3). Every shipped
   container starts with the same INI key, and the accessor stops at the end
   of the table instead of reading past it. */
static int check_names_table(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, "JUNGBUGD.BIN");
    jg_container c;
    jg_error e;
    if (jg_container_open(path, &c, &e) != JG_OK) {
        fprintf(stderr, "%s: %s\n", path, e.msg);
        return 1;
    }
    const char *name = NULL;
    size_t len = 0;
    CHECK(jg_container_name(&c, 0, &name, &len));
    CHECK(len == strlen("SlowCpu") && strcmp(name, "SlowCpu") == 0);
    /* Empty fields are skipped exactly like parse_names(): BUGD's raw table
       has a zero-length field after "Hyena", yet parse_names()[5] is Name%d. */
    CHECK(jg_container_name(&c, 4, &name, &len));
    CHECK(strcmp(name, "Hyena") == 0);
    CHECK(jg_container_name(&c, 5, &name, &len));
    CHECK(strcmp(name, "Name%d") == 0);
    CHECK(jg_container_name(&c, 6, &name, &len));
    CHECK(strcmp(name, "Score%d") == 0);
    CHECK(!jg_container_name(&c, 100000, &name, NULL));
    jg_container_close(&c);
    return 0;
}

/* Group B of the strcmp sites compares a pool handle against resource-string
   handle 0x803E. The conservative scene rule exists because that handle names
   container resource 62, a type-14 command stream, in all five files. */
static int check_strcmp_resource_ns(const char *dir) {
    static const char *const files[] = {
        "JUNGBUGD.BIN", "JUNGBURP.BIN", "JUNGHIPP.BIN", "JUNGPINB.BIN",
        "JUNGSHOT.BIN",
    };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, files[i]);
        jg_container c;
        jg_error e;
        if (jg_container_open(path, &c, &e) != JG_OK) {
            fprintf(stderr, "%s: %s\n", path, e.msg);
            return 1;
        }
        CHECK(62 < c.index_count);
        CHECK(c.index[62].type == 14);
        jg_container_close(&c);
    }
    return 0;
}

/* Decode every flags==0x0000 sprite in one container and check the size gate.
   Reads JUNGLE_DATA (a directory) and tries JUNGMAIN.BIN inside it.
   Exit 77 => ctest SKIP when JUNGLE_DATA is unset. */
/* The sprite header's third word is the row stride, and it is always `width`
   rounded up to a 4-byte boundary -- 11,506/11,506 type-1 sprites across the
   13 shipped containers, 0 exceptions (PROJECT.md, sprite format section;
   317 distinct (width, stride) pairs, 233 of them padded). Pinning it keeps a
   future repack from silently changing what "stride" means, and keeps the
   scatter form's `width == stride` requirement visible. Totals are pinned for
   the same reason the other corpus tests pin theirs: change them deliberately. */
static int check_sprite_stride(const char *dir) {
    static const char *const names[] = {
        "JUNGLE.BIN", "JUNGMAIN.BIN", "JUNGBUGD.BIN", "JUNGBURP.BIN",
        "JUNGHIPP.BIN", "JUNGPINB.BIN", "JUNGSHOT.BIN",
        "JUNGINT1.BIN", "JUNGINT2.BIN", "JUNGCRED.BIN", "JUNGOPTS.BIN",
        "JUNGPRTY.BIN", "JUNGSCOR.BIN",
    };
    size_t sprites = 0, scatter = 0, padded = 0, bad = 0;
    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, names[k]);
        jg_container c;
        jg_error e;
        if (jg_container_open(path, &c, &e) != JG_OK) {
            fprintf(stderr, "open %s failed: %s\n", path, e.msg);
            return 1;
        }
        for (size_t i = 0; i < c.index_count; i++) {
            if (c.index[i].type != 1) continue;
            jg_blob res;
            if (jg_container_resource(&c, i, &res, &e) != JG_OK) continue;
            jg_sprite_hdr h;
            if (jg_sprite_parse_header(&res, &h, &e) != JG_OK) continue;
            sprites++;
            if (h.flags == 0x0000) scatter++;
            if (h.stride != h.width) padded++;
            uint16_t want = (uint16_t)((h.width + 3u) & ~3u);
            if (h.stride != want) {
                if (bad++ < 8)
                    fprintf(stderr, "%s res %zu: width %u stride %u (want %u)\n",
                            names[k], i, h.width, h.stride, want);
            }
            if (h.flags == 0x0000 && h.stride != h.width) {
                if (bad++ < 8)
                    fprintf(stderr, "%s res %zu: scatter width %u != stride %u\n",
                            names[k], i, h.width, h.stride);
            }
        }
        jg_container_close(&c);
    }
    CHECK(bad == 0);                        /* stride != align4(width) */
    CHECK(sprites == 11506);                /* type-1 sprite count changed */
    CHECK(scatter == 28);                   /* flags-0 sprite count changed */
    CHECK(padded == 8682);                  /* padded-stride count changed */
    printf("sprite strides: %zu sprites, %zu padded, %zu scatter\n",
           sprites, padded, scatter);
    return 0;
}

int main(void) {
    const char *dir = getenv("JUNGLE_DATA");
    if (!dir || !dir[0]) { fprintf(stderr, "JUNGLE_DATA unset; skipping\n"); return 77; }

    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_container c;
    jg_error e;
    if (jg_container_open(path, &c, &e) != JG_OK) {
        fprintf(stderr, "open %s failed: %s\n", path, e.msg);
        return 1;
    }

    static uint8_t out[1024 * 1024];   /* 800*600 fits */
    int decoded = 0;
    for (size_t i = 0; i < c.index_count; i++) {
        if (c.index[i].type != 1) continue;
        jg_blob res;
        if (jg_container_resource(&c, i, &res, &e) != JG_OK) continue;
        jg_sprite_hdr h;
        if (jg_sprite_parse_header(&res, &h, &e) != JG_OK) continue;
        if (h.flags != 0x0000) continue;
        if (jg_sprite_decode(&res, out, sizeof out, &h, &e) != JG_OK) {
            fprintf(stderr, "res %zu decode failed: %s\n", i, e.msg);
            jg_container_close(&c);
            return 1;
        }
        decoded++;
    }
    jg_container_close(&c);
    CHECK(decoded >= 1);              /* JUNGMAIN has two scatter backgrounds */
    printf("decoded %d scatter backgrounds\n", decoded);
    if (check_strcmp_sites(dir)) return 1;
    if (check_names_table(dir)) return 1;
    if (check_strcmp_resource_ns(dir)) return 1;
    if (check_sprite_stride(dir)) return 1;
    return 0;
}
