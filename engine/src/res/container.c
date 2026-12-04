#include "jungle/container.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOT_TABLE 0xBE
#define IDX_RECORD 10

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24));
}

static bool is_dir_type(uint16_t t) {
    return t == 9 || t == 10 || t == 11 || t == 13 || t == 14 || t == 15 || t == 16;
}

jg_status jg_container_open_mem(const uint8_t *bytes, size_t n,
                               jg_container *c, jg_error *e) {
    memset(c, 0, sizeof *c);
    if (n < SLOT_TABLE + 9 * 8) { jg_error_set(e, "container: file too small"); return JG_ERR; }
    if (bytes[0] != '7' || bytes[1] != 'L') { jg_error_set(e, "container: bad magic"); return JG_ERR; }

    c->data = malloc(n);
    if (!c->data) { jg_error_set(e, "container: out of memory"); return JG_ERR; }
    memcpy(c->data, bytes, n);
    c->size = n;

    for (int i = 0; i < 9; i++) {
        c->slot_off[i]  = rd32(c->data + SLOT_TABLE + i * 8);
        c->slot_size[i] = rd32(c->data + SLOT_TABLE + i * 8 + 4);
    }

    /* index (slot 0) */
    uint32_t io = c->slot_off[0], is = c->slot_size[0];
    if ((size_t)io + is > n || is % IDX_RECORD != 0) {
        jg_error_set(e, "container: index slot out of range"); goto fail;
    }
    c->index_count = is / IDX_RECORD;
    c->index = malloc(c->index_count * sizeof *c->index);
    if (!c->index) { jg_error_set(e, "container: out of memory"); goto fail; }
    for (size_t i = 0; i < c->index_count; i++) {
        const uint8_t *r = c->data + io + i * IDX_RECORD;
        c->index[i].type = rd16(r);
        c->index[i].off  = rd32(r + 2);
        c->index[i].size = rd32(r + 6);
    }

    /* palette (slot 6) */
    uint32_t po = c->slot_off[6], ps = c->slot_size[6];
    if ((size_t)po + ps > n) { jg_error_set(e, "container: palette out of range"); goto fail; }
    c->palette.data = c->data + po;
    c->palette.size = ps;

    /* validate slot 5 base if any directory-typed records exist */
    for (size_t i = 0; i < c->index_count; i++) {
        if (is_dir_type(c->index[i].type)) {
            if ((size_t)c->slot_off[5] + c->slot_size[5] > n) {
                jg_error_set(e, "container: dir heap out of range"); goto fail;
            }
            break;
        }
    }
    return JG_OK;

fail:
    jg_container_close(c);
    return JG_ERR;
}

jg_status jg_container_open(const char *path, jg_container *c, jg_error *e) {
    FILE *f = fopen(path, "rb");
    if (!f) { jg_error_set(e, "cannot open %s", path); return JG_ERR; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); jg_error_set(e, "empty file %s", path); return JG_ERR; }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); jg_error_set(e, "out of memory"); return JG_ERR; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf); fclose(f); jg_error_set(e, "short read on %s", path); return JG_ERR;
    }
    fclose(f);
    jg_status st = jg_container_open_mem(buf, (size_t)sz, c, e);
    free(buf);
    return st;
}

void jg_container_close(jg_container *c) {
    free(c->index);
    free(c->data);
    memset(c, 0, sizeof *c);
}

jg_status jg_container_resource(const jg_container *c, size_t index,
                               jg_blob *out, jg_error *e) {
    if (index >= c->index_count) { jg_error_set(e, "resource %zu out of range", index); return JG_ERR; }
    const jg_index_rec *r = &c->index[index];
    uint64_t base = is_dir_type(r->type) ? c->slot_off[5] : 0;
    uint64_t start = base + r->off;
    if (start + r->size > c->size) {
        jg_error_set(e, "resource %zu spans past EOF", index);
        return JG_ERR;
    }
    out->data = c->data + start;
    out->size = r->size;
    return JG_OK;
}

bool jg_container_find_uid(const jg_container *c, uint16_t type, uint16_t uid,
                          size_t *index_out) {
    size_t uid_off = (type == 7) ? 0x0A : 0x0E;   /* type 1 -> 0x0E */
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type != type) continue;
        jg_blob b;
        jg_error tmp;
        if (jg_container_resource(c, i, &b, &tmp) != JG_OK) continue;
        if (b.size < uid_off + 2) continue;
        if (rd16(b.data + uid_off) == uid) { *index_out = i; return true; }
    }
    return false;
}

bool jg_container_name(const jg_container *c, size_t i, const char **s,
                       size_t *len) {
    uint32_t off = c->slot_off[4], size = c->slot_size[4];
    if (size == 0 || (size_t)off + size > c->size) return false;
    const char *p = (const char *)c->data + off;
    const char *end = p + size;
    size_t seen = 0;
    while (p < end) {
        const char *q = p;
        while (q < end && *q) q++;
        if (q >= end) return false;             /* not NUL-terminated */
        if (q > p) {                            /* skip empty fields, as
                                                   parse_names() does */
            if (seen == i) {
                *s = p;
                if (len) *len = (size_t)(q - p);
                return true;
            }
            seen++;
        }
        p = q + 1;
    }
    return false;
}
