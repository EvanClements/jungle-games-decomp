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

typedef struct {
    uint16_t res, uid, flags, bits, channels;
    int16_t  priority;          /* header +8, the authored gate value */
    uint32_t rate;
    char    *file;              /* WAV, relative to the set's directory */
    int16_t *pcm;               /* decoded by load_wav on first use */
    size_t   pcm_len;           /* bytes */
} sound_entry;

struct jg_assets {
    char         *dir;
    sprite_entry *sprites;
    size_t        sprite_count;
    sound_entry  *sounds;
    size_t        sound_count;
    uint8_t      *pal_bytes;    /* owned; 4 bytes per entry (R,G,B,0) */
    jg_blob       palette;      /* a view of pal_bytes */
};

static int cmp_entry(const void *a, const void *b) {
    const sprite_entry *x = a, *y = b;
    return (x->res > y->res) - (x->res < y->res);
}

static int cmp_sound(const void *a, const void *b) {
    const sound_entry *x = a, *y = b;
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
    for (size_t i = 0; i < a->sound_count; i++) {
        free(a->sounds[i].file);
        free(a->sounds[i].pcm);
    }
    free(a->sounds);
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

/* ---- type-7 sounds ---------------------------------------------------- */

/* The export writes the *decoded* PCM as a plain 16-bit WAV (tools/audio7l.py
   write_wav), so the reader only has to find "fmt " and "data" -- no codec. */
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static uint16_t le16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* Load and decode one WAV into entry->pcm. Idempotent: the second call is a
   no-op. */
static bool load_wav(jg_assets *a, sound_entry *en, jg_error *e) {
    if (en->pcm) return true;
    char *path = join(a->dir, en->file);
    if (!path) { jg_error_set(e, "assets: out of memory"); return false; }
    FILE *f = fopen(path, "rb");
    if (!f) {
        jg_error_set(e, "assets: cannot open %s", path);
        free(path);
        return false;
    }
    long size;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 12 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        jg_error_set(e, "assets: %s is not a readable WAV", path);
        free(path);
        return false;
    }
    uint8_t *data = malloc((size_t)size);
    bool ok = data && fread(data, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok) {
        free(data);
        jg_error_set(e, "assets: read error on %s", path);
        free(path);
        return false;
    }
    bool good = memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WAVE", 4) == 0;
    uint16_t fmt = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t *pcm = NULL;
    size_t pcm_len = 0;
    /* RIFF chunks are {4cc id, u32 length, payload, pad byte if odd}; the whole
       file is "RIFF" + size + "WAVE" + chunks, so the first chunk starts at 12.
       (The id comes first -- reading the length at the chunk start silently
       yields 0x20746D66 for "fmt " and every sound is rejected.) */
    for (size_t p = 12; good && p + 8 <= (size_t)size; ) {
        const uint8_t *type = data + p;
        uint32_t len = le32(data + p + 4);
        const uint8_t *body = data + p + 8;
        if (len > (uint32_t)size - p - 8) { good = false; break; }
        if (memcmp(type, "fmt ", 4) == 0 && len >= 16) {
            fmt = le16(body);
            channels = le16(body + 2);
            rate = le32(body + 4);
            bits = le16(body + 14);
        } else if (memcmp(type, "data", 4) == 0) {
            pcm = body;
            pcm_len = len;
        }
        p += 8 + len + (len & 1);        /* chunks are word aligned */
    }
    if (!good || !pcm || fmt != 1 || bits != 16 || channels != 1 ||
        rate != en->rate || pcm_len == 0) {
        jg_error_set(e, "assets: %s: expected 16-bit mono PCM at %u Hz "
                        "(RIFF ok=%d fmt=%u ch=%u bits=%u rate=%u bytes=%zu)",
                     path, en->rate, good, fmt, channels, bits, rate, pcm_len);
        free(data);
        free(path);
        return false;
    }
    en->pcm = malloc(pcm_len);
    if (!en->pcm) {
        free(data);
        jg_error_set(e, "assets: out of memory");
        free(path);
        return false;
    }
    memcpy(en->pcm, pcm, pcm_len);
    en->pcm_len = pcm_len;
    free(data);
    free(path);
    return true;
}

