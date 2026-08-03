# Script Interpreter v1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Port the original engine's script *record walker* and *RPN expression VM* into the C engine as two isolated, tested modules — a structural walk (no live execution) proven byte-for-byte against the Python `dis --trace` oracle, plus a standalone expression VM.

**Architecture:** Two new modules under `engine/src/script/`. `stream` reproduces the executor's per-tag size table and its branch-following CFG traversal (ports of `parse7l.py` `record_size` / `disassemble_stream`). `expr` is the 40-opcode RPN stack machine, kept pure via a callback environment and driven only by unit tests in v1 — the walk never calls it. A gated corpus test diffs the C walk against pre-generated golden traces.

**Tech Stack:** C11, CMake, ctest. Engine library stays SDL-free. No new third-party dependencies.

## Global Constraints

- C standard: **C11**, `CMAKE_C_EXTENSIONS OFF`. Warnings are errors: `-Wall -Wextra -Werror` (GCC/Clang), `/W4 /WX` (MSVC).
- Engine library `jungle` is **SDL-free**. These modules add no dependency.
- Error reporting uses the existing `jg_status` / `jg_error` / `jg_error_set` convention (`jungle/error.h`). Functions return `JG_OK`/`JG_ERR` and format a message into `jg_error *e` (safe when `e` is NULL).
- Tests use the `CHECK(cond)` macro from `tests/test_util.h` (prints `FAIL file:line` and `return 1`) and are registered with the `jg_add_test(name)` CMake helper.
- The corpus test is gated on the `JUNGLE_DATA` env var and returns **exit 77** (ctest SKIP) when unset — never commit or read the copyrighted `.BIN` files; they stay user-supplied. Register it with `set_tests_properties(<name> PROPERTIES SKIP_RETURN_CODE 77)`.
- All little-endian reads are explicit (`b[p] | b[p+1] << 8`) — do not cast through `uint16_t*` (alignment + endianness).
- Branch distances in the record stream are **signed int16**, relative to the record start. Read them signed.
- Never add shipped assets or verbatim decompiled code to the repo. This is a clean reimplementation from the documented format, not a paste of disassembly.

---

## File Structure

- `engine/include/jungle/stream.h` — record sizer + CFG walk public API. One responsibility: framing and traversing the tag stream.
- `engine/src/script/stream.c` — implementation.
- `engine/include/jungle/expr.h` — RPN VM public API + `jg_expr_env` callback interface.
- `engine/src/script/expr.c` — implementation.
- `engine/tests/test_stream.c` — synthetic unit tests (size table + walk on hand-built streams).
- `engine/tests/test_expr.c` — VM golden-value unit tests.
- `engine/tests/test_walk_corpus.c` — gated oracle test (C walk vs `dis --trace`).
- `engine/CMakeLists.txt` — add the two sources + three tests.

---

## Task 1: Record sizer (`jg_record_size`)

Ports `parse7l.py` `record_size`: total byte size of a record given its tag. This is the framing primitive the walk uses for non-control tags.

**Files:**
- Create: `engine/include/jungle/stream.h`
- Create: `engine/src/script/stream.c`
- Create: `engine/tests/test_stream.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `jungle/error.h` (`jg_status`, `jg_error`, `jg_error_set`).
- Produces:
  - `uint16_t jg_record_size_raw(const uint8_t *buf, size_t len, size_t pos);` — total record size, or `0` if the record at `pos` cannot be framed (unknown tag, size field past end).
  - `jg_status jg_record_size(const uint8_t *buf, size_t len, size_t pos, uint16_t *tag, uint16_t *size, jg_error *e);` — wrapper that sets `*tag`/`*size` and returns `JG_ERR` when the record cannot be framed.

- [ ] **Step 1: Write the failing test**

Create `engine/tests/test_stream.c`:

```c
#include "jungle/stream.h"
#include "test_util.h"
#include <stdio.h>
#include <string.h>

/* Build a record: tag (u16 LE) then payload bytes. */
static size_t put16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; return 2; }

static int test_record_size(void) {
    uint8_t b[64];
    uint16_t tag = 0, sz = 0;
    jg_error e;

    /* Fixed table: tag 0x05 -> 8 bytes. */
    memset(b, 0, sizeof b); put16(b, 0x05);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK);
    CHECK(tag == 0x05 && sz == 8);

    /* Fixed table: tag 0x2C (END) -> 2. */
    memset(b, 0, sizeof b); put16(b, 0x2C);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 2);

    /* Variable: tag 0x01 -> (b[5] + 3) * 2. b[5] = 4 -> 14. */
    memset(b, 0, sizeof b); put16(b, 0x01); b[5] = 4;
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 14);

    /* Variable: tag 0x4C -> u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x4C); put16(b + 2, 12);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 12);

    /* Variable: tag 0x4D -> u16 @ +4. */
    memset(b, 0, sizeof b); put16(b, 0x4D); put16(b + 4, 20);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 20);

    /* Variable: tag 0x4E -> u16 @ +6. */
    memset(b, 0, sizeof b); put16(b, 0x4E); put16(b + 6, 30);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 30);

    /* Variable: tag 0x59 -> u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x59); put16(b + 2, 10);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 10);

    /* Variable: tag 0x26 (if-compare) -> total u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x26); put16(b + 2, 10);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 10);

    /* Variable: tag 0x2B (switch) -> total u16 @ +6. */
    memset(b, 0, sizeof b); put16(b, 0x2B); put16(b + 6, 40);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 40);

    /* Unknown tag (not in the table) -> JG_ERR. */
    memset(b, 0, sizeof b); put16(b, 0x7000);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_ERR);

    /* Out of bounds (pos past end) -> JG_ERR. */
    CHECK(jg_record_size(b, 1, 0, &tag, &sz, &e) == JG_ERR);

    return 0;
}

