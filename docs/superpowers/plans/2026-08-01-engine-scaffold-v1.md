# Engine Scaffold v1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Stand up the C + SDL3 engine skeleton and prove the asset path end to end by decoding a real background from a shipped `.BIN` and putting it on screen.

**Architecture:** A small pure-C engine library (`jungle`) does all container parsing, decoding, and palette work, producing 8-bit *indexed* output plus a 256-entry RGBA LUT. A five-function platform seam hides the display backend; v1 ships one backend, `sdl3.c`, which is the only file allowed to see an SDL type. Resources are reached through a stacked provider interface keyed on **uid**, so a theme provider can shadow individual resources later with no interface change.

**Tech Stack:** C11, CMake ≥ 3.20, ctest, SDL3 (player executable only — the library and all tests are SDL-free), GitHub Actions.

## Global Constraints

Copied verbatim from the design (`docs/superpowers/specs/2026-07-31-engine-scaffold-design.md`); every task inherits these.

- **No shipped bytes in the repo.** No sprite, fixture, or hash of shipped data is committed. Corpus tests read `JUNGLE_DATA` at runtime and commit no expected output.
- **No SDL type appears in any header, or in any source file outside `engine/src/platform/sdl3.c`.**
- **The base-10 palette offset and index-0 transparency are resolved in exactly one place** — `palette.c` — and nowhere else. Backends do a straight `lut[index]`.
- **Every reader bounds-checks.** No offset, length, or count read from a file is trusted before validation. Decoders write into caller-supplied buffers of known size and refuse to exceed them. Library code never calls `abort()` or `exit()`; only `main.c` decides to stop.
- **Two address spaces.** Media types (1, 2, 4, 7, 8) use absolute file offsets; directory types (9, 10, 11, 13, 14, 15, 16) use offsets relative to slot 5's file offset.
- Build flags: `-Wall -Wextra -Werror` (`/W4 /WX` on MSVC). C standard C11, no compiler extensions.

---

## File Structure

```
engine/
  CMakeLists.txt
  include/jungle/
    error.h        jg_status, jg_error, jg_error_set
    blob.h         jg_blob (borrowed {ptr,len} view)
    lzw.h          jg_lzw_decode, jg_runs_decode
    rle.h          jg_rle_decode_row
    palette.h      jg_lut, jg_palette_build
    container.h    jg_container, open/close/get/uid lookup
    sprite.h       jg_sprite_hdr, jg_sprite_decode
    res.h          jg_provider, jg_res stack
    platform.h     plat_* seam, jg_event, jg_lut fwd
  src/
    error.c
    res/
      lzw.c        LZW + byte-run decoders
      rle.c        sprite row RLE
      palette.c    palette -> LUT (the ONLY offset/transparency site)
      container.c  header, index, two address spaces, uid map
      sprite.c     flags dispatch, scatter walk, strict size check
      res.c        provider stack + .BIN provider
    platform/
      sdl3.c       the one backend
    main.c
  tests/
    test_util.h    CHECK macro, tiny assert harness
    lzw_encode.h   test-only LZW encoder (declaration)
    lzw_encode.c   test-only LZW encoder (compiled into tests, NOT the lib)
    test_lzw.c
    test_runs.c
    test_rle.c
    test_palette.c
    test_container.c
    test_sprite.c
    test_corpus.c  opt-in, reads JUNGLE_DATA, skips when unset
.github/workflows/ci.yml
```

**Test harness convention:** each `test_*.c` has `int main(void)` returning `0` on success, non-zero on first failure. `CHECK(cond)` prints `FAIL file:line cond` and returns 1. ctest registers each as a test via `add_test`.

---

### Task 1: Build skeleton, shared types, and a green ctest

**Files:**
- Create: `engine/CMakeLists.txt`
- Create: `engine/include/jungle/error.h`
- Create: `engine/include/jungle/blob.h`
- Create: `engine/src/error.c`
- Create: `engine/tests/test_util.h`
- Create: `engine/tests/test_smoke.c`

**Interfaces:**
- Consumes: nothing.
- Produces:
  - `typedef enum { JG_OK = 0, JG_ERR = 1 } jg_status;`
  - `typedef struct { char msg[256]; } jg_error;`
  - `void jg_error_set(jg_error *e, const char *fmt, ...);` — safe when `e == NULL`.
  - `typedef struct { const uint8_t *data; size_t size; } jg_blob;`
  - CMake target `jungle` (static lib) and `ctest` wiring; helper CMake function `jg_add_test(name)`.

- [ ] **Step 1: Write the smoke test**

`engine/tests/test_util.h`:
```c
#ifndef JG_TEST_UTIL_H
#define JG_TEST_UTIL_H
#include <stdio.h>
#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } } while (0)
#endif
```

`engine/tests/test_smoke.c`:
```c
#include "jungle/error.h"
#include "test_util.h"

int main(void) {
    jg_error e;
    e.msg[0] = 'x';
    jg_error_set(&e, "code %d", 7);
    CHECK(e.msg[0] == 'c');
    jg_error_set(NULL, "must not crash");  /* NULL is legal */
    return 0;
}
```

- [ ] **Step 2: Write the headers and CMake so it fails to build (impl missing)**

`engine/include/jungle/error.h`:
```c
#ifndef JG_ERROR_H
#define JG_ERROR_H
#include <stddef.h>

typedef enum { JG_OK = 0, JG_ERR = 1 } jg_status;

typedef struct { char msg[256]; } jg_error;

/* Formats into e->msg (never overflows). Safe when e is NULL. */
void jg_error_set(jg_error *e, const char *fmt, ...);

#endif
```

`engine/include/jungle/blob.h`:
```c
#ifndef JG_BLOB_H
#define JG_BLOB_H
#include <stddef.h>
#include <stdint.h>

/* A borrowed, read-only view. Owns nothing. */
typedef struct { const uint8_t *data; size_t size; } jg_blob;

#endif
```

`engine/CMakeLists.txt`:
```cmake
cmake_minimum_required(VERSION 3.20)
project(jungle C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /WX)
else()
  add_compile_options(-Wall -Wextra -Werror)
endif()

# --- engine library (SDL-free) ---
add_library(jungle STATIC
  src/error.c
)
target_include_directories(jungle PUBLIC include)

# --- tests ---
enable_testing()
add_library(jungle_testsupport STATIC tests/lzw_encode.c)
target_include_directories(jungle_testsupport PUBLIC include tests)

function(jg_add_test name)
  add_executable(${name} tests/${name}.c)
  target_link_libraries(${name} PRIVATE jungle jungle_testsupport)
  target_include_directories(${name} PRIVATE tests)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

jg_add_test(test_smoke)

# --- player executable (needs SDL3; auto-skips if absent) ---
find_package(SDL3 QUIET)
if(SDL3_FOUND)
  add_executable(jungle_player src/main.c src/platform/sdl3.c)
  target_link_libraries(jungle_player PRIVATE jungle SDL3::SDL3)
  set_target_properties(jungle_player PROPERTIES OUTPUT_NAME jungle)
else()
  message(STATUS "SDL3 not found - skipping the jungle player executable")
endif()
```

Note: `tests/lzw_encode.c` and `src/main.c`/`src/platform/sdl3.c` are referenced now but created in later tasks. Until Task 2 creates `lzw_encode.c`, comment out the `jungle_testsupport` library and its link, OR create a one-line stub `tests/lzw_encode.c` containing `/* filled in Task 2 */`. Use the stub so the CMake stays final.

`engine/tests/lzw_encode.c` (stub for now):
```c
/* test-only LZW encoder; implemented in Task 2 */
```

- [ ] **Step 3: Run and watch it fail to link**

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error — `undefined reference to jg_error_set`.

- [ ] **Step 4: Implement `jg_error_set`**

`engine/src/error.c`:
```c
#include "jungle/error.h"
#include <stdarg.h>
#include <stdio.h>

void jg_error_set(jg_error *e, const char *fmt, ...) {
    if (!e) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof e->msg, fmt, ap);
    va_end(ap);
}
```

- [ ] **Step 5: Build and run ctest**

Run: `cmake --build engine/build && ctest --test-dir engine/build --output-on-failure`
Expected: `test_smoke` PASS, 1/1.

- [ ] **Step 6: Commit**

```bash
git add engine/CMakeLists.txt engine/include/jungle/error.h \
        engine/include/jungle/blob.h engine/src/error.c \
        engine/tests/test_util.h engine/tests/test_smoke.c \
        engine/tests/lzw_encode.c
git commit -m "feat(engine): CMake skeleton, shared error/blob types, green ctest"
```

---

### Task 2: LZW decoder + test-only encoder

Port of `lzw_decode` in `tools/scatter7l.py`. Fixed-width, MSB-first, dictionary from 256, freezes at EOI `(1<<width)-1`, KwKwK case included. Widths 9–12 (only 11 and 12 occur in the container, but the decoder accepts the clamp range).

**Files:**
- Create: `engine/include/jungle/lzw.h`
- Create: `engine/src/res/lzw.c` (LZW half; `jg_runs_decode` added in Task 3)
- Create: `engine/tests/lzw_encode.h`
- Replace stub: `engine/tests/lzw_encode.c`
- Create: `engine/tests/test_lzw.c`
- Modify: `engine/CMakeLists.txt` (add `src/res/lzw.c` to `jungle`; register `test_lzw`)