static bool load_sounds(const jg_json *root, jg_assets *a, jg_error *e) {
    const jg_json *arr = jg_json_get(root, "sounds");
    size_t n = jg_json_count(arr);
    if (n == 0) return true;
    a->sounds = calloc(n, sizeof *a->sounds);
    if (!a->sounds) { jg_error_set(e, "assets: out of memory"); return false; }
    for (size_t i = 0; i < n; i++) {
        const jg_json *s = jg_json_at(arr, i);
        sound_entry *en = &a->sounds[a->sound_count];
        long res = jg_json_int(jg_json_get(s, "res"), -1);
        const char *file = jg_json_str(jg_json_get(s, "file"), NULL);
        if (res < 0 || res > 65535 || !file || !*file) {
            jg_error_set(e, "assets: sound entry %zu is missing res/file", i);
            return false;
        }
        en->res = (uint16_t)res;
        en->flags = (uint16_t)jg_json_int(jg_json_get(s, "flags"), 0);
        en->priority = (int16_t)jg_json_int(jg_json_get(s, "priority"), 0);
        en->rate = (uint32_t)jg_json_int(jg_json_get(s, "rate"), 22050);
        en->bits = (uint16_t)jg_json_int(jg_json_get(s, "bits"), 16);
        en->channels = (uint16_t)jg_json_int(jg_json_get(s, "channels"), 1);
        en->file = dupstr(file);
        if (!en->file) { jg_error_set(e, "assets: out of memory"); return false; }
        if (!parse_uid(jg_json_str(jg_json_get(s, "uid"), NULL), &en->uid))
            en->uid = 0;
        a->sound_count++;
    }
    qsort(a->sounds, a->sound_count, sizeof *a->sounds, cmp_sound);
    for (size_t i = 1; i < a->sound_count; i++)
        if (a->sounds[i].res == a->sounds[i - 1].res) {
            jg_error_set(e, "assets: sound resource %u appears twice",
                         a->sounds[i].res);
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
    bool ok = load_palette(root, a, e) && load_sprites(root, a, e) &&
              load_sounds(root, a, e);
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

/* Binary search over the sound table (sorted in open, like the sprites). */
static sound_entry *find_sound(const jg_assets *a, size_t res) {
    if (!a || a->sound_count == 0) return NULL;
    size_t lo = 0, hi = a->sound_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (a->sounds[mid].res == res) return &a->sounds[mid];
        if (a->sounds[mid].res < res) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

bool jg_assets_find_uid(const jg_assets *a, uint16_t type, uint16_t uid,
                        size_t *res) {
    if (!a || !uid) return false;
    if (type == 1) {
        /* The table is sorted by resource index, not uid; the scan is linear and
           only ever over the sprites (a scene does this a few hundred times at
           load). */
        for (size_t i = 0; i < a->sprite_count; i++)
            if (a->sprites[i].uid == uid) {
                if (res) *res = a->sprites[i].res;
                return true;
            }
        return false;
    }
    if (type == 7) {
        for (size_t i = 0; i < a->sound_count; i++)
            if (a->sounds[i].uid == uid) {
                if (res) *res = a->sounds[i].res;
                return true;
            }
        return false;
    }
    return false;
}

bool jg_assets_has_sound(const jg_assets *a, size_t res) {
    return find_sound(a, res) != NULL;
}

jg_status jg_assets_sound(jg_assets *a, size_t res, jg_audio_src *src,
                          jg_audio_hdr *h, jg_error *e) {
    if (!a || !src) { jg_error_set(e, "assets: no asset set"); return JG_ERR; }
    sound_entry *en = find_sound(a, res);
    if (!en) { jg_error_set(e, "assets: no sound for resource %zu", res); return JG_ERR; }
    if (!load_wav(a, en, e)) return JG_ERR;
    if (h) {
        memset(h, 0, sizeof *h);
        h->payload_len = (uint32_t)en->pcm_len;
        h->flags = en->flags;
        h->coded = 0;                 /* the WAV is already PCM */
        h->param = en->priority;
        h->uid = en->uid;
        h->format = 1;
        h->channels = 1;
        h->rate = en->rate;
        h->avg_bytes = en->rate * 2u;
        h->align = 2;
        h->bits = 16;
    }
    src->data = (const uint8_t *)en->pcm;
    src->len = en->pcm_len;
    src->bits = 16;
    src->coded = false;
    /* jg_audio_source's rules, from the fields the manifest carries: the high
       flag byte is the gate override and it also forces the priority to 0. */
    src->forced = (en->flags >> 8) != 0;
    src->priority = src->forced ? 0 : en->priority;
    return JG_OK;
}

const jg_blob *jg_assets_palette(const jg_assets *a) {
    if (!a || !a->pal_bytes) return NULL;
    return &a->palette;
}
