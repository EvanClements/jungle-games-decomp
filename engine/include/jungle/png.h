#ifndef JG_PNG_H
#define JG_PNG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

/* Reads exactly the PNGs `tools/assets7l.py export` writes: bit depth 8,
   colour type 3 (palette), no interlacing, one image. The stored byte per
   pixel is the game's palette *index*, which is the whole point of the
   archival format -- the remap table and the palette fade both operate on
   indices, so a rewrite that kept only RGB could not reproduce them. `tRNS`
   and the PLTE contents are for viewers; the caller already has the palette
   in the manifest.

   Anything else (truecolour, 16-bit, interlaced, Adam7) is rejected with an
   error rather than half-decoded. */

/* Build support: without zlib the decoder is a stub that always fails. Callers
   that can live without converted assets (every test that does not ask for
   them) do not have to care; only jg_assets_open reports it. */
bool jg_png_supported(void);

typedef struct {
    uint16_t width, height;
    uint8_t *indices;    /* width*height bytes, row-major, top-down */
    size_t   count;      /* width*height */
} jg_png;

/* Decode `n` bytes of PNG in memory. JG_OK and *out filled, or JG_ERR with `e`
   set. `out->indices` is malloc'd; free it with jg_png_free. */
jg_status jg_png_decode(const uint8_t *png, size_t n, jg_png *out, jg_error *e);
void      jg_png_free(jg_png *p);

#endif