int main(void) {
    if (test_record_size()) return 1;
    printf("stream: record_size ok\n");
    return 0;
}
```

- [ ] **Step 2: Add the header, source stub, and CMake wiring so it compiles and fails**

Create `engine/include/jungle/stream.h`:

```c
#ifndef JG_STREAM_H
#define JG_STREAM_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

/* Total byte size of the record at buf[pos], or 0 if it cannot be framed
   (unknown tag, or a size field that runs past `len`). Faithful port of
   parse7l.py record_size. */
uint16_t jg_record_size_raw(const uint8_t *buf, size_t len, size_t pos);

/* Framing wrapper. On success sets *tag and *size (either may be NULL) and
   returns JG_OK. Returns JG_ERR (and sets *e) if the record at pos is
   unframeable or out of bounds. */
jg_status jg_record_size(const uint8_t *buf, size_t len, size_t pos,
                         uint16_t *tag, uint16_t *size, jg_error *e);

#endif
```

Create `engine/src/script/stream.c`:

```c
#include "jungle/stream.h"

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
```

Modify `engine/CMakeLists.txt` — add to the `add_library(jungle STATIC ...)` list:

```cmake
  src/script/stream.c
```

and register the test after the existing `jg_add_test(...)` block:

```cmake
jg_add_test(test_stream)
```

- [ ] **Step 3: Run the test to verify it passes**

Run:
```bash
cmake -S engine -B engine/build && cmake --build engine/build && ctest --test-dir engine/build -R test_stream --output-on-failure
```
Expected: PASS, prints `stream: record_size ok`.

- [ ] **Step 4: Commit**

```bash
git add engine/include/jungle/stream.h engine/src/script/stream.c engine/tests/test_stream.c engine/CMakeLists.txt
git commit -m "feat(engine): record sizer (jg_record_size) for the script stream"
```

---

## Task 2: Branch-following CFG walk (`jg_stream_walk`)

Ports `parse7l.py` `disassemble_stream` (+ its `chain_step_size` / `plausible_record` helpers): traverse a type-14 resource from its entry point, following control flow, visiting each record once, emitting `{offset, tag, size, succ}`.

**Files:**
- Modify: `engine/include/jungle/stream.h`
- Modify: `engine/src/script/stream.c`
- Modify: `engine/tests/test_stream.c`

**Interfaces:**
- Consumes: `jg_record_size_raw` (Task 1).
- Produces:
  - `#define JG_MAX_SUCC 260`
  - `typedef struct { int32_t offset; uint16_t tag; uint16_t size; int32_t succ[JG_MAX_SUCC]; uint16_t succ_count; } jg_walk_rec;` (counter is `uint16_t`: a switch can have up to 256 successors, which overflows `uint8_t`)
  - `jg_status jg_stream_walk(const uint8_t *buf, size_t len, size_t entry, void (*emit)(void *ctx, const jg_walk_rec *r), void *ctx, size_t *stops_out, jg_error *e);` — calls `emit` once per reachable record; sets `*stops_out` to the count of records that could not be framed (walk stops). Returns `JG_ERR` only on allocation failure or a switch with more than `JG_MAX_SUCC` cases.

- [ ] **Step 1: Write the failing test**

Append to `engine/tests/test_stream.c` (add a collector and a walk test, and call it from `main`):

```c
#include <stdlib.h>

/* --- walk collector --- */
typedef struct { jg_walk_rec recs[64]; size_t n; } collector;
static void collect(void *ctx, const jg_walk_rec *r) {
    collector *c = ctx;
    if (c->n < 64) c->recs[c->n++] = *r;
}
static const jg_walk_rec *find_at(collector *c, int32_t off) {
    for (size_t i = 0; i < c->n; i++) if (c->recs[i].offset == off) return &c->recs[i];
    return NULL;
}

static int test_walk(void) {
    /* Layout (offsets):
       0x00: 0x25 jmp  +8   -> targets 0x08, no fall-through
       0x04: 0x05 sprite (8 bytes)   [UNREACHABLE - jmp skips it]
       0x08: 0x4D if  skip=+12 size=6  -> succ 0x14 (false), fall-through 0x0E
       0x0E: 0x05 sprite (8 bytes)   [true arm, offset 0x0E, ends at 0x16]
       0x14: 0x2C END (2)            [false arm target]  */
    uint8_t b[64];
    memset(b, 0, sizeof b);
    put16(b + 0x00, 0x25); put16(b + 0x02, 8);          /* jmp +8 -> 0x08 */
    put16(b + 0x04, 0x05);                               /* unreachable sprite */
    put16(b + 0x08, 0x4D); put16(b + 0x0A, 12); put16(b + 0x0C, 6); /* if skip+12,size6 */
    put16(b + 0x0E, 0x05);                               /* true-arm sprite (8) */
    put16(b + 0x14, 0x2C);                               /* END */

    collector c = {0};
    size_t stops = 99;
    jg_error e;
    CHECK(jg_stream_walk(b, sizeof b, 0, collect, &c, &stops, &e) == JG_OK);
    CHECK(stops == 0);

    const jg_walk_rec *r;
    r = find_at(&c, 0x00); CHECK(r && r->tag == 0x25 && r->size == 4);
    CHECK(r->succ_count == 1 && r->succ[0] == 0x08);     /* jmp target */

    r = find_at(&c, 0x08); CHECK(r && r->tag == 0x4D && r->size == 6);
    CHECK(r->succ_count == 1 && r->succ[0] == 0x14);     /* if false arm */

    CHECK(find_at(&c, 0x0E) != NULL);                    /* true arm reached */
    CHECK(find_at(&c, 0x14) != NULL);                    /* END reached */
    CHECK(find_at(&c, 0x04) == NULL);                    /* jmp skipped it */
    return 0;
}
```

