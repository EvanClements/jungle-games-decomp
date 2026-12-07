#include "jungle/assets.h"
#include "jungle/json.h"
#include "jungle/png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* See jungle/assets.h. The manifest is parsed once into a flat sprite table
   (sorted by resource index) plus the palette; PNG files are decoded on demand,
   because a container can carry a thousand sprites and a frame uses a handful. */

typedef struct {
    uint16_t res, width, stride, count, flags, uid;
    int16_t  hot_x, hot_y;
    char    *file;              /* relative to the set's directory */
} sprite_entry;

struct jg_assets {
    char         *dir;
    sprite_entry *sprites;
    size_t        sprite_count;
    uint8_t      *pal_bytes;    /* owned; 4 bytes per entry (R,G,B,0) */
    jg_blob       palette;      /* a view of pal_bytes */
};

static int cmp_entry(const void *a, const void *b) {
    const sprite_entry *x = a, *y = b;
    return (x->res > y->res) - (x->res < y->res);
}

static char *dupstr(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char *join(const char *dir, const char *file) {
    size_t dl = strlen(dir), fl = strlen(file);
    char *p = malloc(dl + 1 + fl + 1);
    if (!p) return NULL;
    memcpy(p, dir, dl);
    p[dl] = '/';
    memcpy(p + dl + 1, file, fl + 1);
    return p;
}

void jg_assets_close(jg_assets *a) {
    if (!a) return;
    for (size_t i = 0; i < a->sprite_count; i++) free(a->sprites[i].file);
    free(a->sprites);
    free(a->pal_bytes);
    free(a->dir);
    free(a);
}

/* "0x8add" -> 0x8add; also accepts plain decimal, which is what a hand-edited
   manifest is likely to hold. 0 is a valid uid, so failures are reported. */
static bool parse_uid(const char *s, uint16_t *out) {
    if (!s || !*s) return false;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 0);
    if (!end || *end != 0 || v > 0xFFFF) return false;
    *out = (uint16_t)v;
    return true;
}

static bool load_palette(const jg_json *root, jg_assets *a, jg_error *e) {
    const jg_json *pal = jg_json_get(root, "palette");
    size_t n = jg_json_count(pal);
    if (n == 0) return true;                 /* absent: sprites only */
    if (n > 256) n = 256;
    a->pal_bytes = calloc(n, 4);
    if (!a->pal_bytes) { jg_error_set(e, "assets: out of memory"); return false; }
    a->palette.data = a->pal_bytes;
    a->palette.size = n * 4;
    for (size_t i = 0; i < n; i++) {
        const jg_json *c = jg_json_at(pal, i);
        if (!c || c->kind != JG_JSON_ARRAY || jg_json_count(c) < 3) {
            jg_error_set(e, "assets: palette entry %zu is not an [r,g,b] triple", i);
            return false;
        }
        for (size_t k = 0; k < 3; k++) {
            long v = jg_json_int(jg_json_at(c, k), -1);
            if (v < 0 || v > 255) {
                jg_error_set(e, "assets: palette entry %zu channel %zu = %ld out of range",
                             i, k, v);
                return false;
            }
            a->pal_bytes[i * 4 + k] = (uint8_t)v;
        }
    }
    return true;
}

static bool load_sprites(const jg_json *root, jg_assets *a, jg_error *e) {
    const jg_json *arr = jg_json_get(root, "sprites");
    size_t n = jg_json_count(arr);
    if (n == 0) return true;
    a->sprites = calloc(n, sizeof *a->sprites);
    if (!a->sprites) { jg_error_set(e, "assets: out of memory"); return false; }
    for (size_t i = 0; i < n; i++) {
        const jg_json *s = jg_json_at(arr, i);
        sprite_entry *en = &a->sprites[a->sprite_count];
        long res = jg_json_int(jg_json_get(s, "res"), -1);
        long w = jg_json_int(jg_json_get(s, "w"), -1);
        long h = jg_json_int(jg_json_get(s, "h"), -1);
        long stride = jg_json_int(jg_json_get(s, "stride"), w);
        const char *file = jg_json_str(jg_json_get(s, "file"), NULL);
        const jg_json *hot = jg_json_get(s, "hot");
        if (res < 0 || res > 65535 || w <= 0 || w > 65535 || h <= 0 || h > 65535 ||
            stride < w || stride > 65535 || !file || !*file) {
            jg_error_set(e, "assets: sprite entry %zu is missing res/w/h/stride/file", i);
            return false;
        }
        en->res = (uint16_t)res;
        en->width = (uint16_t)w;
        en->stride = (uint16_t)stride;
        en->count = (uint16_t)h;
        en->flags = (uint16_t)jg_json_int(jg_json_get(s, "flags"), 0x8000);
        en->hot_x = (int16_t)jg_json_int(jg_json_at(hot, 0), 0);
        en->hot_y = (int16_t)jg_json_int(jg_json_at(hot, 1), 0);
        en->file = dupstr(file);
        if (!en->file) { jg_error_set(e, "assets: out of memory"); return false; }
        if (!parse_uid(jg_json_str(jg_json_get(s, "uid"), NULL), &en->uid)) {
            /* uid is metadata (the manifest's, and the container's, identity
               field); a sprite without one is still drawable, so warn only. */
            en->uid = 0;
        }
        a->sprite_count++;
    }
    qsort(a->sprites, a->sprite_count, sizeof *a->sprites, cmp_entry);
    for (size_t i = 1; i < a->sprite_count; i++)
        if (a->sprites[i].res == a->sprites[i - 1].res) {
            jg_error_set(e, "assets: sprite resource %u appears twice",
                         a->sprites[i].res);
            return false;
        }
    return true;
}