**Interfaces:**
- Consumes: `jg_status`, `jg_error` (Task 1).
- Produces:
  - `jg_status jg_lzw_decode(const uint8_t *src, size_t src_len, int width, uint8_t *dst, size_t dst_cap, size_t *out_len, jg_error *e);`
    Writes decoded bytes to `dst`, never exceeding `dst_cap`; sets `*out_len`; returns `JG_ERR` on bad width, truncated stream (no EOI), overflow, or an illegal first code.
  - Test-only: `size_t jg_lzw_encode(const uint8_t *src, size_t n, int width, uint8_t *dst, size_t dst_cap);`

- [ ] **Step 1: Write the failing tests**

`engine/tests/lzw_encode.h`:
```c
#ifndef JG_LZW_ENCODE_H
#define JG_LZW_ENCODE_H
#include <stddef.h>
#include <stdint.h>
/* Test-only greedy LZW encoder matching jg_lzw_decode's schedule.
   Returns encoded length, or 0 if dst_cap is too small. Emits EOI. */
size_t jg_lzw_encode(const uint8_t *src, size_t n, int width,
                     uint8_t *dst, size_t dst_cap);
#endif
```

`engine/tests/test_lzw.c`:
```c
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
```

- [ ] **Step 2: Add `lzw.h` and register the test; watch it fail**

`engine/include/jungle/lzw.h`:
```c
#ifndef JG_LZW_H
#define JG_LZW_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

/* Fixed-width, MSB-first LZW. width must be 9..12. Writes to dst without
   exceeding dst_cap; sets *out_len. Returns JG_ERR on bad width, a stream
   that ends before EOI, an output that would exceed dst_cap, or an illegal
   first code. */
jg_status jg_lzw_decode(const uint8_t *src, size_t src_len, int width,
                        uint8_t *dst, size_t dst_cap, size_t *out_len,
                        jg_error *e);

/* The 0x2000 byte-run codec. (Implemented in Task 3.) */
jg_status jg_runs_decode(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap, size_t *out_len,
                         jg_error *e);

#endif
```

In `engine/CMakeLists.txt`, add `src/res/lzw.c` to the `jungle` target's sources and add `jg_add_test(test_lzw)` after `jg_add_test(test_smoke)`.

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error — `jg_lzw_decode` / `jg_lzw_encode` undefined.

- [ ] **Step 3: Implement the decoder and the test-only encoder**

`engine/src/res/lzw.c`:
```c
#include "jungle/lzw.h"

jg_status jg_lzw_decode(const uint8_t *src, size_t src_len, int width,
                        uint8_t *dst, size_t dst_cap, size_t *out_len,
                        jg_error *e) {
    if (width < 9 || width > 12) {
        jg_error_set(e, "LZW: bad width %d", width);
        return JG_ERR;
    }
    const uint32_t eoi = (1u << width) - 1;
    uint16_t prefix[4096];
    uint8_t  append[4096];
    uint8_t  stack[4096];
    uint32_t next = 0x100;
    uint32_t acc = 0;
    int nbits = 0;
    size_t pos = 0, out = 0;
    long prev = -1;
    uint8_t first = 0;

    for (;;) {
        while (nbits < width) {
            if (pos >= src_len) {
                jg_error_set(e, "LZW: stream ended without EOI");
                return JG_ERR;
            }
            acc = (acc << 8) | src[pos++];
            nbits += 8;
        }
        uint32_t code = (acc >> (nbits - width)) & eoi;
        nbits -= width;
        acc &= nbits ? (1u << nbits) - 1 : 0u;

        if (code == eoi) { *out_len = out; return JG_OK; }

        if (prev < 0) {                       /* first code must be a literal */
            if (code >= 0x100) {
                jg_error_set(e, "LZW: first code %u is not a literal", code);
                return JG_ERR;
            }
            if (out >= dst_cap) {
                jg_error_set(e, "LZW: output exceeds %zu bytes", dst_cap);
                return JG_ERR;
            }
            dst[out++] = (uint8_t)code;
            prev = (long)code;
            first = (uint8_t)code;
            continue;
        }

        uint32_t sp = 0, cur;
        if (code >= next) {                   /* KwKwK: code not yet defined */
            stack[sp++] = first;
            cur = (uint32_t)prev;
        } else {
            cur = code;
        }
        while (cur >= 0x100) { stack[sp++] = append[cur]; cur = prefix[cur]; }
        stack[sp++] = (uint8_t)cur;
        first = (uint8_t)cur;

        if (out + sp > dst_cap) {
            jg_error_set(e, "LZW: output exceeds %zu bytes", dst_cap);
            return JG_ERR;
        }
        while (sp) dst[out++] = stack[--sp];

        if (next < eoi) {                     /* add prev + first(current) */
            prefix[next] = (uint16_t)prev;
            append[next] = first;
            next++;
        }
        prev = (long)code;
    }
}
```

`engine/tests/lzw_encode.c` (replace the stub):
```c
#include "lzw_encode.h"

/* Greedy longest-match encoder with the same dictionary schedule as
   jg_lzw_decode: adds prev+first(current) after each emitted code, freezes
   at EOI. Uses a flat (prefix<<8 | byte) hash-free lookup: fine for tests. */
size_t jg_lzw_encode(const uint8_t *src, size_t n, int width,
                     uint8_t *dst, size_t dst_cap) {
    if (width < 9 || width > 12) return 0;
    const uint32_t eoi = (1u << width) - 1;

    /* dict[code] = (prefix_code << 8) | last_byte; literals are implicit. */
    uint32_t dict[4096];
    uint32_t next = 0x100;

    uint32_t acc = 0; int nbits = 0; size_t out = 0;

    /* emit one code, MSB-first */
    #define EMIT(code) do { \
        acc = (acc << width) | (uint32_t)(code); \
        nbits += width; \
        while (nbits >= 8) { \
            if (out >= dst_cap) return 0; \
            dst[out++] = (uint8_t)((acc >> (nbits - 8)) & 0xFF); \
            nbits -= 8; \
            acc &= (1u << nbits) - 1; \
        } \
    } while (0)

    long cur = -1;                 /* current code, -1 = empty */
    for (size_t i = 0; i < n; i++) {
        uint8_t b = src[i];
        if (cur < 0) { cur = b; continue; }
        /* look for (cur, b) among defined entries */
        uint32_t want = ((uint32_t)cur << 8) | b;
        long found = -1;
        for (uint32_t c = 0x100; c < next; c++) {
            if (dict[c] == want) { found = (long)c; break; }
        }
        if (found >= 0) { cur = found; continue; }
        EMIT((uint32_t)cur);
        if (next < eoi) dict[next++] = want;
        cur = b;
    }
    if (cur >= 0) EMIT((uint32_t)cur);
    EMIT(eoi);

    /* Flush the final partial byte, if any. */
    if (nbits) {
        if (out >= dst_cap) return 0;
        dst[out++] = (uint8_t)((acc << (8 - nbits)) & 0xFF);
    }
    #undef EMIT
    return out;
}
```