And extend `main`:

```c
int main(void) {
    if (test_record_size()) return 1;
    if (test_walk()) return 1;
    printf("stream: record_size + walk ok\n");
    return 0;
}
```

- [ ] **Step 2: Run to verify it fails (link error, `jg_stream_walk` undefined)**

Run:
```bash
cmake --build engine/build 2>&1 | grep -i "jg_stream_walk\|undefined\|error" | head
```
Expected: undefined reference to `jg_stream_walk`.

- [ ] **Step 3: Add the walk API to the header**

Append to `engine/include/jungle/stream.h` before `#endif`:

```c
#define JG_MAX_SUCC 260

typedef struct {
    int32_t  offset;   /* record start within the resource */
    uint16_t tag;
    uint16_t size;     /* size as the walk records it (== --trace) */
    int32_t  succ[JG_MAX_SUCC];  /* branch targets, in engine order */
    uint16_t succ_count;   /* up to 256 (255 switch cases + default) — must not be uint8_t */
} jg_walk_rec;

/* Branch-following disassembly from `entry`. Calls emit(ctx, &rec) once per
   reachable record, in worklist order. Sets *stops_out (may be NULL) to the
   number of records that could not be framed. Returns JG_ERR only on OOM or a
   switch exceeding JG_MAX_SUCC cases. Port of parse7l.py disassemble_stream. */
jg_status jg_stream_walk(const uint8_t *buf, size_t len, size_t entry,
                         void (*emit)(void *ctx, const jg_walk_rec *r),
                         void *ctx, size_t *stops_out, jg_error *e);
```

- [ ] **Step 4: Implement the walk**

Append to `engine/src/script/stream.c` (add `#include <stdlib.h>` and `#include <string.h>` at the top):

```c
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
                if (r.succ_count >= JG_MAX_SUCC) {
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
        for (uint16_t k = 0; k < r.succ_count; k++) {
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
```

- [ ] **Step 5: Run the test to verify it passes**

Run:
```bash
cmake --build engine/build && ctest --test-dir engine/build -R test_stream --output-on-failure
```
Expected: PASS, prints `stream: record_size + walk ok`.

- [ ] **Step 6: Commit**

```bash
git add engine/include/jungle/stream.h engine/src/script/stream.c engine/tests/test_stream.c
git commit -m "feat(engine): branch-following CFG walk (jg_stream_walk)"
```

---

## Task 3: Corpus oracle test (`test_walk_corpus`)

Diff the C walk against the `dis --trace` golden traces across the whole corpus. This is the equivalence proof that makes v1 worth building.

**Files:**
- Create: `engine/tests/test_walk_corpus.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `jg_stream_walk`, `jg_walk_rec` (Task 2); `jg_container_open`, `jg_container_resource`, `jg_container_close`, `jg_container` (existing `jungle/container.h`).
- Produces: an executable test only (no new library API).

**Setup note (documented one-time step, not a build dependency):** the tester generates golden traces once from an original game copy:
```bash
mkdir -p "$JUNGLE_DATA/traces"
for f in "$JUNGLE_DATA"/*.BIN; do
  python3 tools/parse7l.py dis "$f" --trace > "$JUNGLE_DATA/traces/$(basename "$f").trace"
done
```
The test SKIPs (exit 77) when `JUNGLE_DATA` is unset, and fails with a clear message when the env is set but a `.trace` file is missing.

- [ ] **Step 1: Write the test**

Create `engine/tests/test_walk_corpus.c`:

```c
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
```

- [ ] **Step 2: Register the test (gated)**

Modify `engine/CMakeLists.txt`: add after the other `jg_add_test(...)` lines:

```cmake
jg_add_test(test_walk_corpus)
set_tests_properties(test_walk_corpus PROPERTIES SKIP_RETURN_CODE 77)
```

- [ ] **Step 3: Verify it SKIPs cleanly with no data**

Run (with `JUNGLE_DATA` unset):
```bash
cmake --build engine/build && ctest --test-dir engine/build -R test_walk_corpus --output-on-failure
```
Expected: ctest reports the test as **Skipped** (exit 77).

- [ ] **Step 4: Verify it PASSES against real data (local only)**

Run (requires an original copy + generated traces per the setup note):
```bash
export JUNGLE_DATA=/path/to/JUNGLE
mkdir -p "$JUNGLE_DATA/traces"
for f in "$JUNGLE_DATA"/*.BIN; do
  python3 tools/parse7l.py dis "$f" --trace > "$JUNGLE_DATA/traces/$(basename "$f").trace"
done
ctest --test-dir engine/build -R test_walk_corpus --output-on-failure
```
Expected: PASS, prints `walk corpus: 13 containers matched dis --trace`.

> If this fails, the mismatch line (`trace:` vs `walk:`) pinpoints the first divergent record — a size-table or branch-following bug in Task 1/2, not in this test.

- [ ] **Step 5: Commit**

```bash
git add engine/tests/test_walk_corpus.c engine/CMakeLists.txt
git commit -m "test(engine): corpus oracle - C walk vs dis --trace"
```

---

## Task 4: RPN VM core (arithmetic / comparison / logic)

The expression stack machine and its non-lvalue opcodes. Values are 16-bit signed (the engine's word), computed in `int32_t` and truncated to `int16_t` after each op to match 16-bit wraparound.

**Files:**
- Create: `engine/include/jungle/expr.h`
- Create: `engine/src/script/expr.c`
- Create: `engine/tests/test_expr.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `jungle/error.h`.
- Produces:
  - `typedef struct jg_expr_env { int32_t (*var_read)(void *ctx, uint16_t uid); void (*var_write)(void *ctx, uint16_t uid, int32_t val); int32_t (*call_builtin)(void *ctx, uint16_t fn_id, const int32_t *args, uint16_t argc); void *ctx; } jg_expr_env;`
  - `jg_status jg_expr_eval(const uint8_t *buf, size_t len, const jg_expr_env *env, int32_t *out, jg_error *e);` — evaluates one expression, result (value at the terminating `end`) in `*out`.

Opcode byte values (authoritative, from `decode_expr`): `end=0x00`, `push.imm=0x01` (u16), `push.var=0x02` (u16 uid), `arr.read=0x03`, `push.addr=0x04` (u16 uid), `deref=0x05`, `idx.addr=0x06`, `store=0x08`, `nop=0x07/0x09/0x0A/0x0B`, `call.builtin=0x0C` (u16 unused,u16 argc), `call.extern=0x0D` (u16 frame,u16 argc), `neg=0x0E`, `not=0x0F`, `bnot=0x10`, `add=0x11`, `sub=0x12`, `mul=0x13`, `div=0x14`, `mod=0x15`, `eq=0x16`, `le=0x17`, `lt=0x18`, `ge=0x19`, `gt=0x1A`, `ne=0x1B`, `land=0x1C`, `lor=0x1D`, `band=0x1E`, `bor=0x1F`, `xor=0x20`, `preinc=0x21`, `postinc=0x22`, `predec=0x23`, `postdec=0x24`, `sc.or=0x25` (u16 skip), `sc.and=0x26` (u16 skip), `dup.deref=0x27`.

- [ ] **Step 1: Write the failing test**

Create `engine/tests/test_expr.c`:

```c
#include "jungle/expr.h"
#include "test_util.h"
#include <stdio.h>
#include <string.h>

/* Assemble helpers: append opcodes/operands to a buffer. */
typedef struct { uint8_t b[256]; size_t n; } asm_t;
static void op(asm_t *a, uint8_t o) { a->b[a->n++] = o; }
static void imm(asm_t *a, uint16_t v) { a->b[a->n++] = 0x01; a->b[a->n++] = v & 0xFF; a->b[a->n++] = v >> 8; }

