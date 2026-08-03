#include "jungle/stream.h"
#include <stdlib.h>
#include <string.h>

static uint16_t rd16(const uint8_t *b, size_t p) {
    return (uint16_t)(b[p] | (uint16_t)(b[p + 1] << 8));
}

/* Fixed per-tag sizes from the engine's RecordSize table (0xD478).
   Returns 0 for tags not in the table. */
static uint16_t fixed_size(uint16_t tag) {
    switch (tag) {
    case 0x00: return 4;
    case 0x02: case 0x03: case 0x09: case 0x0A: case 0x0B: case 0x0E:
    case 0x15: case 0x1D: case 0x1F: case 0x23: case 0x25: case 0x35:
    case 0x40: case 0x43: case 0x51: case 0x5D: case 0x60: case 0x6A:
        return 4;
    case 0x04: case 0x12: case 0x16: case 0x17: case 0x21: return 18;
    case 0x05: case 0x0F: case 0x1E: case 0x24: case 0x27: case 0x28:
    case 0x29: case 0x2E: case 0x34: case 0x39: case 0x3A: case 0x3F:
    case 0x55:
        return 8;
    case 0x06: case 0x11: case 0x5C: return 14;
    case 0x07: case 0x22: case 0x2A: case 0x30: case 0x3B: case 0x3C:
    case 0x46: case 0x50: case 0x53: case 0x58:
        return 10;
    case 0x08: return 28;
    case 0x0C: case 0x13: case 0x18: case 0x31: case 0x36: case 0x37:
    case 0x4B: case 0x61:
        return 12;
    case 0x0D: case 0x2C: case 0x2D: case 0x45: return 2;
    case 0x10: return 24;
    case 0x14: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x20:
    case 0x2F: case 0x41: case 0x42: case 0x44: case 0x47: case 0x48:
    case 0x49: case 0x54: case 0x57: case 0x5E: case 0x71:
        return 6;
    case 0x32: return 20;
    case 0x38: return 32;
    case 0x3D: case 0x52: case 0x56: case 0x77: return 16;
    case 0x3E: return 22;
    default: return 0;
    }
}

uint16_t jg_record_size_raw(const uint8_t *buf, size_t len, size_t pos) {
    if (pos + 2 > len) return 0;
    uint16_t tag = rd16(buf, pos);
    switch (tag) {
    case 0x01: return pos + 6 > len ? 0 : (uint16_t)((buf[pos + 5] + 3) * 2);
    case 0x4C: return pos + 4 > len ? 0 : rd16(buf, pos + 2);
    case 0x4D: return pos + 6 > len ? 0 : rd16(buf, pos + 4);
    case 0x4E: return pos + 8 > len ? 0 : rd16(buf, pos + 6);
    case 0x4F: return pos + 6 > len ? 0 : rd16(buf, pos + 4);
    case 0x59: return pos + 4 > len ? 0 : rd16(buf, pos + 2);
    case 0x26: return pos + 4 > len ? 0 : rd16(buf, pos + 2);
    case 0x2B: return pos + 8 > len ? 0 : rd16(buf, pos + 6);
    default:   return fixed_size(tag);
    }
}

jg_status jg_record_size(const uint8_t *buf, size_t len, size_t pos,
                         uint16_t *tag, uint16_t *size, jg_error *e) {
    if (pos + 2 > len) {
        jg_error_set(e, "record_size: pos %zu out of bounds (len %zu)", pos, len);
        return JG_ERR;
    }
    uint16_t t = rd16(buf, pos);
    uint16_t sz = jg_record_size_raw(buf, len, pos);
    if (sz < 2 || pos + sz > len) {
        jg_error_set(e, "record_size: tag %#x unframeable at %zu", t, pos);
        return JG_ERR;
    }
    if (tag)  *tag = t;
    if (size) *size = sz;
    return JG_OK;
}

/* Fall-through step used when scanning a chain linearly: RecordSize, except
   the branching compounds step by their fall-through distance (0x26/0x2B: 10;
   0x4D/0x4F: u16 @ +4, which record_size already returns). */
static uint16_t chain_step(const uint8_t *buf, size_t len, size_t pos) {
    if (pos + 2 > len) return 0;
    uint16_t tag = rd16(buf, pos);
    if (tag == 0x26 || tag == 0x2B) return 10;
    return jg_record_size_raw(buf, len, pos);
}

/* True if `depth` consecutive records frame cleanly from pos (or the chain
   hits a terminator / end of stream). Port of plausible_record. */
static int plausible_record(const uint8_t *buf, size_t len, size_t pos) {
    for (int d = 0; d < 3; d++) {
        if (pos == len) return 1;
        if (pos + 2 > len) return 0;
        uint16_t tag = rd16(buf, pos);
        if (tag > 0x77) return 0;
        if (tag == 0x2C || tag == 0x00) return 1;
        uint16_t sz = chain_step(buf, len, pos);
        if (sz < 2 || pos + sz > len) return 0;
        pos += sz;
    }
    return 1;
}