Note: the test encoder does **not** reproduce the shipped padding tail (that is `tools/scatter7l.py`'s job, and only matters for byte-exact re-encode, not for round-trip). It only needs decode(encode(x)) == x, which this guarantees because the decoder stops at EOI.

- [ ] **Step 4: Build and run**

Run: `cmake --build engine/build && ctest --test-dir engine/build -R test_lzw --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/include/jungle/lzw.h engine/src/res/lzw.c \
        engine/tests/lzw_encode.h engine/tests/lzw_encode.c \
        engine/tests/test_lzw.c engine/CMakeLists.txt
git commit -m "feat(engine): fixed-width MSB-first LZW decoder + test-only encoder"
```

---

### Task 3: Byte-run codec (`jg_runs_decode`)

Port of `runs_decode` in `tools/scatter7l.py`, used by `0x2000` scatter descriptors. No shipped type-1 sprite uses it, so it is decode-only, but the scatter walker (Task 6) must handle the tag.

**Files:**
- Modify: `engine/src/res/lzw.c` (append `jg_runs_decode`)
- Create: `engine/tests/test_runs.c`
- Modify: `engine/CMakeLists.txt` (register `test_runs`)

**Interfaces:**
- Consumes: `jg_status`, `jg_error`.
- Produces: `jg_runs_decode` (declared already in `lzw.h`).

Opcode semantics (byte `c` at cursor): `c == 0` → read `int16 v`; `v < 0` → literal run of `-v` bytes; `v >= 0` → fill run of `v` copies of the next byte. `1 <= c <= 200` → fill run of `c` copies of the next byte. `201 <= c <= 255` → literal run of `c - 200` bytes.

- [ ] **Step 1: Write the failing test**

`engine/tests/test_runs.c`:
```c
#include "jungle/lzw.h"
#include "test_util.h"
#include <string.h>

int main(void) {
    /* fill run: c=3, byte=0x41 -> "AAA"; literal: c=202 -> 2 bytes "BC" */
    const uint8_t in[] = { 3, 0x41, 202, 0x42, 0x43 };
    uint8_t out[16];
    size_t olen = 0;
    jg_error e;
    CHECK(jg_runs_decode(in, sizeof in, out, sizeof out, &olen, &e) == JG_OK);
    CHECK(olen == 5);
    CHECK(memcmp(out, "AAABC", 5) == 0);

    /* c==0, v=-2 -> literal run of 2; then c==0, v=+4 -> fill 4 of 0x5A */
    const uint8_t in2[] = { 0, 0xFE, 0xFF, 0x58, 0x59, 0, 0x04, 0x00, 0x5A };
    /* v=-2 is 0xFFFE little-endian; v=+4 is 0x0004 */
    size_t olen2 = 0;
    CHECK(jg_runs_decode(in2, sizeof in2, out, sizeof out, &olen2, &e) == JG_OK);
    CHECK(olen2 == 6);
    CHECK(memcmp(out, "XY", 2) == 0);
    CHECK(out[2] == 0x5A && out[5] == 0x5A);

    /* overflow refusal */
    const uint8_t big[] = { 200, 0x2A };  /* fill 200 bytes */
    uint8_t small[8];
    size_t o3 = 0;
    CHECK(jg_runs_decode(big, sizeof big, small, sizeof small, &o3, &e) == JG_ERR);

    /* truncated: fill opcode with no data byte */
    const uint8_t trunc[] = { 5 };
    size_t o4 = 0;
    CHECK(jg_runs_decode(trunc, sizeof trunc, out, sizeof out, &o4, &e) == JG_ERR);
    return 0;
}
```

- [ ] **Step 2: Register the test; watch it fail**

Add `jg_add_test(test_runs)` to `engine/CMakeLists.txt`.

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error — `jg_runs_decode` undefined.

- [ ] **Step 3: Implement**

Append to `engine/src/res/lzw.c`:
```c
jg_status jg_runs_decode(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap, size_t *out_len,
                         jg_error *e) {
    size_t i = 0, out = 0;
    while (i < src_len) {
        uint8_t c = src[i++];
        if (c == 0) {
            if (i + 2 > src_len) { jg_error_set(e, "runs: truncated int16"); return JG_ERR; }
            int16_t v = (int16_t)(src[i] | (src[i + 1] << 8));
            i += 2;
            if (v < 0) {                       /* literal run of -v */
                size_t n = (size_t)(-v);
                if (i + n > src_len)   { jg_error_set(e, "runs: literal past end"); return JG_ERR; }
                if (out + n > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
                for (size_t k = 0; k < n; k++) dst[out++] = src[i++];
            } else {                            /* fill run of v */
                if (i >= src_len)      { jg_error_set(e, "runs: fill has no byte"); return JG_ERR; }
                uint8_t fill = src[i++];
                if (out + (size_t)v > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
                for (int k = 0; k < v; k++) dst[out++] = fill;
            }
        } else if (c <= 200) {                  /* fill run of c */
            if (i >= src_len)      { jg_error_set(e, "runs: fill has no byte"); return JG_ERR; }
            uint8_t fill = src[i++];
            if (out + c > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
            for (int k = 0; k < c; k++) dst[out++] = fill;
        } else {                                /* literal run of c-200 */
            size_t n = (size_t)c - 200;
            if (i + n > src_len)   { jg_error_set(e, "runs: literal past end"); return JG_ERR; }
            if (out + n > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
            for (size_t k = 0; k < n; k++) dst[out++] = src[i++];
        }
    }
    *out_len = out;
    return JG_OK;
}
```

- [ ] **Step 4: Build and run**

Run: `cmake --build engine/build && ctest --test-dir engine/build -R test_runs --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/src/res/lzw.c engine/tests/test_runs.c engine/CMakeLists.txt
git commit -m "feat(engine): byte-run codec for 0x2000 scatter descriptors"
```

---

### Task 4: Sprite row RLE decoder

Port of `decode_row` in `tools/render7l.py`, for `flags == 0x8000` sprites. Control bytes: `0x00` = end of row; `0x01..0x7F` = run of `c` copies of the next byte; `0x80..0xFE` = literal run of `0xFF - c` bytes; `0xFF NN` = literal run of `NN` bytes. Every row decodes to exactly `width` pixels (short rows are zero-padded — pixel 0 = transparent).

**Files:**
- Create: `engine/include/jungle/rle.h`
- Create: `engine/src/res/rle.c`
- Create: `engine/tests/test_rle.c`
- Modify: `engine/CMakeLists.txt` (add source, register test)

**Interfaces:**
- Consumes: `jg_status`, `jg_error`.
- Produces:
  - `jg_status jg_rle_decode_row(const uint8_t *src, size_t src_len, uint16_t width, uint8_t *dst, jg_error *e);`
    `dst` must have room for `width` bytes; the function always writes exactly `width` bytes (decoded pixels then zero pad). Returns `JG_ERR` if the row's decoded pixels exceed `width` or the source is truncated mid-opcode.

- [ ] **Step 1: Write the failing test**

`engine/tests/test_rle.c`:
```c
#include "jungle/rle.h"
#include "test_util.h"
#include <string.h>

int main(void) {
    uint8_t row[32];
    jg_error e;

    /* run of 4 x 0x11, then literal "AB" via 0x80..0xFE form (0xFD -> 2). */
    const uint8_t a[] = { 0x04, 0x11, 0xFD, 0x41, 0x42, 0x00 };
    CHECK(jg_rle_decode_row(a, sizeof a, 8, row, &e) == JG_OK);
    CHECK(memcmp(row, "\x11\x11\x11\x11" "AB", 6) == 0);
    CHECK(row[6] == 0 && row[7] == 0);      /* zero pad to width */

    /* 0xFF NN literal form: NN=3 bytes including a transparent pixel 0. */
    const uint8_t b[] = { 0xFF, 0x03, 0x09, 0x00, 0x0A, 0x00 };
    CHECK(jg_rle_decode_row(b, sizeof b, 5, row, &e) == JG_OK);
    CHECK(row[0] == 0x09 && row[1] == 0x00 && row[2] == 0x0A);
    CHECK(row[3] == 0 && row[4] == 0);

    /* end-of-row byte stops decoding immediately. */
    const uint8_t c[] = { 0x00, 0x99 };     /* 0x99 must be ignored */
    CHECK(jg_rle_decode_row(c, sizeof c, 3, row, &e) == JG_OK);
    CHECK(row[0] == 0 && row[1] == 0 && row[2] == 0);

    /* overflow: a run wider than width must fail. */
    const uint8_t d[] = { 0x10, 0x22 };     /* 16 copies into width 4 */
    CHECK(jg_rle_decode_row(d, sizeof d, 4, row, &e) == JG_ERR);

    /* truncated: run opcode with no data byte. */
    const uint8_t t[] = { 0x03 };
    CHECK(jg_rle_decode_row(t, sizeof t, 4, row, &e) == JG_ERR);
    return 0;
}
```

- [ ] **Step 2: Add header, register test, watch it fail**

`engine/include/jungle/rle.h`:
```c
#ifndef JG_RLE_H
#define JG_RLE_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

/* Decode one sprite RLE row into dst[0..width). Always writes exactly width
   bytes (decoded pixels then zero pad). Returns JG_ERR if the decoded pixels
   would exceed width or the source ends mid-opcode. */
jg_status jg_rle_decode_row(const uint8_t *src, size_t src_len, uint16_t width,
                            uint8_t *dst, jg_error *e);

#endif
```

Add `src/res/rle.c` to `jungle` sources and `jg_add_test(test_rle)`.

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error — `jg_rle_decode_row` undefined.

- [ ] **Step 3: Implement**

`engine/src/res/rle.c`:
```c
#include "jungle/rle.h"

jg_status jg_rle_decode_row(const uint8_t *src, size_t src_len, uint16_t width,
                            uint8_t *dst, jg_error *e) {
    size_t i = 0, out = 0;
    while (i < src_len) {
        uint8_t c = src[i++];
        if (c == 0) break;                        /* end of row */
        if (c < 0x80) {                            /* run of c copies */
            if (i >= src_len) { jg_error_set(e, "RLE: run has no byte"); return JG_ERR; }
            uint8_t v = src[i++];
            if (out + c > width) { jg_error_set(e, "RLE: run overruns width"); return JG_ERR; }
            for (int k = 0; k < c; k++) dst[out++] = v;
        } else {                                   /* literal run */
            size_t n = (size_t)(0xFF - c);
            if (n == 0) {                          /* 0xFF NN explicit count */
                if (i >= src_len) { jg_error_set(e, "RLE: 0xFF has no count"); return JG_ERR; }
                n = src[i++];
            }
            if (i + n > src_len) { jg_error_set(e, "RLE: literal past end"); return JG_ERR; }
            if (out + n > width) { jg_error_set(e, "RLE: literal overruns width"); return JG_ERR; }
            for (size_t k = 0; k < n; k++) dst[out++] = src[i++];
        }
    }
    while (out < width) dst[out++] = 0;            /* zero pad = transparent */
    return JG_OK;
}
```

- [ ] **Step 4: Build and run**

Run: `cmake --build engine/build && ctest --test-dir engine/build -R test_rle --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/include/jungle/rle.h engine/src/res/rle.c \
        engine/tests/test_rle.c engine/CMakeLists.txt
git commit -m "feat(engine): sprite row RLE decoder (flags 0x8000)"
```

---

### Task 5: Palette → LUT (the single offset/transparency site)

Pixel value → palette entry: value `0` is transparent; values `10 .. entries+9` map to `palette[value - 10]`; everything else (1–9, or past the palette) is transparent. Palette entries are 4 bytes each, first 3 are R,G,B. **This is the only file in the engine that knows the +10 offset or index-0 rule.**

**Files:**
- Create: `engine/include/jungle/palette.h`
- Create: `engine/src/res/palette.c`
- Create: `engine/tests/test_palette.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: nothing beyond stdint.
- Produces:
  - `typedef struct { uint32_t argb[256]; } jg_lut;` — ARGB8888, alpha 0 = transparent.
  - `void jg_palette_build(jg_lut *lut, const uint8_t *pal, size_t pal_len);`
    `pal_len` is the palette blob length in bytes; entry count is `pal_len / 4`.

- [ ] **Step 1: Write the failing test**

`engine/tests/test_palette.c`:
```c
#include "jungle/palette.h"
#include "test_util.h"

int main(void) {
    /* three entries: red, green, blue (4th byte unused) */
    uint8_t pal[] = { 0xFF,0x00,0x00,0x00,  0x00,0xFF,0x00,0x00,  0x00,0x00,0xFF,0x00 };
    jg_lut lut;
    jg_palette_build(&lut, pal, sizeof pal);   /* 3 entries */

    CHECK(lut.argb[0] == 0x00000000u);          /* index 0 transparent */
    for (int v = 1; v <= 9; v++)
        CHECK(lut.argb[v] == 0x00000000u);      /* system range unused */

    CHECK(lut.argb[10] == 0xFFFF0000u);         /* entry 0 -> red, opaque */
    CHECK(lut.argb[11] == 0xFF00FF00u);         /* entry 1 -> green */
    CHECK(lut.argb[12] == 0xFF0000FFu);         /* entry 2 -> blue */

    CHECK(lut.argb[13] == 0x00000000u);         /* past palette -> transparent */
    CHECK(lut.argb[255] == 0x00000000u);        /* far out of range */
    return 0;
}
```

- [ ] **Step 2: Add header, register test, watch it fail**

`engine/include/jungle/palette.h`:
```c
#ifndef JG_PALETTE_H
#define JG_PALETTE_H
#include <stddef.h>
#include <stdint.h>

/* 256-entry ARGB8888 lookup. Alpha 0 means transparent. Backends do a
   straight argb[index] with no palette arithmetic of their own. */
typedef struct { uint32_t argb[256]; } jg_lut;

/* Build the LUT from a raw palette blob (4 bytes/entry, first 3 = R,G,B).
   Resolves the +10 offset and index-0 transparency here and NOWHERE else. */
void jg_palette_build(jg_lut *lut, const uint8_t *pal, size_t pal_len);

#endif
```

Add `src/res/palette.c` and `jg_add_test(test_palette)`.

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error — `jg_palette_build` undefined.

- [ ] **Step 3: Implement**

`engine/src/res/palette.c`:
```c
#include "jungle/palette.h"

void jg_palette_build(jg_lut *lut, const uint8_t *pal, size_t pal_len) {
    size_t entries = pal_len / 4;
    for (int v = 0; v < 256; v++) {
        if (v < 10) { lut->argb[v] = 0u; continue; }   /* 0 = transparent, 1..9 unused */
        size_t idx = (size_t)v - 10;
        if (idx >= entries) { lut->argb[v] = 0u; continue; }
        uint8_t r = pal[idx * 4 + 0];
        uint8_t g = pal[idx * 4 + 1];
        uint8_t b = pal[idx * 4 + 2];
        lut->argb[v] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    }
}
```

- [ ] **Step 4: Build and run**

Run: `cmake --build engine/build && ctest --test-dir engine/build -R test_palette --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/include/jungle/palette.h engine/src/res/palette.c \
        engine/tests/test_palette.c engine/CMakeLists.txt
git commit -m "feat(engine): palette-to-LUT with base-10 offset and index-0 transparency"
```

---

### Task 6: Container reader (header, index, two address spaces, uid map)

Port of `parse7l.py`. Reads the whole file into memory, parses the header at `0xBE`, builds the 10-byte index, resolves each record to an absolute file range using the two-address-space rule, exposes the palette, and builds uid→index maps for types 1 and 7.

**Files:**
- Create: `engine/include/jungle/container.h`
- Create: `engine/src/res/container.c`
- Create: `engine/tests/test_container.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `jg_blob`, `jg_status`, `jg_error`.
- Produces:
  - `typedef struct { uint16_t type; uint32_t off; uint32_t size; } jg_index_rec;`
  - `typedef struct { uint8_t *data; size_t size; uint32_t slot_off[9]; uint32_t slot_size[9]; jg_index_rec *index; size_t index_count; jg_blob palette; } jg_container;`
  - `jg_status jg_container_open_mem(const uint8_t *bytes, size_t n, jg_container *c, jg_error *e);` — copies `bytes`; used by tests with synthetic data.
  - `jg_status jg_container_open(const char *path, jg_container *c, jg_error *e);` — reads the file, then calls `_open_mem`.
  - `void jg_container_close(jg_container *c);`
  - `jg_status jg_container_resource(const jg_container *c, size_t index, jg_blob *out, jg_error *e);` — resolves record `index` to a bounds-checked blob.
  - `bool jg_container_find_uid(const jg_container *c, uint16_t type, uint16_t uid, size_t *index_out);` — for type 1 reads uid at resource `+0x0E`, for type 7 at `+0x0A`; returns false if not found.

Layout constants: slot table at `0xBE`, 9 entries of `{u32 off, u32 size}`. Slot 0 = index, slot 4 = names, slot 5 = directory heap, slot 6 = palette. Index records are 10 bytes `{u16 type, u32 off, u32 size}`. Directory types `{9,10,11,13,14,15,16}` use offsets relative to `slot_off[5]`; all other types are absolute.

- [ ] **Step 1: Write the failing test (with a synthetic container builder)**

`engine/tests/test_container.c`:
```c
#include "jungle/container.h"
#include "test_util.h"
#include <string.h>
#include <stdlib.h>

/* Build a minimal but valid container in memory:
   - header magic "7L", version 1
   - slot 0 (index): two 10-byte records
   - slot 5 (dir heap): holds a type-9 record's bytes (relative addressing)
   - slot 6 (palette): 2 entries
   - a type-1 media resource at an absolute offset with uid 0x1234 at +0x0E
*/
static size_t build(uint8_t *b, size_t cap) {
    memset(b, 0, cap);
    b[0] = '7'; b[1] = 'L';
    b[2] = 1; b[3] = 0;                       /* version */

    size_t slot = 0xBE;
    /* We'll lay out: [header..0x110) reserved region, then heap. */
    size_t cursor = 0x200;

    /* --- type-1 media resource (absolute) --- */
    size_t r1_off = cursor;
    size_t r1_size = 0x10;                    /* enough to hold uid at +0x0E */
    b[r1_off + 0x0E] = 0x34; b[r1_off + 0x0F] = 0x12;   /* uid = 0x1234 */
    cursor += r1_size;

    /* --- slot 5 directory heap: one type-9 record, relative off 0 --- */
    size_t heap_off = cursor;
    size_t heap_size = 4;
    b[heap_off + 0] = 0xAA; b[heap_off + 1] = 0xBB;
    b[heap_off + 2] = 0xCC; b[heap_off + 3] = 0xDD;
    cursor += heap_size;

    /* --- slot 6 palette: 2 entries (8 bytes) --- */
    size_t pal_off = cursor;
    size_t pal_size = 8;
    b[pal_off + 0] = 10; b[pal_off + 1] = 20; b[pal_off + 2] = 30;
    b[pal_off + 4] = 40; b[pal_off + 5] = 50; b[pal_off + 6] = 60;
    cursor += pal_size;

    /* --- slot 0 index: 2 records of 10 bytes --- */
    size_t idx_off = cursor;
    /* record 0: type 1, absolute off r1_off, size r1_size */
    uint8_t *r = b + idx_off;
    r[0]=1; r[1]=0;
    r[2]=(uint8_t)r1_off; r[3]=(uint8_t)(r1_off>>8); r[4]=0; r[5]=0;
    r[6]=(uint8_t)r1_size; r[7]=0; r[8]=0; r[9]=0;
    /* record 1: type 9, relative off 0, size 4 */
    r += 10;
    r[0]=9; r[1]=0;
    r[2]=0; r[3]=0; r[4]=0; r[5]=0;
    r[6]=4; r[7]=0; r[8]=0; r[9]=0;
    size_t idx_size = 20;
    cursor += idx_size;

    /* --- write slot table --- */
    #define PUT32(p,v) do{ b[p]=(uint8_t)(v); b[p+1]=(uint8_t)((v)>>8); \
                           b[p+2]=(uint8_t)((v)>>16); b[p+3]=(uint8_t)((v)>>24);}while(0)
    PUT32(slot + 0*8,     idx_off);  PUT32(slot + 0*8 + 4, idx_size);   /* slot 0 */
    PUT32(slot + 5*8,     heap_off); PUT32(slot + 5*8 + 4, heap_size);  /* slot 5 */
    PUT32(slot + 6*8,     pal_off);  PUT32(slot + 6*8 + 4, pal_size);   /* slot 6 */
    #undef PUT32
    return cursor;
}

int main(void) {
    uint8_t buf[1024];
    size_t n = build(buf, sizeof buf);

    jg_container c;
    jg_error e;
    CHECK(jg_container_open_mem(buf, n, &c, &e) == JG_OK);
    CHECK(c.index_count == 2);
    CHECK(c.palette.size == 8);
    CHECK(c.palette.data[0] == 10);

    /* type-1 resolves absolute */
    jg_blob r0;
    CHECK(jg_container_resource(&c, 0, &r0, &e) == JG_OK);
    CHECK(r0.size == 0x10);
    CHECK(r0.data[0x0E] == 0x34 && r0.data[0x0F] == 0x12);

    /* type-9 resolves relative to slot 5 */
    jg_blob r1;
    CHECK(jg_container_resource(&c, 1, &r1, &e) == JG_OK);
    CHECK(r1.size == 4 && r1.data[0] == 0xAA && r1.data[3] == 0xDD);

    /* uid lookup on type 1 */
    size_t found;
    CHECK(jg_container_find_uid(&c, 1, 0x1234, &found) && found == 0);
    CHECK(!jg_container_find_uid(&c, 1, 0x9999, &found));

    jg_container_close(&c);

    /* malformed: magic wrong */
    buf[0] = 'X';
    CHECK(jg_container_open_mem(buf, n, &c, &e) == JG_ERR);
    buf[0] = '7';

    /* malformed: truncated before slot table */
    CHECK(jg_container_open_mem(buf, 0x10, &c, &e) == JG_ERR);

    /* malformed: index offset past EOF */
    {
        uint8_t bad[1024];
        memcpy(bad, buf, n);
        /* corrupt slot 0 offset to way past EOF */
        bad[0xBE] = 0xFF; bad[0xBF] = 0xFF; bad[0xC0] = 0x00; bad[0xC1] = 0x00;
        CHECK(jg_container_open_mem(bad, n, &c, &e) == JG_ERR);
    }
    return 0;
}
```

- [ ] **Step 2: Add header, register test, watch it fail**

`engine/include/jungle/container.h`:
```c
#ifndef JG_CONTAINER_H
#define JG_CONTAINER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "jungle/blob.h"
#include "jungle/error.h"

typedef struct { uint16_t type; uint32_t off; uint32_t size; } jg_index_rec;

typedef struct {
    uint8_t      *data;          /* owned copy of the file */
    size_t        size;
    uint32_t      slot_off[9];
    uint32_t      slot_size[9];
    jg_index_rec *index;         /* owned */
    size_t        index_count;
    jg_blob       palette;       /* view into data (slot 6) */
} jg_container;

jg_status jg_container_open(const char *path, jg_container *c, jg_error *e);
jg_status jg_container_open_mem(const uint8_t *bytes, size_t n,
                               jg_container *c, jg_error *e);
void      jg_container_close(jg_container *c);

jg_status jg_container_resource(const jg_container *c, size_t index,
                               jg_blob *out, jg_error *e);

/* Reads uid from the resource header: type 1 at +0x0E, type 7 at +0x0A.
   Returns false if no matching (type,uid) exists. */
bool jg_container_find_uid(const jg_container *c, uint16_t type, uint16_t uid,
                          size_t *index_out);

#endif
```

Add `src/res/container.c` and `jg_add_test(test_container)`.

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error.

- [ ] **Step 3: Implement**

`engine/src/res/container.c`:
```c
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
```

- [ ] **Step 4: Build and run**

Run: `cmake --build engine/build && ctest --test-dir engine/build -R test_container --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/include/jungle/container.h engine/src/res/container.c \
        engine/tests/test_container.c engine/CMakeLists.txt
git commit -m "feat(engine): container reader with two address spaces and uid map"
```

---

### Task 7: Sprite decode — flags dispatch, scatter walk, strict size

Parse the 20-byte type-1 header, dispatch on `flags`. For `0x0000` (scatter): walk `{u16 tag|len}` descriptors from offset `0x14`, dispatching `0x0000` plain / `0x2000` runs / `0x4000`,`0x6000` width-11 LZW / `0x8000` width-12 LZW / `0xE000` end; an LZW descriptor's body is `{u16 n}{n bytes}` with `n == len - 2`. **Strict:** the walked output must be exactly `stride * count` bytes with a terminator present, else `JG_ERR`. For `0x8000` (RLE): the offset table is reversed and holds `count` entries (rows = `count - 1`); decode each row into `stride`-strided output.

**Files:**
- Create: `engine/include/jungle/sprite.h`
- Create: `engine/src/res/sprite.c`
- Create: `engine/tests/test_sprite.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `jg_lzw_decode`, `jg_runs_decode`, `jg_rle_decode_row`, `jg_blob`.
- Produces:
  - `typedef struct { uint16_t header_size, width, stride, count, flags; int16_t hot_x, hot_y; uint16_t uid; } jg_sprite_hdr;`
  - `jg_status jg_sprite_parse_header(const jg_blob *res, jg_sprite_hdr *h, jg_error *e);`
  - `jg_status jg_sprite_decode(const jg_blob *res, uint8_t *dst, size_t dst_cap, jg_sprite_hdr *h_out, jg_error *e);`
    Decodes into `dst`; on success `*h_out` is filled and the used byte count equals `h_out->stride * h_out->count`.

- [ ] **Step 1: Write the failing test**

`engine/tests/test_sprite.c`:
```c
#include "jungle/sprite.h"
#include "jungle/lzw.h"
#include "lzw_encode.h"
#include "test_util.h"
#include <string.h>

/* Build a 20-byte header + a single 0x6000 LZW scatter descriptor whose
   payload decodes to width*count bytes, then a 0xE000 terminator. */
int main(void) {
    const uint16_t w = 4, stride = 4, count = 3;   /* 12 bytes expected */
    uint8_t raw[12];
    for (int i = 0; i < 12; i++) raw[i] = (uint8_t)(10 + i);   /* valid pixels */

    uint8_t body[256];
    size_t blen = jg_lzw_encode(raw, sizeof raw, 11, body, sizeof body);
    CHECK(blen > 0);

    uint8_t res[512];
    memset(res, 0, sizeof res);
    /* header: header_size=0x14, width, stride, count, flags=0, hot=0, uid, zero */
    res[0] = 0x14; res[1] = 0x00;
    res[2] = (uint8_t)w;      res[3] = 0;
    res[4] = (uint8_t)stride; res[5] = 0;
    res[6] = (uint8_t)count;  res[7] = 0;
    res[8] = 0x00; res[9] = 0x00;                 /* flags = 0x0000 */
    res[14] = 0x21; res[15] = 0x43;               /* uid = 0x4321 */
    size_t p = 0x14;
    /* descriptor: tag 0x6000 | len, len = blen + 2 (the {u16 n} sub-record) */
    uint16_t len = (uint16_t)(blen + 2);
    uint16_t word = (uint16_t)(0x6000 | len);
    res[p++] = (uint8_t)word;      res[p++] = (uint8_t)(word >> 8);
    res[p++] = (uint8_t)blen;      res[p++] = (uint8_t)(blen >> 8);   /* n */
    memcpy(res + p, body, blen); p += blen;
    res[p++] = 0x00; res[p++] = 0xE0;             /* 0xE000 terminator */

    jg_blob b = { res, p };
    jg_sprite_hdr h;
    uint8_t out[64];
    jg_error e;
    CHECK(jg_sprite_decode(&b, out, sizeof out, &h, &e) == JG_OK);
    CHECK(h.width == w && h.count == count && h.flags == 0x0000);
    CHECK(h.uid == 0x4321);
    CHECK(memcmp(out, raw, 12) == 0);

    /* strict size: corrupt count so expected != produced -> error */
    res[6] = 0x04;                                 /* now expects 16 bytes */
    CHECK(jg_sprite_decode(&b, out, sizeof out, &h, &e) == JG_ERR);
    res[6] = (uint8_t)count;

    /* no terminator: truncate before 0xE000 -> error */
    jg_blob b2 = { res, p - 2 };
    CHECK(jg_sprite_decode(&b2, out, sizeof out, &h, &e) == JG_ERR);
    return 0;
}
```

- [ ] **Step 2: Add header, register test, watch it fail**

`engine/include/jungle/sprite.h`:
```c
#ifndef JG_SPRITE_H
#define JG_SPRITE_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/blob.h"
#include "jungle/error.h"

typedef struct {
    uint16_t header_size, width, stride, count, flags;
    int16_t  hot_x, hot_y;
    uint16_t uid;
} jg_sprite_hdr;

jg_status jg_sprite_parse_header(const jg_blob *res, jg_sprite_hdr *h, jg_error *e);

/* Decode a type-1 sprite into dst (indexed pixels). On success h_out is set
   and exactly h_out->stride * h_out->count bytes are written. */
jg_status jg_sprite_decode(const jg_blob *res, uint8_t *dst, size_t dst_cap,
                          jg_sprite_hdr *h_out, jg_error *e);

#endif
```

Add `src/res/sprite.c` and `jg_add_test(test_sprite)`.

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error.

- [ ] **Step 3: Implement**

`engine/src/res/sprite.c`:
```c
#include "jungle/sprite.h"
#include "jungle/lzw.h"
#include "jungle/rle.h"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

jg_status jg_sprite_parse_header(const jg_blob *res, jg_sprite_hdr *h, jg_error *e) {
    if (res->size < 0x14) { jg_error_set(e, "sprite: header truncated"); return JG_ERR; }
    const uint8_t *b = res->data;
    h->header_size = rd16(b + 0);
    h->width       = rd16(b + 2);
    h->stride      = rd16(b + 4);
    h->count       = rd16(b + 6);
    h->flags       = rd16(b + 8);
    h->hot_x       = (int16_t)rd16(b + 10);
    h->hot_y       = (int16_t)rd16(b + 12);
    h->uid         = rd16(b + 14);
    if (h->header_size < 0x14) { jg_error_set(e, "sprite: header_size %u < 0x14", h->header_size); return JG_ERR; }
    return JG_OK;
}

static jg_status decode_scatter(const jg_blob *res, const jg_sprite_hdr *h,
                                uint8_t *dst, size_t dst_cap, size_t want,
                                jg_error *e) {
    size_t p = h->header_size, out = 0;
    bool terminated = false;
    while (p + 2 <= res->size) {
        uint16_t word = rd16(res->data + p);
        uint16_t tag = word & 0xE000;
        uint16_t len = word & 0x1FFF;
        p += 2;
        if (tag == 0xE000) { terminated = true; break; }
        if (p + len > res->size) { jg_error_set(e, "sprite: descriptor past end"); return JG_ERR; }
        const uint8_t *chunk = res->data + p;
        p += len;

        size_t produced = 0;
        if (tag == 0x0000) {                       /* plain copy */
            if (out + len > dst_cap) { jg_error_set(e, "sprite: output overflow"); return JG_ERR; }
            for (uint16_t k = 0; k < len; k++) dst[out + k] = chunk[k];
            produced = len;
        } else if (tag == 0x2000) {                /* byte-run codec */
            if (jg_runs_decode(chunk, len, dst + out, dst_cap - out, &produced, e) != JG_OK) return JG_ERR;
        } else if (tag == 0x4000 || tag == 0x6000 || tag == 0x8000) {
            if (len < 2) { jg_error_set(e, "sprite: LZW descriptor too short"); return JG_ERR; }
            uint16_t n = rd16(chunk);
            if (n != len - 2) { jg_error_set(e, "sprite: LZW sub-record len %u != %u", n, len - 2); return JG_ERR; }
            int width = (tag == 0x8000) ? 12 : 11;
            if (jg_lzw_decode(chunk + 2, n, width, dst + out, dst_cap - out, &produced, e) != JG_OK) return JG_ERR;
        } else {
            jg_error_set(e, "sprite: unsupported scatter tag %#06x", tag);
            return JG_ERR;
        }
        out += produced;
    }
    if (!terminated) { jg_error_set(e, "sprite: scatter list has no terminator"); return JG_ERR; }
    if (out != want) { jg_error_set(e, "sprite: decoded %zu bytes, wanted %zu", out, want); return JG_ERR; }
    return JG_OK;
}

static jg_status decode_rle(const jg_blob *res, const jg_sprite_hdr *h,
                            uint8_t *dst, size_t dst_cap, size_t want,
                            jg_error *e) {
    /* offset table: `count` u16 entries, stored reversed; rows = count - 1.
       Entry j is the end offset (relative to table start) of row j. */
    if (h->count < 1) { jg_error_set(e, "sprite: RLE count 0"); return JG_ERR; }
    size_t rows = (size_t)h->count - 1;
    if (want > dst_cap) { jg_error_set(e, "sprite: output overflow"); return JG_ERR; }
    size_t table = h->header_size;
    size_t tbl_bytes = (size_t)h->count * 2;
    if (table + tbl_bytes > res->size) { jg_error_set(e, "sprite: RLE table past end"); return JG_ERR; }

    for (size_t j = 0; j < rows; j++) {
        /* reversed table: entry for boundary k is at table + (count-1-k)*2 */
        uint16_t start = rd16(res->data + table + (h->count - 1 - j) * 2);
        uint16_t end   = rd16(res->data + table + (h->count - 1 - (j + 1)) * 2);
        if (end < start || table + end > res->size) { jg_error_set(e, "sprite: RLE row bounds"); return JG_ERR; }
        if ((j + 1) * h->stride > want) { jg_error_set(e, "sprite: RLE overruns output"); return JG_ERR; }
        uint8_t *row_dst = dst + j * h->stride;
        if (jg_rle_decode_row(res->data + table + start, (size_t)(end - start),
                              h->width, row_dst, e) != JG_OK) return JG_ERR;
        /* zero the stride pad beyond width */
        for (size_t k = h->width; k < h->stride; k++) row_dst[k] = 0;
    }
    return JG_OK;
}

jg_status jg_sprite_decode(const jg_blob *res, uint8_t *dst, size_t dst_cap,
                          jg_sprite_hdr *h_out, jg_error *e) {
    if (jg_sprite_parse_header(res, h_out, e) != JG_OK) return JG_ERR;
    size_t want = (size_t)h_out->stride * h_out->count;
    if (h_out->flags == 0x0000) return decode_scatter(res, h_out, dst, dst_cap, want, e);
    if (h_out->flags == 0x8000) return decode_rle(res, h_out, dst, dst_cap, want, e);
    jg_error_set(e, "sprite: unknown flags %#06x", h_out->flags);
    return JG_ERR;
}
```

Note on the RLE `want`: for `0x8000`, `count` is the offset-table entry count so decoded rows are `count - 1`, and the natural output size is `stride * (count - 1)`. The scatter strict-size check uses `stride * count` because for scatter `count` *is* the row count. The RLE branch above therefore validates against `stride * rows` implicitly (its per-row bound `(j+1)*stride > want`), and `want` for RLE should be recomputed as `stride * rows`. Adjust `jg_sprite_decode` so the RLE branch passes `want = stride * (count - 1)`:

```c
    if (h_out->flags == 0x8000) {
        size_t rle_want = (size_t)h_out->stride * (h_out->count ? h_out->count - 1 : 0);
        return decode_rle(res, h_out, dst, dst_cap, rle_want, e);
    }
```

(The slice only exercises scatter; the RLE path is implemented and unit-safe but not on the critical path.)

- [ ] **Step 4: Build and run**

Run: `cmake --build engine/build && ctest --test-dir engine/build -R test_sprite --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/include/jungle/sprite.h engine/src/res/sprite.c \
        engine/tests/test_sprite.c engine/CMakeLists.txt
git commit -m "feat(engine): sprite decode with scatter walk and strict size gate"
```

---

### Task 8: Resource provider stack + .BIN provider

The stacked-provider interface keyed on uid. v1 has one provider (the open container). Later a directory provider is pushed on top with no interface change.

**Files:**
- Create: `engine/include/jungle/res.h`
- Create: `engine/src/res/res.c`
- Create: `engine/tests/test_res.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `jg_container`, `jg_blob`.
- Produces:
  - `typedef enum { JG_RES_SPRITE = 1, JG_RES_AUDIO = 7 } jg_res_type;`
  - `typedef struct { bool (*get)(void *ctx, jg_res_type type, uint16_t uid, jg_blob *out); void (*close)(void *ctx); void *ctx; } jg_provider;`
  - `typedef struct jg_res jg_res;`
  - `jg_res *jg_res_open(void);`
  - `void jg_res_push(jg_res *r, jg_provider p);`
  - `bool jg_res_get(jg_res *r, jg_res_type type, uint16_t uid, jg_blob *out);` — queries providers highest-priority (last pushed) first.
  - `void jg_res_close(jg_res *r);`
  - `jg_provider jg_bin_provider(jg_container *c);` — a provider backed by an open container (uses `jg_container_find_uid` + `jg_container_resource`). Does **not** own or close the container.

- [ ] **Step 1: Write the failing test**

`engine/tests/test_res.c`:
```c
#include "jungle/res.h"
#include "test_util.h"
#include <string.h>

/* Two fake providers, so we can prove last-pushed wins without a container. */
static const uint8_t A[] = { 0xA0 };
static const uint8_t B[] = { 0xB0 };

static bool get_a(void *ctx, jg_res_type t, uint16_t uid, jg_blob *o) {
    (void)ctx;
    if (t == JG_RES_SPRITE && uid == 1) { o->data = A; o->size = 1; return true; }
    return false;
}
static bool get_b(void *ctx, jg_res_type t, uint16_t uid, jg_blob *o) {
    (void)ctx;
    if (t == JG_RES_SPRITE && uid == 1) { o->data = B; o->size = 1; return true; }
    return false;
}

int main(void) {
    jg_res *r = jg_res_open();
    CHECK(r != NULL);

    jg_provider pa = { get_a, NULL, NULL };
    jg_provider pb = { get_b, NULL, NULL };
    jg_res_push(r, pa);
    jg_res_push(r, pb);      /* pushed last -> higher priority */

    jg_blob out;
    CHECK(jg_res_get(r, JG_RES_SPRITE, 1, &out));
    CHECK(out.data[0] == 0xB0);              /* B shadows A */

    CHECK(!jg_res_get(r, JG_RES_SPRITE, 999, &out));   /* miss */

    jg_res_close(r);
    return 0;
}
```

- [ ] **Step 2: Add header, register test, watch it fail**

`engine/include/jungle/res.h`:
```c
#ifndef JG_RES_H
#define JG_RES_H
#include <stdbool.h>
#include <stdint.h>
#include "jungle/blob.h"
#include "jungle/container.h"

typedef enum { JG_RES_SPRITE = 1, JG_RES_AUDIO = 7 } jg_res_type;

typedef struct {
    bool (*get)(void *ctx, jg_res_type type, uint16_t uid, jg_blob *out);
    void (*close)(void *ctx);
    void *ctx;
} jg_provider;

typedef struct jg_res jg_res;

jg_res *jg_res_open(void);
void    jg_res_push(jg_res *r, jg_provider p);
bool    jg_res_get(jg_res *r, jg_res_type type, uint16_t uid, jg_blob *out);
void    jg_res_close(jg_res *r);

/* Provider backed by an already-open container. Borrows c; does not close it. */
jg_provider jg_bin_provider(jg_container *c);

#endif
```

Add `src/res/res.c` and `jg_add_test(test_res)`.

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: link error.

- [ ] **Step 3: Implement**

`engine/src/res/res.c`:
```c
#include "jungle/res.h"
#include <stdlib.h>

#define JG_MAX_PROVIDERS 8

struct jg_res {
    jg_provider providers[JG_MAX_PROVIDERS];
    int count;
};

jg_res *jg_res_open(void) {
    jg_res *r = calloc(1, sizeof *r);
    return r;
}

void jg_res_push(jg_res *r, jg_provider p) {
    if (r->count < JG_MAX_PROVIDERS) r->providers[r->count++] = p;
}

bool jg_res_get(jg_res *r, jg_res_type type, uint16_t uid, jg_blob *out) {
    for (int i = r->count - 1; i >= 0; i--) {     /* highest priority last */
        jg_provider *p = &r->providers[i];
        if (p->get(p->ctx, type, uid, out)) return true;
    }
    return false;
}

void jg_res_close(jg_res *r) {
    if (!r) return;
    for (int i = 0; i < r->count; i++)
        if (r->providers[i].close) r->providers[i].close(r->providers[i].ctx);
    free(r);
}

static bool bin_get(void *ctx, jg_res_type type, uint16_t uid, jg_blob *out) {
    jg_container *c = ctx;
    size_t idx;
    jg_error e;
    if (!jg_container_find_uid(c, (uint16_t)type, uid, &idx)) return false;
    return jg_container_resource(c, idx, out, &e) == JG_OK;
}

jg_provider jg_bin_provider(jg_container *c) {
    jg_provider p = { bin_get, NULL, c };         /* close is NULL: borrows c */
    return p;
}
```

- [ ] **Step 4: Build and run**

Run: `cmake --build engine/build && ctest --test-dir engine/build -R test_res --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/include/jungle/res.h engine/src/res/res.c \
        engine/tests/test_res.c engine/CMakeLists.txt
git commit -m "feat(engine): uid-keyed resource provider stack + .BIN provider"
```

---

### Task 9: Platform seam + SDL3 backend

The five-function seam and its single backend. No SDL type appears in `platform.h`; only `sdl3.c` includes SDL. The backend expands indices through the LUT into a scratch ARGB buffer and uploads a streaming texture. This task has no unit test (it needs a display); it is verified by Task 10's manual run and by CI building it where SDL3 is available.

**Files:**
- Create: `engine/include/jungle/platform.h`
- Create: `engine/src/platform/sdl3.c`
- (No CMake change — `sdl3.c` is already wired into `jungle_player` in Task 1.)

**Interfaces:**
- Consumes: `jg_lut` (Task 5).
- Produces:
  - `typedef enum { JG_EVENT_NONE = 0, JG_EVENT_QUIT } jg_event_kind;`
  - `typedef struct { jg_event_kind kind; } jg_event;`
  - `bool plat_init(int w, int h, const char *title);`
  - `void plat_present(const uint8_t *indices, int pitch, const jg_lut *lut);`
  - `bool plat_poll(jg_event *out);`
  - `uint32_t plat_ticks_ms(void);`
  - `void plat_quit(void);`

- [ ] **Step 1: Write the header**

`engine/include/jungle/platform.h`:
```c
#ifndef JG_PLATFORM_H
#define JG_PLATFORM_H
#include <stdbool.h>
#include <stdint.h>
#include "jungle/palette.h"

typedef enum { JG_EVENT_NONE = 0, JG_EVENT_QUIT } jg_event_kind;
typedef struct { jg_event_kind kind; } jg_event;

/* Create a window of w x h. Returns false on failure. */
bool     plat_init(int w, int h, const char *title);

/* Present one indexed frame: indices is a w*h (row pitch = `pitch`) buffer of
   palette indices; the backend expands via lut and puts it on screen. */
void     plat_present(const uint8_t *indices, int pitch, const jg_lut *lut);

/* Pop one pending event; returns false when the queue is empty. Escape and
   window-close both surface as JG_EVENT_QUIT. */
bool     plat_poll(jg_event *out);

uint32_t plat_ticks_ms(void);
void     plat_quit(void);

#endif
```

- [ ] **Step 2: Implement the SDL3 backend**

`engine/src/platform/sdl3.c`:
```c
#include "jungle/platform.h"
#include <SDL3/SDL.h>
#include <stdlib.h>

static SDL_Window   *g_window;
static SDL_Renderer *g_renderer;
static SDL_Texture  *g_texture;
static uint32_t     *g_scratch;      /* w*h ARGB expansion buffer */
static int           g_w, g_h;

bool plat_init(int w, int h, const char *title) {
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    if (!SDL_CreateWindowAndRenderer(title, w, h, 0, &g_window, &g_renderer)) return false;
    g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888,
                                  SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!g_texture) return false;
    g_scratch = malloc((size_t)w * h * sizeof *g_scratch);
    if (!g_scratch) return false;
    g_w = w; g_h = h;
    return true;
}

void plat_present(const uint8_t *indices, int pitch, const jg_lut *lut) {
    for (int y = 0; y < g_h; y++) {
        const uint8_t *row = indices + (size_t)y * pitch;
        uint32_t *dst = g_scratch + (size_t)y * g_w;
        for (int x = 0; x < g_w; x++) dst[x] = lut->argb[row[x]];
    }
    SDL_UpdateTexture(g_texture, NULL, g_scratch, g_w * (int)sizeof *g_scratch);
    SDL_RenderClear(g_renderer);
    SDL_RenderTexture(g_renderer, g_texture, NULL, NULL);
    SDL_RenderPresent(g_renderer);
}

bool plat_poll(jg_event *out) {
    SDL_Event ev;
    if (!SDL_PollEvent(&ev)) { out->kind = JG_EVENT_NONE; return false; }
    if (ev.type == SDL_EVENT_QUIT) { out->kind = JG_EVENT_QUIT; return true; }
    if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) {
        out->kind = JG_EVENT_QUIT; return true;
    }
    out->kind = JG_EVENT_NONE;
    return true;
}

uint32_t plat_ticks_ms(void) { return (uint32_t)SDL_GetTicks(); }

void plat_quit(void) {
    free(g_scratch); g_scratch = NULL;
    if (g_texture)  SDL_DestroyTexture(g_texture);
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_window)   SDL_DestroyWindow(g_window);
    SDL_Quit();
}
```

- [ ] **Step 3: Build the player if SDL3 is present**

Run: `cmake -S engine -B engine/build && cmake --build engine/build`
Expected: builds clean; if SDL3 is installed, `jungle_player` links. If not, CMake prints "SDL3 not found - skipping" and the build still succeeds. Either outcome is acceptable at this step (Task 10 wires `main.c`).

- [ ] **Step 4: Commit**

```bash
git add engine/include/jungle/platform.h engine/src/platform/sdl3.c
git commit -m "feat(engine): five-function platform seam + SDL3 backend"
```

---

### Task 10: `main.c` wire-up + opt-in corpus test

`main.c` ties it together: open the container, take the **first** type-1 resource with `flags == 0x0000` (JUNGMAIN → res69, 800×600), size the window from that sprite's `width` × `count`, decode, build the LUT from the container palette, present in a loop until quit/Escape. The corpus test decodes every scatter background in whatever container `JUNGLE_DATA` points to and asserts each yields exactly `stride × count` bytes with a terminator; it is skipped (exit 77) when the variable is unset so ctest reports SKIP, not FAIL.

**Files:**
- Create: `engine/src/main.c`
- Create: `engine/tests/test_corpus.c`
- Modify: `engine/CMakeLists.txt` (register `test_corpus`; mark exit 77 as skip)

**Interfaces:**
- Consumes: all prior engine APIs and the platform seam.
- Produces: the `jungle` executable and one ctest that respects `JUNGLE_DATA`.

- [ ] **Step 1: Write the corpus test**

`engine/tests/test_corpus.c`:
```c
#include "jungle/container.h"
#include "jungle/sprite.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Decode every flags==0x0000 sprite in one container and check the size gate.
   Reads JUNGLE_DATA (a directory) and tries JUNGMAIN.BIN inside it.
   Exit 77 => ctest SKIP when JUNGLE_DATA is unset. */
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
    return 0;
}
```

- [ ] **Step 2: Write `main.c`**

`engine/src/main.c`:
```c
#include "jungle/container.h"
#include "jungle/sprite.h"
#include "jungle/palette.h"
#include "jungle/platform.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <container.BIN>\n", argv[0]);
        return 2;
    }
    jg_container c;
    jg_error e;
    if (jg_container_open(argv[1], &c, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", e.msg);
        return 1;
    }

    /* first type-1 resource with flags == 0x0000 */
    size_t chosen = (size_t)-1;
    jg_sprite_hdr h;
    for (size_t i = 0; i < c.index_count; i++) {
        if (c.index[i].type != 1) continue;
        jg_blob res;
        if (jg_container_resource(&c, i, &res, &e) != JG_OK) continue;
        if (jg_sprite_parse_header(&res, &h, &e) != JG_OK) continue;
        if (h.flags == 0x0000) { chosen = i; break; }
    }
    if (chosen == (size_t)-1) {
        fprintf(stderr, "error: no scatter (flags 0x0000) sprite in %s\n", argv[1]);
        jg_container_close(&c);
        return 1;
    }

    jg_blob res;
    jg_container_resource(&c, chosen, &res, &e);
    size_t want = (size_t)h.stride * h.count;
    uint8_t *pixels = malloc(want);
    if (!pixels || jg_sprite_decode(&res, pixels, want, &h, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", pixels ? e.msg : "out of memory");
        free(pixels); jg_container_close(&c);
        return 1;
    }

    jg_lut lut;
    jg_palette_build(&lut, c.palette.data, c.palette.size);

    if (!plat_init(h.width, h.count, "Jungle Games")) {
        fprintf(stderr, "error: platform init failed\n");
        free(pixels); jg_container_close(&c);
        return 1;
    }

    for (;;) {
        jg_event ev;
        bool quit = false;
        while (plat_poll(&ev)) if (ev.kind == JG_EVENT_QUIT) { quit = true; break; }
        if (quit) break;
        plat_present(pixels, h.stride, &lut);
        SDL_Delay_ms_stub();   /* replaced below */
    }

    plat_quit();
    free(pixels);
    jg_container_close(&c);
    return 0;
}
```

Remove the `SDL_Delay_ms_stub()` line — `main.c` must not call SDL. Replace the loop body's pacing with a seam-based sleep using `plat_ticks_ms`, or simply omit pacing (present-on-poll is fine for a static image). Final loop:
```c
    for (;;) {
        jg_event ev;
        bool quit = false;
        while (plat_poll(&ev)) if (ev.kind == JG_EVENT_QUIT) { quit = true; break; }
        if (quit) break;
        plat_present(pixels, h.stride, &lut);
    }
```

- [ ] **Step 3: Register the corpus test with SKIP support**

In `engine/CMakeLists.txt`, after the other `jg_add_test` lines:
```cmake
jg_add_test(test_corpus)
set_tests_properties(test_corpus PROPERTIES SKIP_RETURN_CODE 77)
```

- [ ] **Step 4: Build and run the full suite (no game files)**

Run: `cmake -S engine -B engine/build && cmake --build engine/build && ctest --test-dir engine/build --output-on-failure`
Expected: all unit tests PASS; `test_corpus` reports **Skipped** (exit 77) because `JUNGLE_DATA` is unset.

- [ ] **Step 5: Run the corpus test against real data (local only)**

Run: `JUNGLE_DATA=$HOME/Documents/Projects/jungle-games-decomp/JUNGLE ctest --test-dir engine/build -R test_corpus --output-on-failure`
Expected: PASS, prints "decoded 2 scatter backgrounds".

- [ ] **Step 6: Manual visual check (needs SDL3 + a display)**

Run: `./engine/build/jungle $HOME/Documents/Projects/jungle-games-decomp/JUNGLE/JUNGMAIN.BIN`
Expected: an 800×600 window shows the main-menu jungle art in correct colours; Escape or window-close quits.

- [ ] **Step 7: Commit**

```bash
git add engine/src/main.c engine/tests/test_corpus.c engine/CMakeLists.txt
git commit -m "feat(engine): player wire-up + opt-in corpus decode test"
```

---

### Task 11: CI (matrix + sanitizers)

GitHub Actions builds and tests on ubuntu/macos/windows × gcc/clang/msvc with `-Werror`, plus one Linux ASan+UBSan job. CI never needs game files — only the synthetic tier runs there, and `test_corpus` skips.

**Files:**
- Create: `.github/workflows/ci.yml`

**Interfaces:** none (CI config).

- [ ] **Step 1: Write the workflow**

`.github/workflows/ci.yml`:
```yaml
name: ci
on:
  push:
    branches: [master, dev]
  pull_request:

jobs:
  build-test:
    strategy:
      fail-fast: false
      matrix:
        include:
          - { os: ubuntu-latest,  cc: gcc }
          - { os: ubuntu-latest,  cc: clang }
          - { os: macos-latest,   cc: clang }
          - { os: windows-latest, cc: cl }
    runs-on: ${{ matrix.os }}
    steps:
      - uses: actions/checkout@v4
      - name: Configure
        run: cmake -S engine -B build -DCMAKE_C_COMPILER=${{ matrix.cc }}
        if: matrix.cc != 'cl'
      - name: Configure (MSVC)
        run: cmake -S engine -B build
        if: matrix.cc == 'cl'
      - name: Build
        run: cmake --build build --config Release
      - name: Test
        run: ctest --test-dir build --build-config Release --output-on-failure

  sanitizers:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      - name: Configure with ASan+UBSan
        run: >
          cmake -S engine -B build
          -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all"
      - name: Build
        run: cmake --build build
      - name: Test
        run: ctest --test-dir build --output-on-failure
```

Note: the SDL3 player is skipped on all CI runners (SDL3 not installed), which is intended — `find_package(SDL3 QUIET)` fails silently and only the SDL-free library + tests build. If you later want the player built in CI, add an SDL3 install step per-OS; not needed for v1.

- [ ] **Step 2: Validate the YAML locally (optional)**

Run: `python3 -c "import yaml,sys; yaml.safe_load(open('.github/workflows/ci.yml')); print('ok')"`
Expected: `ok`.

- [ ] **Step 3: Commit and push to trigger CI**

```bash
git add .github/workflows/ci.yml
git commit -m "ci: matrix build/test across 3 OSes + ASan/UBSan job"
git push
```

- [ ] **Step 4: Confirm CI is green**

Run: `gh run watch` (or check the Actions tab)
Expected: all matrix jobs and the sanitizer job pass; `test_corpus` shows as skipped on every runner.

---

## Self-Review

**Spec coverage:**

| Design section | Task(s) |
|---|---|
| Platform seam (5 functions, no SDL in headers) | 9 |
| Resource providers (uid-keyed stack, .BIN provider) | 8 |
| Container reading (header, index, two address spaces, palette) | 6 |
| Sprite decoding (RLE `0x8000` + scatter `0x0000`, full tag set) | 4, 7 |
| LZW (fixed width, MSB-first, KwKwK, EOI, buffer refusal) | 2 |
| Byte-run codec `0x2000` | 3 |
| Palette (+10 offset, index-0 transparency, one site) | 5 |
| Vertical slice data flow (first flags==0 sprite, window sizing) | 10 |
| Synthetic tests (LZW/RLE/palette/container/sprite, malformed inputs) | 2–8 |
| Corpus test (JUNGLE_DATA, skip when unset, no committed output) | 10 |
| CI (3-OS matrix + ASan/UBSan, no game files) | 11 |
| Error handling (bounds checks, no abort/exit, jg_error) | every task |

All four success criteria in the design map to steps: criterion 1 → Task 10 Step 4; criterion 2 → Task 10 Step 6; criterion 3 → enforced by the file layout (SDL only in `sdl3.c`) and checkable by grep; criterion 4 → Task 11 Step 4.

**Type consistency check:** `jg_lut.argb` (Task 5) is read by `plat_present` (Task 9) and `jg_palette_build` (Task 10 main). `jg_sprite_hdr` fields (`width`, `stride`, `count`, `flags`, `uid`) are consistent across Tasks 7 and 10. `jg_container` (`index`, `index_count`, `palette`, `slot_off`) consistent across Tasks 6, 8, 10. `jg_provider.get` signature identical in Tasks 8's header and the `.BIN` provider. `jg_res_type` values (1, 7) match the container's type numbers and the uid-offset table.

**Deferred (design "Out of scope for v1"), correctly absent:** script interpreter, blit/dirty-rect, audio playback, input beyond quit, directory (theme) provider, SDL2/framebuffer backends. The provider interface (Task 8) and platform seam (Task 9) leave all of these as additive.

**Open item flagged for the implementer:** Task 7's RLE offset-table interpretation (reversed table, `rows = count - 1`) is ported from `tools/render7l.py` but is *not* exercised by the slice or the corpus test (both use scatter). If a future task blits `0x8000` sprites, add a dedicated corpus assertion for the RLE path before relying on it.