static int eval_ok(asm_t *a, int32_t want) {
    jg_error e;
    int32_t out = 0x7FFFFFFF;
    if (jg_expr_eval(a->b, a->n, NULL, &out, &e) != JG_OK) {
        fprintf(stderr, "eval failed: %s\n", e.msg);
        return 0;
    }
    if (out != want) { fprintf(stderr, "got %d want %d\n", out, want); return 0; }
    return 1;
}

static int test_arith(void) {
    asm_t a;
    /* 2 3 + -> 5 */
    memset(&a, 0, sizeof a); imm(&a, 2); imm(&a, 3); op(&a, 0x11); op(&a, 0x00);
    CHECK(eval_ok(&a, 5));
    /* 10 3 - -> 7 */
    memset(&a, 0, sizeof a); imm(&a, 10); imm(&a, 3); op(&a, 0x12); op(&a, 0x00);
    CHECK(eval_ok(&a, 7));
    /* 6 7 * -> 42 */
    memset(&a, 0, sizeof a); imm(&a, 6); imm(&a, 7); op(&a, 0x13); op(&a, 0x00);
    CHECK(eval_ok(&a, 42));
    /* 20 6 / -> 3 (integer) */
    memset(&a, 0, sizeof a); imm(&a, 20); imm(&a, 6); op(&a, 0x14); op(&a, 0x00);
    CHECK(eval_ok(&a, 3));
    /* 20 6 % -> 2 */
    memset(&a, 0, sizeof a); imm(&a, 20); imm(&a, 6); op(&a, 0x15); op(&a, 0x00);
    CHECK(eval_ok(&a, 2));
    /* 5 3 <= -> 0 ; 3 5 <= -> 1 */
    memset(&a, 0, sizeof a); imm(&a, 5); imm(&a, 3); op(&a, 0x17); op(&a, 0x00);
    CHECK(eval_ok(&a, 0));
    memset(&a, 0, sizeof a); imm(&a, 3); imm(&a, 5); op(&a, 0x17); op(&a, 0x00);
    CHECK(eval_ok(&a, 1));
    /* neg: 5 neg -> -5 */
    memset(&a, 0, sizeof a); imm(&a, 5); op(&a, 0x0E); op(&a, 0x00);
    CHECK(eval_ok(&a, -5));
    /* 16-bit wrap: 20000 20000 + -> -25536 (0x9C40 as int16) */
    memset(&a, 0, sizeof a); imm(&a, 20000); imm(&a, 20000); op(&a, 0x11); op(&a, 0x00);
    CHECK(eval_ok(&a, -25536));
    return 0;
}

static int test_errors(void) {
    asm_t a; jg_error e; int32_t out;
    /* div by zero */
    memset(&a, 0, sizeof a); imm(&a, 1); imm(&a, 0); op(&a, 0x14); op(&a, 0x00);
    CHECK(jg_expr_eval(a.b, a.n, NULL, &out, &e) == JG_ERR);
    /* underflow: `+` with empty stack */
    memset(&a, 0, sizeof a); op(&a, 0x11); op(&a, 0x00);
    CHECK(jg_expr_eval(a.b, a.n, NULL, &out, &e) == JG_ERR);
    return 0;
}

int main(void) {
    if (test_arith()) return 1;
    if (test_errors()) return 1;
    printf("expr: arith + errors ok\n");
    return 0;
}
```

- [ ] **Step 2: Add the header + a stub source so it compiles and fails**

Create `engine/include/jungle/expr.h`:

```c
#ifndef JG_EXPR_H
#define JG_EXPR_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