typedef struct { size_t *v; size_t n, cap; } worklist;
static int wl_push(worklist *w, size_t x) {
    if (w->n == w->cap) {
        size_t nc = w->cap ? w->cap * 2 : 64;
        size_t *nv = realloc(w->v, nc * sizeof *nv);
        if (!nv) return 0;
        w->v = nv; w->cap = nc;
    }
    w->v[w->n++] = x;
    return 1;
}

jg_status jg_stream_walk(const uint8_t *buf, size_t len, size_t entry,
                         void (*emit)(void *ctx, const jg_walk_rec *r),
                         void *ctx, size_t *stops_out, jg_error *e) {
    size_t stops = 0;
    if (stops_out) *stops_out = 0;
    if (len < 2) return JG_OK;

    unsigned char *visited = calloc(len, 1);
    size_t (*dr)[2] = NULL;                 /* data regions [start,end) */
    size_t dr_n = 0, dr_cap = 0;
    worklist w = {0};
    if (!visited || !wl_push(&w, entry)) {
        free(visited); free(w.v);
        jg_error_set(e, "walk: out of memory");
        return JG_ERR;
    }

    jg_status rc = JG_OK;
    while (w.n) {
        size_t i = w.v[--w.n];
        if (i + 2 > len) continue;
        if (visited[i]) continue;

        int in_data = 0;
        for (size_t k = 0; k < dr_n; k++)
            if (dr[k][0] <= i && i < dr[k][1]) { in_data = 1; break; }
        if (in_data) continue;

        uint16_t tag = rd16(buf, i);
        jg_walk_rec r;
        memset(&r, 0, sizeof r);
        r.offset = (int32_t)i;
        r.tag = tag;
        size_t nxt = 0;
        int have_nxt = 1;

        if (tag == 0x25) {                        /* jmp */
            r.size = 4;
            r.succ[r.succ_count++] = (int32_t)i + (int16_t)rd16(buf, i + 2);
            have_nxt = 0;
        } else if (tag == 0x4D || tag == 0x4F) {  /* if */
            if (i + 6 > len) { stops++; continue; }
            int16_t skip = (int16_t)rd16(buf, i + 2);
            uint16_t size = rd16(buf, i + 4);
            r.size = size;
            r.succ[r.succ_count++] = (int32_t)i + skip;
            nxt = i + size;
        } else if (tag == 0x26) {                 /* if-compare */
            if (i + 10 > len) { stops++; continue; }
            int16_t skip = (int16_t)rd16(buf, i + 2);
            r.size = 10;
            r.succ[r.succ_count++] = (int32_t)i + skip;
            nxt = i + 10;
        } else if (tag == 0x2B) {                 /* switch */
            if (i + 10 > len) { stops++; continue; }
            uint16_t tbl = rd16(buf, i + 4);
            int16_t dflt = (int16_t)rd16(buf, i + 6);
            uint8_t cnt = buf[i + 8];
            if (i + tbl + (size_t)6 * cnt > len) { stops++; continue; }
            r.size = 10;
            nxt = i + 10;
            r.succ[r.succ_count++] = (int32_t)i + dflt;
            for (uint8_t k = 0; k < cnt; k++) {
                unsigned succ_n = r.succ_count; /* widen: uint8_t vs JG_MAX_SUCC (260)
                                                    trips -Wtype-limits on the bare field */
                if (succ_n >= JG_MAX_SUCC) {
                    jg_error_set(e, "walk: switch at %zu exceeds %d cases", i, JG_MAX_SUCC);
                    rc = JG_ERR; goto done;
                }
                r.succ[r.succ_count++] =
                    (int32_t)i + (int16_t)rd16(buf, i + tbl + 4 + (size_t)6 * k);
            }
            if (dr_n == dr_cap) {
                size_t nc = dr_cap ? dr_cap * 2 : 8;
                size_t (*nd)[2] = realloc(dr, nc * sizeof *nd);
                if (!nd) { jg_error_set(e, "walk: oom"); rc = JG_ERR; goto done; }
                dr = nd; dr_cap = nc;
            }
            dr[dr_n][0] = i + tbl;
            dr[dr_n][1] = i + tbl + (size_t)6 * cnt;
            dr_n++;
        } else if (tag == 0x2C || tag == 0x00) {  /* terminators */
            r.size = (tag == 0x00) ? 4 : 2;
            nxt = i + r.size;
            if (!(nxt + 2 <= len && plausible_record(buf, len, nxt))) have_nxt = 0;
        } else {                                  /* everything else */
            uint16_t sz = jg_record_size_raw(buf, len, i);
            if (sz < 2 || i + sz > len) { stops++; continue; }
            r.size = sz;
            nxt = i + sz;
        }

        visited[i] = 1;
        emit(ctx, &r);

        if (have_nxt && nxt + 2 <= len) {
            if (!wl_push(&w, nxt)) { jg_error_set(e, "walk: oom"); rc = JG_ERR; goto done; }
        }
        for (uint8_t k = 0; k < r.succ_count; k++) {
            int32_t t = r.succ[k];
            if (t >= 0 && (size_t)t + 2 <= len) {
                if (!wl_push(&w, (size_t)t)) { jg_error_set(e, "walk: oom"); rc = JG_ERR; goto done; }
            }
        }
    }

done:
    free(visited); free(w.v); free(dr);
    if (rc == JG_OK && stops_out) *stops_out = stops;
    return rc;
}
