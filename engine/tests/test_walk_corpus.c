#include "jungle/container.h"
#include "jungle/stream.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One BIN's worth of expected lines is compared against the C walk's lines.
   Each line is exactly: "<res>\t<offset>\t<tag>\t<size>\t<succ0,succ1,...>"
   matching parse7l.py cmd_dis --trace. */

static const char *BINS[] = {
    "JUNGBUGD.BIN", "JUNGBURP.BIN", "JUNGCRED.BIN", "JUNGHIPP.BIN",
    "JUNGINT1.BIN", "JUNGINT2.BIN", "JUNGLE.BIN",   "JUNGMAIN.BIN",
    "JUNGOPTS.BIN", "JUNGPINB.BIN", "JUNGPRTY.BIN", "JUNGSCOR.BIN",
    "JUNGSHOT.BIN",
};

/* Collect walk records for one resource, then sort by offset (trace order). */
typedef struct { jg_walk_rec *recs; size_t n, cap; } veclist;
static void vcollect(void *ctx, const jg_walk_rec *r) {
    veclist *v = ctx;
    if (v->n == v->cap) {
        size_t nc = v->cap ? v->cap * 2 : 256;
        v->recs = realloc(v->recs, nc * sizeof *v->recs);
        v->cap = nc;
    }
    v->recs[v->n++] = *r;
}
static int by_offset(const void *a, const void *b) {
    int32_t x = ((const jg_walk_rec *)a)->offset, y = ((const jg_walk_rec *)b)->offset;
    return (x > y) - (x < y);
}

/* Format one record's canonical trace line into buf. */
static void fmt_line(char *buf, size_t cap, size_t res, const jg_walk_rec *r) {
    int off = snprintf(buf, cap, "%zu\t%d\t%u\t%u\t", res, r->offset, r->tag, r->size);
    for (uint16_t k = 0; k < r->succ_count && off < (int)cap; k++)
        off += snprintf(buf + off, cap - off, "%s%d", k ? "," : "", r->succ[k]);
}

/* Compare the C walk of one BIN against its golden trace. Returns 0 on match. */
static int check_bin(const char *dir, const char *name) {
    char path[1024], tpath[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    snprintf(tpath, sizeof tpath, "%s/traces/%s.trace", dir, name);

    jg_container c; jg_error e;
    if (jg_container_open(path, &c, &e) != JG_OK) {
        /* The caller only calls check_bin for BINs that passed the fopen probe,
           so absence is already handled; an open failure here is a real defect. */
        fprintf(stderr, "FAIL %s: open failed: %s\n", name, e.msg);
        return 1;
    }
    FILE *tf = fopen(tpath, "r");
    if (!tf) {
        fprintf(stderr, "FAIL: golden trace missing: %s (generate with parse7l.py dis --trace)\n", tpath);
        jg_container_close(&c);
        return 1;
    }

    int rc = 0;
    char expected[512], actual[512];
    for (size_t i = 0; i < c.index_count && rc == 0; i++) {
        if (c.index[i].type != 14) continue;
        jg_blob res;
        if (jg_container_resource(&c, i, &res, &e) != JG_OK) continue;

        veclist v = {0};
        size_t stops = 0;
        if (jg_stream_walk(res.data, res.size, 0, vcollect, &v, &stops, &e) != JG_OK) {
            fprintf(stderr, "FAIL %s res %zu: walk error: %s\n", name, i, e.msg);
            rc = 1; free(v.recs); break;
        }
        if (stops != 0) {
            fprintf(stderr, "FAIL %s res %zu: %zu walk stops\n", name, i, stops);
            rc = 1; free(v.recs); break;
        }
        qsort(v.recs, v.n, sizeof *v.recs, by_offset);

        for (size_t k = 0; k < v.n; k++) {
            if (!fgets(expected, sizeof expected, tf)) {
                fprintf(stderr, "FAIL %s: C produced more records than trace\n", name);
                rc = 1; break;
            }
            expected[strcspn(expected, "\r\n")] = 0;
            fmt_line(actual, sizeof actual, i, &v.recs[k]);
            if (strcmp(expected, actual) != 0) {
                fprintf(stderr, "FAIL %s res %zu:\n  trace: %s\n  walk:  %s\n",
                        name, i, expected, actual);
                rc = 1; break;
            }
        }
        free(v.recs);
    }
    if (rc == 0 && fgets(expected, sizeof expected, tf)) {
        expected[strcspn(expected, "\r\n")] = 0;
        if (expected[0]) {
            fprintf(stderr, "FAIL %s: trace has more records than C walk (next: %s)\n", name, expected);
            rc = 1;
        }
    }
    fclose(tf);
    jg_container_close(&c);
    return rc;
}

int main(void) {
    const char *dir = getenv("JUNGLE_DATA");
    if (!dir || !dir[0]) { fprintf(stderr, "JUNGLE_DATA unset; skipping\n"); return 77; }

    int fails = 0, checked = 0;
    for (size_t i = 0; i < sizeof BINS / sizeof BINS[0]; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, BINS[i]);
        FILE *probe = fopen(path, "rb");
        if (!probe) continue;             /* BIN not present: skip silently */
        fclose(probe);
        checked++;
        if (check_bin(dir, BINS[i])) fails++;
    }
    if (checked == 0) { fprintf(stderr, "no BINs found in %s; skipping\n", dir); return 77; }
    CHECK(fails == 0);
    printf("walk corpus: %d containers matched dis --trace\n", checked);
    return 0;
}