typedef struct jg_expr_env {
    int32_t (*var_read)(void *ctx, uint16_t uid);
    void    (*var_write)(void *ctx, uint16_t uid, int32_t val);
    int32_t (*call_builtin)(void *ctx, uint16_t fn_id,
                            const int32_t *args, uint16_t argc);
    void *ctx;
} jg_expr_env;

/* Evaluate one RPN expression. env may be NULL for expressions that touch no
   variables or builtins. Result (value on top at the terminating `end`) in
   *out. Returns JG_ERR on stack over/underflow, div-by-0, or malformed input. */
jg_status jg_expr_eval(const uint8_t *buf, size_t len,
                       const jg_expr_env *env, int32_t *out, jg_error *e);

#endif
```

Create `engine/src/script/expr.c`:

```c
#include "jungle/expr.h"

jg_status jg_expr_eval(const uint8_t *buf, size_t len,
                       const jg_expr_env *env, int32_t *out, jg_error *e) {
    (void)buf; (void)len; (void)env; (void)out;
    jg_error_set(e, "expr: not implemented");
    return JG_ERR;
}
```

Modify `engine/CMakeLists.txt`: add `src/script/expr.c` to the library sources and `jg_add_test(test_expr)`.

- [ ] **Step 3: Run to verify it fails**

Run:
```bash
cmake -S engine -B engine/build && cmake --build engine/build && ctest --test-dir engine/build -R test_expr --output-on-failure
```
Expected: FAIL (`expr: not implemented`).

- [ ] **Step 4: Implement the core VM**

Replace `engine/src/script/expr.c` with:

```c
#include "jungle/expr.h"

#define STK 64

typedef struct {
    int32_t s[STK];
    int sp;
    jg_error *e;
    int err;
} vm;

static int push(vm *m, int32_t v) {
    if (m->sp >= STK) { jg_error_set(m->e, "expr: stack overflow"); m->err = 1; return 0; }
    m->s[m->sp++] = v; return 1;
}
static int pop(vm *m, int32_t *v) {
    if (m->sp <= 0) { jg_error_set(m->e, "expr: stack underflow"); m->err = 1; return 0; }
    *v = m->s[--m->sp]; return 1;
}
static int16_t w16(int32_t v) { return (int16_t)v; }   /* engine word truncation */

static uint16_t rd16(const uint8_t *b, size_t p) {
    return (uint16_t)(b[p] | (uint16_t)(b[p + 1] << 8));
}

jg_status jg_expr_eval(const uint8_t *buf, size_t len,
                       const jg_expr_env *env, int32_t *out, jg_error *e) {
    vm m = { .sp = 0, .e = e, .err = 0 };
    size_t i = 0;
    int32_t a, b;
    (void)env;   /* used in Task 5 opcodes */

    while (i < len) {
        uint8_t opc = buf[i++];
        switch (opc) {
        case 0x00:                                  /* end */
            if (m.sp < 1) { jg_error_set(e, "expr: end with empty stack"); return JG_ERR; }
            *out = m.s[m.sp - 1];
            return JG_OK;
        case 0x01:                                  /* push.imm u16 (sign-extended) */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated imm"); return JG_ERR; }
            if (!push(&m, (int16_t)rd16(buf, i))) return JG_ERR;
            i += 2; break;
        case 0x07: case 0x09: case 0x0A: case 0x0B: /* nop */
            break;
        case 0x0E:                                  /* neg */
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, w16(-a))) return JG_ERR; break;
        case 0x0F:                                  /* logical not */
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, a == 0)) return JG_ERR; break;
        case 0x10:                                  /* bitwise not */
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, w16(~a))) return JG_ERR; break;
        case 0x11: case 0x12: case 0x13: case 0x14: case 0x15:   /* + - * / % */
        case 0x16: case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: /* == <= < >= > != */
        case 0x1C: case 0x1D: case 0x1E: case 0x1F: case 0x20: { /* && || & | ^ */
            if (!pop(&m, &b) || !pop(&m, &a)) return JG_ERR;
            int32_t r;
            switch (opc) {
            case 0x11: r = w16(a + b); break;
            case 0x12: r = w16(a - b); break;
            case 0x13: r = w16(a * b); break;
            case 0x14: if (b == 0) { jg_error_set(e, "expr: div by zero"); return JG_ERR; }
                       r = w16(a / b); break;
            case 0x15: if (b == 0) { jg_error_set(e, "expr: mod by zero"); return JG_ERR; }
                       r = w16(a % b); break;
            case 0x16: r = (a == b); break;
            case 0x17: r = (a <= b); break;
            case 0x18: r = (a <  b); break;
            case 0x19: r = (a >= b); break;
            case 0x1A: r = (a >  b); break;
            case 0x1B: r = (a != b); break;
            case 0x1C: r = (a && b); break;
            case 0x1D: r = (a || b); break;
            case 0x1E: r = w16(a & b); break;
            case 0x1F: r = w16(a | b); break;
            default:   r = w16(a ^ b); break;       /* 0x20 */
            }
            if (!push(&m, r)) return JG_ERR;
            break;
        }
        default:
            jg_error_set(e, "expr: opcode %#x not handled (v1 core)", opc);
            return JG_ERR;
        }
        if (m.err) return JG_ERR;
    }
    jg_error_set(e, "expr: ran off the end without `end`");
    return JG_ERR;
}
```

- [ ] **Step 5: Run to verify it passes**

Run:
```bash
cmake --build engine/build && ctest --test-dir engine/build -R test_expr --output-on-failure
```
Expected: PASS, prints `expr: arith + errors ok`.

- [ ] **Step 6: Commit**

```bash
git add engine/include/jungle/expr.h engine/src/script/expr.c engine/tests/test_expr.c engine/CMakeLists.txt
git commit -m "feat(engine): RPN VM core (arithmetic/comparison/logic opcodes)"
```

---

## Task 5: RPN VM lvalue / control / calls

The remaining opcodes: variable access, store, arrays, inc/dec, short-circuits, and the two call forms. Completes all 40 opcodes.

**Files:**
- Modify: `engine/src/script/expr.c`
- Modify: `engine/tests/test_expr.c`

**Interfaces:**
- Consumes: `jg_expr_env` (Task 4), the VM core (Task 4).
- Produces: no new public API — extends `jg_expr_eval` to cover all opcodes.

**Address model:** an lvalue on the stack is the variable's **uid** (an abstract slot token). `push.addr uid` pushes `uid`; `deref` pops a uid and pushes `env->var_read(uid)`; `store` pops value then uid and does `env->var_write(uid, value)`, pushing value; `idx.addr` pops idx then base-uid and pushes `base + idx`; `arr.read` pops idx then base-uid and pushes `env->var_read(base + idx)`. Inc/dec operate on a uid on top. `env` must be non-NULL for these; a NULL env with a var opcode is `JG_ERR`.

**Short-circuit semantics (from findings):** `sc.or skip`: pop v; if `v != 0` push 1 and advance ip by `skip` (past the right operand); else fall through (right operand is evaluated next). `sc.and skip`: pop v; if `v == 0` push 0 and advance by `skip`; else fall through. `skip` is measured from the byte immediately after the 3-byte instruction.

**call.builtin (0x0C):** operands `u16 unused, u16 argc`. Stack (top → down): `argN … arg1, fn_id`. Pop `argc` args (into `args[argc-1..0]`), pop `fn_id`, push `env->call_builtin(fn_id, args, argc)`.

**call.extern (0x0D):** operands `u16 frame, u16 argc`. **v1 stub:** pop `argc` args, pop the fn handle, push `0`. (Real frame/locals handling is v2.)

- [ ] **Step 1: Write the failing tests**

Append to `engine/tests/test_expr.c` (before `main`, and call them from `main`):

```c
/* --- fake env: 16 variables in a flat array --- */
static int32_t g_vars[64];
static int32_t v_read(void *ctx, uint16_t uid) { (void)ctx; return g_vars[uid & 63]; }
static void    v_write(void *ctx, uint16_t uid, int32_t val) { (void)ctx; g_vars[uid & 63] = val; }
static int32_t v_builtin(void *ctx, uint16_t fn, const int32_t *args, uint16_t argc) {
    (void)ctx;
    if (fn == 0x2E) {           /* fake "sum" builtin */
        int32_t s = 0; for (uint16_t k = 0; k < argc; k++) s += args[k]; return s;
    }
    return -1;
}
static jg_expr_env FAKE = { v_read, v_write, v_builtin, NULL };