jg_assets *jg_assets_open(const char *dir, jg_error *e) {
    if (!jg_png_supported()) {
        jg_error_set(e, "assets: this build has no zlib, so PNG sprites cannot "
                        "be read");
        return NULL;
    }
    if (!dir || !*dir) { jg_error_set(e, "assets: no directory"); return NULL; }
    char *path = join(dir, "manifest.json");
    if (!path) { jg_error_set(e, "assets: out of memory"); return NULL; }
    jg_json *root = jg_json_parse_file(path, e);
    free(path);
    if (!root) return NULL;

    jg_assets *a = calloc(1, sizeof *a);
    if (!a) {
        jg_json_free(root);
        jg_error_set(e, "assets: out of memory");
        return NULL;
    }
    a->dir = dupstr(dir);
    if (!a->dir) {
        jg_json_free(root);
        free(a);
        jg_error_set(e, "assets: out of memory");
        return NULL;
    }
    bool ok = load_palette(root, a, e) && load_sprites(root, a, e);
    jg_json_free(root);
    if (!ok) { jg_assets_close(a); return NULL; }
    return a;
}

size_t jg_assets_sprite_count(const jg_assets *a) {
    return a ? a->sprite_count : 0;
}

bool jg_assets_sprite_res(const jg_assets *a, size_t i, size_t *res) {
    if (!a || i >= a->sprite_count) return false;
    if (res) *res = a->sprites[i].res;
    return true;
}

/* Binary search by resource index (the table is sorted in open). */
static const sprite_entry *find(const jg_assets *a, size_t res) {
    if (!a || a->sprite_count == 0) return NULL;
    size_t lo = 0, hi = a->sprite_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (a->sprites[mid].res == res) return &a->sprites[mid];
        if (a->sprites[mid].res < res) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

bool jg_assets_has_sprite(const jg_assets *a, size_t res) {
    return find(a, res) != NULL;
}

static void fill_header(const sprite_entry *en, jg_sprite_hdr *h) {
    memset(h, 0, sizeof *h);
    h->header_size = 0x14;         /* the shipped header size, for reference */
    h->width = en->width;
    h->stride = en->stride;
    h->count = en->count;
    h->flags = en->flags;
    h->hot_x = en->hot_x;
    h->hot_y = en->hot_y;
    h->uid = en->uid;
}

bool jg_assets_sprite_header(const jg_assets *a, size_t res, jg_sprite_hdr *h) {
    const sprite_entry *en = find(a, res);
    if (!en || !h) return false;
    fill_header(en, h);
    return true;
}

jg_status jg_assets_sprite_decode(const jg_assets *a, size_t res,
                                  uint8_t *dst, size_t dst_cap,
                                  jg_sprite_hdr *h, jg_error *e) {
    const sprite_entry *en = find(a, res);
    if (!en) { jg_error_set(e, "assets: no sprite for resource %zu", res); return JG_ERR; }
    size_t want = (size_t)en->stride * (size_t)en->count;
    if (!dst || dst_cap < want) {
        jg_error_set(e, "assets: sprite %zu needs %zu bytes, have %zu",
                     res, want, dst_cap);
        return JG_ERR;
    }
    char *path = join(a->dir, en->file);
    if (!path) { jg_error_set(e, "assets: out of memory"); return JG_ERR; }
    FILE *f = fopen(path, "rb");
    if (!f) {
        jg_error_set(e, "assets: cannot open %s", path);
        free(path);
        return JG_ERR;
    }
    size_t cap = 1 << 16, n = 0;
    uint8_t *bytes = malloc(cap);
    if (!bytes) { fclose(f); free(path); jg_error_set(e, "assets: out of memory"); return JG_ERR; }
    for (;;) {
        if (n == cap) {
            uint8_t *bigger = realloc(bytes, cap * 2);
            if (!bigger) {
                free(bytes); fclose(f); free(path);
                jg_error_set(e, "assets: out of memory");
                return JG_ERR;
            }
            bytes = bigger;
            cap *= 2;
        }
        size_t got = fread(bytes + n, 1, cap - n, f);
        n += got;
        if (got == 0) break;
    }
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) {
        jg_error_set(e, "assets: read error on %s", path);
        free(bytes);
        free(path);
        return JG_ERR;
    }
    jg_png png;
    jg_status s = jg_png_decode(bytes, n, &png, e);
    free(bytes);
    if (s == JG_OK && (png.width != en->width || png.height != en->count)) {
        jg_error_set(e, "assets: %s is %ux%u, manifest says %ux%u", path,
                     png.width, png.height, en->width, en->count);
        s = JG_ERR;
    }
    free(path);
    if (s != JG_OK) { jg_png_free(&png); return JG_ERR; }

    /* Two conversions, both in the open format rather than the loader:
       - PNG rows are `width` bytes packed (the whole point of keeping the
         stride in the manifest); the engine's buffers are `stride` per row
         with the pad zeroed, exactly like jg_sprite_decode leaves them.
       - the export keeps the container's DIB row order -- bottom row first,
         the same order decode_sprite reads out of the offset table -- while
         jg_sprite_decode flips to top-down display order. Do the same flip, or
         every sprite draws upside down (which is exactly how this was found:
         the first asset-rendered frame was the container frame mirrored). */
    for (size_t y = 0; y < en->count; y++) {
        uint8_t *row = dst + y * en->stride;
        const uint8_t *src = png.indices + (en->count - 1 - y) * en->width;
        memcpy(row, src, en->width);
        if (en->stride > en->width)
            memset(row + en->width, 0, en->stride - en->width);
    }
    jg_png_free(&png);
    if (h) fill_header(en, h);
    return JG_OK;
}

const jg_blob *jg_assets_palette(const jg_assets *a) {
    if (!a || !a->pal_bytes) return NULL;
    return &a->palette;
}
