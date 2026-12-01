#ifndef JG_AUDIO_H
#define JG_AUDIO_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/blob.h"
#include "jungle/error.h"

/* Type-7 audio resource (28-byte header + 4-bit IMA/DVI ADPCM payload),
   matching JUNGA01's decoder at file offset 0x4590. See tools/audio7l.py. */

typedef struct {
    uint32_t payload_len;   /* bytes of payload (resource size - 28) */
    uint16_t flags;
    uint16_t coded;         /* 1 = ADPCM-coded, else raw PCM */
    int16_t  param;         /* authored parameter (priority/etc.) */
    uint16_t uid;           /* serial/sound id */
    uint16_t format;        /* WAVEFORMAT tag, 1 = PCM (decoded) */
    uint16_t channels;      /* 1 */
    uint32_t rate;          /* samples/sec (22050) */
    uint32_t avg_bytes;     /* (44100) */
    uint16_t align;         /* (2) */
    uint16_t bits;          /* (16) */
} jg_audio_hdr;

/* Parse the 28-byte header. On success `payload` points into `res`. */
jg_status jg_audio_parse_header(const jg_blob *res, jg_audio_hdr *h,
                                jg_blob *payload, jg_error *e);

/* Decode a type-7 resource to 16-bit signed mono PCM. Allocates *pcm (caller
   frees); *pcm_len is the byte length. Decodes ADPCM when h->coded, else
   copies the raw payload. */
jg_status jg_audio_decode(const jg_blob *res, int16_t **pcm, size_t *pcm_len,
                          jg_audio_hdr *h, jg_error *e);

#endif