static void addr(asm_t *a, uint16_t uid) { a->b[a->n++] = 0x04; a->b[a->n++] = uid & 0xFF; a->b[a->n++] = uid >> 8; }
static void var(asm_t *a, uint16_t uid)  { a->b[a->n++] = 0x02; a->b[a->n++] = uid & 0xFF; a->b[a->n++] = uid >> 8; }

static int eval_env(asm_t *a, int32_t want) {
    jg_error e; int32_t out = 0x7FFFFFFF;
    if (jg_expr_eval(a->b, a->n, &FAKE, &out, &e) != JG_OK) { fprintf(stderr, "eval failed: %s\n", e.msg); return 0; }
    if (out != want) { fprintf(stderr, "got %d want %d\n", out, want); return 0; }
    return 1;
}

static int test_lvalue(void) {
    asm_t a;
    memset(g_vars, 0, sizeof g_vars);
    /* &v0001 42 = ;  then push v0001 -> 42 */
    memset(&a, 0, sizeof a); addr(&a, 1); imm(&a, 42); op(&a, 0x08); op(&a, 0x00);
    CHECK(eval_env(&a, 42));
    CHECK(g_vars[1] == 42);
    /* push.var reads it back: v0001 -> 42 */
    memset(&a, 0, sizeof a); var(&a, 1); op(&a, 0x00);
    CHECK(eval_env(&a, 42));
    /* deref via push.addr + deref: &v0001 * -> 42 */
    memset(&a, 0, sizeof a); addr(&a, 1); op(&a, 0x05); op(&a, 0x00);
    CHECK(eval_env(&a, 42));
    /* preinc: &v0001 ++pre -> 43, var now 43 */
    memset(&a, 0, sizeof a); addr(&a, 1); op(&a, 0x21); op(&a, 0x00);
    CHECK(eval_env(&a, 43)); CHECK(g_vars[1] == 43);
    return 0;
}

static int test_shortcircuit(void) {
    asm_t a;
    /* 1 sc.or(skip past "0") 0  -> should short-circuit to 1.
       layout: imm(1) [0x25 skip] imm(0) end
       skip must jump over the 3-byte imm(0). */
    memset(&a, 0, sizeof a);
    imm(&a, 1);
    a.b[a.n++] = 0x25; a.b[a.n++] = 3; a.b[a.n++] = 0;   /* sc.or skip=3 */
    imm(&a, 0);                                          /* right operand (3 bytes) */
    op(&a, 0x00);
    CHECK(eval_ok(&a, 1));

    /* 0 sc.or(3) 7  -> falls through, result 7 */
    memset(&a, 0, sizeof a);
    imm(&a, 0);
    a.b[a.n++] = 0x25; a.b[a.n++] = 3; a.b[a.n++] = 0;
    imm(&a, 7);
    op(&a, 0x00);
    CHECK(eval_ok(&a, 7));

    /* 0 sc.and(3) 9 -> short-circuit to 0 */
    memset(&a, 0, sizeof a);
    imm(&a, 0);
    a.b[a.n++] = 0x26; a.b[a.n++] = 3; a.b[a.n++] = 0;
    imm(&a, 9);
    op(&a, 0x00);
    CHECK(eval_ok(&a, 0));
    return 0;
}

