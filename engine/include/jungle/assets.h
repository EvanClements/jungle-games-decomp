#ifndef JG_ASSETS_H
#define JG_ASSETS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "jungle/audio.h"
#include "jungle/blob.h"
#include "jungle/error.h"
#include "jungle/sprite.h"

/* Converted assets: the `manifest.json` + paletted PNGs that
   `tools/assets7l.py export FILE.BIN OUTDIR` writes (findings/... "Archival
   format"). This is the rewrite's way off the shipped `.BIN` for media: the
   sprite pixels and the palette come from the open formats, while the script
   layer (types 9/13/14/15/16) still comes from the container -- that is the
   next leg, not this one.

   The manifest is the contract. Every sprite entry carries the header fields a
   PNG cannot: resource index, uid, width, destination stride, row count, hot
   spot and flags. The PNG carries the palette *indices* pixel for pixel.

   The type-7 sounds are the other half: the export writes their *decoded* PCM
   as WAV, and `jg_assets_sound` turns one into the same `jg_audio_src` the
   container path builds -- only uncoded, because the WAV is already PCM. The
   decoded buffer is cached in the set (lazily, per sound) and must outlive the
   mixer voice that streams it, which is why the set has to be non-const here.

   A set is opened once and shared; lookups are by container resource index,
   which is what the scene asks for. */

typedef struct jg_assets jg_assets;

/* Open DIR/manifest.json and index its sprite entries. Fails (with a reason)
   when the file is missing or malformed, when a sprite entry lacks a field the
   decoder needs, or when the build has no zlib (jg_png_supported()). */
jg_assets *jg_assets_open(const char *dir, jg_error *e);
void       jg_assets_close(jg_assets *a);

/* Number of sprite entries, and the resource index of entry i (for tests and
   diagnostics). */
size_t     jg_assets_sprite_count(const jg_assets *a);
bool       jg_assets_sprite_res(const jg_assets *a, size_t i, size_t *res);

/* True when the set has a sprite for container resource `res`. */
bool       jg_assets_has_sprite(const jg_assets *a, size_t res);

/* Fill the sprite header exactly as jg_sprite_parse_header would for the same
   resource (width, stride, count, flags, hot spot, uid). Returns false when the
   set has no such sprite; `h` is then untouched. */
bool       jg_assets_sprite_header(const jg_assets *a, size_t res,
                                   jg_sprite_hdr *h);

/* Decode the sprite for `res` into DST as `stride * count` bytes, top-down
   display order (the same layout jg_sprite_decode produces), zero-padding each
   row beyond `width`. Fills *h with the header. JG_ERR when the sprite is
   absent, `dst_cap` is short, or the PNG does not decode. */
jg_status  jg_assets_sprite_decode(const jg_assets *a, size_t res,
                                   uint8_t *dst, size_t dst_cap,
                                   jg_sprite_hdr *h, jg_error *e);

/* Resource index whose media header carries `uid`, for type 1 (sprites) and
   type 7 (sounds) -- the same lookup `jg_container_find_uid` does on the shipped
   container, served here from the manifest's `uid` fields. This is what lets a
   script pack (which has no media payloads, so no media headers) still resolve
   a uid to an index. */
bool       jg_assets_find_uid(const jg_assets *a, uint16_t type, uint16_t uid,
                              size_t *res);

/* True when the set has a sound for container resource `res` (type 7). */
bool       jg_assets_has_sound(const jg_assets *a, size_t res);

/* Build the mixer source for a type-7 resource from its exported WAV, plus the
   header fields WAV cannot carry (uid, flags, authored priority). `src->data`
   points into the set's PCM cache, so it stays valid until the set is closed:
   exactly the contract jg_audio_source gives for a container payload. */
jg_status  jg_assets_sound(jg_assets *a, size_t res, jg_audio_src *src,
                           jg_audio_hdr *h, jg_error *e);

/* The container palette the export copied, as 4 bytes per entry (R,G,B,0) --
   the layout jg_palette_build consumes. NULL when the manifest has none. */
const jg_blob *jg_assets_palette(const jg_assets *a);

#endif
