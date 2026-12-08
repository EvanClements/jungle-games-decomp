#include "jungle/residency.h"

#include <string.h>

void jg_residency_init(jg_residency *r) {
    if (!r) return;
    memset(r, 0, sizeof *r);
}

void jg_residency_set_budget(jg_residency *r, uint64_t budget) {
    if (!r) return;
    r->budget = budget;
}

static jg_res_entry *find(jg_residency *r, uint16_t res) {
    for (size_t i = 0; i < r->count; i++)
        if (r->slot[i].res == res) return &r->slot[i];
    return NULL;
}

/* Recompute the high-water marks after a load. */
static void note_peak(jg_residency *r) {
    if (r->live_px > r->peak_px) r->peak_px = r->live_px;
    if (r->live_raw > r->peak_raw) r->peak_raw = r->live_raw;
}

bool jg_residency_acquire(jg_residency *r, uint16_t res, uint32_t raw,
                          uint32_t px, bool *loaded) {
    if (loaded) *loaded = false;
    if (!r) return true;

    jg_res_entry *e = find(r, res);
    if (e) {
        /* Already resident: another reference, no new bytes (1008:59d2's
           `slot->far != 0` path, and the +4 refcount bump in 5fdc). */
        if (e->refs != 0xFFFFu) e->refs++;
        r->hits++;
        return true;
    }
    if (r->budget && r->live_px + (uint64_t)px + r->live_raw + (uint64_t)raw > r->budget) {
        r->refused++;
        return false;
    }
    if (r->count >= JG_RESIDENCY_SLOTS) {
        r->refused++;
        return false;
    }
    e = &r->slot[r->count++];
    e->res = res;
    e->refs = 1;
    e->raw = raw;
    e->px = px;
    r->live_raw += raw;
    r->live_px += px;
    r->loads++;
    note_peak(r);
    if (loaded) *loaded = true;
    return true;
}

void jg_residency_release(jg_residency *r, uint16_t res) {
    if (!r) return;
    jg_res_entry *e = find(r, res);
    if (!e || e->refs == 0) return;
    if (--e->refs != 0) return;
    r->live_raw -= e->raw;
    r->live_px -= e->px;
    r->releases++;
    size_t at = (size_t)(e - r->slot);
    memmove(&r->slot[at], &r->slot[at + 1],
            (r->count - at - 1) * sizeof r->slot[0]);
    r->count--;
}

void jg_residency_note_eviction(jg_residency *r) {
    if (r) r->evictions++;
}

uint32_t jg_residency_refs(const jg_residency *r, uint16_t res) {
    if (!r) return 0;
    for (size_t i = 0; i < r->count; i++)
        if (r->slot[i].res == res) return r->slot[i].refs;
    return 0;
}

size_t jg_residency_live(const jg_residency *r) {
    return r ? r->count : 0;
}