static int test_builtin(void) {
    asm_t a;
    /* call fake sum builtin (fn 0x2E) with args 4,5,6 -> 15.
       stack layout: push fn_id (0x2E), push 4,5,6, then call.builtin argc=3 */
    memset(&a, 0, sizeof a);
    imm(&a, 0x2E);                 /* fn id (below args) */
    imm(&a, 4); imm(&a, 5); imm(&a, 6);
    a.b[a.n++] = 0x0C;             /* call.builtin */
    a.b[a.n++] = 0; a.b[a.n++] = 0;      /* unused u16 */
    a.b[a.n++] = 3; a.b[a.n++] = 0;      /* argc = 3 */
    op(&a, 0x00);
    CHECK(eval_env(&a, 15));
    return 0;
}
```

Extend `main`:

```c
int main(void) {
    if (test_arith()) return 1;
    if (test_errors()) return 1;
    if (test_lvalue()) return 1;
    if (test_shortcircuit()) return 1;
    if (test_builtin()) return 1;
    printf("expr: all opcodes ok\n");
    return 0;
}
```

- [ ] **Step 2: Run to verify the new tests fail**

Run:
```bash
cmake --build engine/build && ctest --test-dir engine/build -R test_expr --output-on-failure
```
Expected: FAIL (`opcode 0x4 not handled`, etc.).

- [ ] **Step 3: Implement the remaining opcodes**

In `engine/src/script/expr.c`, add these `case` branches to the `switch (opc)` in `jg_expr_eval`, before the `default:` (and add a small helper to require a non-NULL env). Insert near the top of the function body a helper macro:

```c
        /* --- inside the switch, new cases --- */
        case 0x02:                                  /* push.var u16 uid */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated push.var"); return JG_ERR; }
            if (!env || !env->var_read) { jg_error_set(e, "expr: push.var without env"); return JG_ERR; }
            if (!push(&m, env->var_read(env->ctx, rd16(buf, i)))) return JG_ERR;
            i += 2; break;
        case 0x04:                                  /* push.addr u16 uid (pushes the uid token) */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated push.addr"); return JG_ERR; }
            if (!push(&m, (int32_t)rd16(buf, i))) return JG_ERR;
            i += 2; break;
        case 0x05:                                  /* deref: TOS uid -> value */
            if (!env || !env->var_read) { jg_error_set(e, "expr: deref without env"); return JG_ERR; }
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, env->var_read(env->ctx, (uint16_t)a))) return JG_ERR;
            break;
        case 0x27:                                  /* dup.deref: push *TOS without popping */
            if (!env || !env->var_read) { jg_error_set(e, "expr: dup.deref without env"); return JG_ERR; }
            if (m.sp < 1) { jg_error_set(e, "expr: dup.deref underflow"); return JG_ERR; }
            if (!push(&m, env->var_read(env->ctx, (uint16_t)m.s[m.sp - 1]))) return JG_ERR;
            break;
        case 0x06:                                  /* idx.addr: pop idx, TOS = base + idx */
            if (!pop(&m, &b)) return JG_ERR;         /* idx */
            if (!pop(&m, &a)) return JG_ERR;         /* base uid */
            if (!push(&m, a + b)) return JG_ERR;
            break;
        case 0x03:                                  /* arr.read: pop idx, pop base, push *(base+idx) */
            if (!env || !env->var_read) { jg_error_set(e, "expr: arr.read without env"); return JG_ERR; }
            if (!pop(&m, &b)) return JG_ERR;
            if (!pop(&m, &a)) return JG_ERR;
            if (!push(&m, env->var_read(env->ctx, (uint16_t)(a + b)))) return JG_ERR;
            break;
        case 0x08:                                  /* store: pop value, pop uid, write, push value */
            if (!env || !env->var_write) { jg_error_set(e, "expr: store without env"); return JG_ERR; }
            if (!pop(&m, &b)) return JG_ERR;         /* value */
            if (!pop(&m, &a)) return JG_ERR;         /* uid */
            env->var_write(env->ctx, (uint16_t)a, w16(b));
            if (!push(&m, w16(b))) return JG_ERR;
            break;
        case 0x21: case 0x22: case 0x23: case 0x24: { /* pre/post inc/dec on a uid on TOS */
            if (!env || !env->var_read || !env->var_write) { jg_error_set(e, "expr: inc/dec without env"); return JG_ERR; }
            if (!pop(&m, &a)) return JG_ERR;          /* uid */
            int32_t old = env->var_read(env->ctx, (uint16_t)a);
            int32_t nw  = (opc == 0x21 || opc == 0x22) ? w16(old + 1) : w16(old - 1);
            env->var_write(env->ctx, (uint16_t)a, nw);
            if (!push(&m, (opc == 0x21 || opc == 0x23) ? nw : old)) return JG_ERR; /* pre pushes new, post pushes old */
            break;
        }
        case 0x25:                                  /* sc.or skip */
        case 0x26: {                                /* sc.and skip */
            if (i + 2 > len) { jg_error_set(e, "expr: truncated short-circuit"); return JG_ERR; }
            uint16_t skip = rd16(buf, i);
            i += 2;
            if (!pop(&m, &a)) return JG_ERR;
            int shorts = (opc == 0x25) ? (a != 0) : (a == 0);
            if (shorts) {
                if (!push(&m, opc == 0x25 ? 1 : 0)) return JG_ERR;
                i += skip;
            }
            break;
        }
        case 0x0C: {                                /* call.builtin: u16 unused, u16 argc */
            if (i + 4 > len) { jg_error_set(e, "expr: truncated call.builtin"); return JG_ERR; }
            uint16_t argc = rd16(buf, i + 2);
            i += 4;
            if (!env || !env->call_builtin) { jg_error_set(e, "expr: call.builtin without env"); return JG_ERR; }
            if (argc > 16) { jg_error_set(e, "expr: builtin argc %u too large", argc); return JG_ERR; }
            int32_t args[16];
            for (int k = argc - 1; k >= 0; k--) if (!pop(&m, &args[k])) return JG_ERR;
            int32_t fn;
            if (!pop(&m, &fn)) return JG_ERR;
            if (!push(&m, env->call_builtin(env->ctx, (uint16_t)fn, args, argc))) return JG_ERR;
            break;
        }
        case 0x0D: {                                /* call.extern (v1 stub): pop args + handle, push 0 */
            if (i + 4 > len) { jg_error_set(e, "expr: truncated call.extern"); return JG_ERR; }
            uint16_t argc = rd16(buf, i + 2);
            i += 4;
            if (argc > 16) { jg_error_set(e, "expr: extern argc %u too large", argc); return JG_ERR; }
            int32_t tmp;
            for (uint16_t k = 0; k < argc; k++) if (!pop(&m, &tmp)) return JG_ERR;
            if (!pop(&m, &tmp)) return JG_ERR;       /* fn handle */
            if (!push(&m, 0)) return JG_ERR;
            break;
        }
```

- [ ] **Step 4: Run to verify all tests pass**

Run:
```bash
cmake --build engine/build && ctest --test-dir engine/build -R test_expr --output-on-failure
```
Expected: PASS, prints `expr: all opcodes ok`.

- [ ] **Step 5: Commit**

```bash
git add engine/src/script/expr.c engine/tests/test_expr.c
git commit -m "feat(engine): RPN VM lvalue/control/call opcodes (all 40 complete)"
```

---

## Task 6: Full green sweep + docs

Confirm the whole suite passes and record the landing in the living docs.

**Files:**
- Modify: `PROJECT.md`
- Modify: `/home/evanc/.claude/projects/-home-evanc-Documents-Projects-jungle-games-decomp/memory/7l-container-format.md` (optional memory note; skip if not applicable)

**Interfaces:** none (docs + verification only).

- [ ] **Step 1: Run the whole suite**

Run:
```bash
cmake -S engine -B engine/build && cmake --build engine/build && ctest --test-dir engine/build --output-on-failure
```
Expected: all tests pass; `test_walk_corpus` is Skipped (77) unless `JUNGLE_DATA` is set.

- [ ] **Step 2: Run under sanitizers (the key safety net for untrusted-byte walking)**

Run:
```bash
cmake -S engine -B engine/build-asan -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all"
cmake --build engine/build-asan && ctest --test-dir engine/build-asan --output-on-failure
```
Expected: clean (no ASan/UBSan reports). If you have `JUNGLE_DATA` + traces, run the corpus test under this build too — that exercises the walk over real bytes.

- [ ] **Step 3: Update PROJECT.md**

In the `### Phase 3 — Rewrite scaffold` section, update the interpreter bullet. Change:

```markdown
- [ ] Runtime Player equivalent: scene/script interpreter running the original
      (converted) content — **the biggest remaining item** (record executor + RPN VM
      + 114 builtins, see Open questions)
```

to:

```markdown
- [~] Runtime Player equivalent: scene/script interpreter. **v1 landed
      2026-08-03**: structural walk (record sizer `jg_record_size` + branch-following
      CFG walk `jg_stream_walk`, ports of parse7l.py record_size/disassemble_stream)
      proven byte-for-byte against `dis --trace` across all 13 containers, plus the
      40-opcode RPN VM (`jg_expr_eval`) built and unit-tested in isolation. Deferred
      to v2: live value execution (VM driven by the walk, runtime branch decisions),
      effect handlers (sprite/audio/window), and the 114 real builtins.
```

- [ ] **Step 4: Commit**

```bash
git add PROJECT.md
git commit -m "docs: mark script interpreter v1 landed (structural walk + isolated VM)"
```

- [ ] **Step 5: Push and confirm CI green**

```bash
git push origin dev
gh run watch "$(gh run list --branch dev --limit 1 --json databaseId --jq '.[0].databaseId')" --exit-status
```
Expected: all CI jobs (3 OS × compilers + sanitizers) green. The corpus test SKIPs in CI (no `JUNGLE_DATA`).

---

## Self-Review

**Spec coverage:**
- `stream` module (size table + CFG walk) → Tasks 1, 2. ✓
- `expr` module (40-opcode VM, callback env) → Tasks 4, 5. ✓
- Oracle test (`dis --trace` diff, gated, SKIP 77) → Task 3. ✓
- Synthetic unit tests (size table, VM golden) → Tasks 1/2 (`test_stream`), 4/5 (`test_expr`). ✓
- Signed int16 branch distances → handled in Task 2 walk (`(int16_t)rd16`). ✓
- Control-tag sizing owned by the walk (0x26/0x2B header size 10) → Task 2. ✓
- No live execution / no effect handlers / no real builtins → enforced (walk never calls VM; `call.extern` stubbed; builtins via fake env only). ✓
- Definition of done (corpus pass, all opcodes, CI green, PROJECT.md) → Task 6. ✓

**Placeholder scan:** No TBD/TODO/"handle edge cases"/"similar to". Every code step has complete code. ✓

**Type consistency:** `jg_record_size_raw`/`jg_record_size` (Task 1) consumed by Task 2's `chain_step`/walk. `jg_walk_rec`/`jg_stream_walk` (Task 2) consumed verbatim by Task 3. `jg_expr_env`/`jg_expr_eval` (Task 4) extended in Task 5, consumed by both test files. Opcode byte values match `decode_expr` throughout. ✓
```
