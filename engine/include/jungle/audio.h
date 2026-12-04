#ifndef JG_AUDIO_H
#define JG_AUDIO_H
#include <stdbool.h>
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
   copies the raw payload. Bulk reference decoder -- the mixer streams the
   same payload through jg_ima_sample instead of materialising it. */
jg_status jg_audio_decode(const jg_blob *res, int16_t **pcm, size_t *pcm_len,
                          jg_audio_hdr *h, jg_error *e);

/* The mixer source one type-7 resource becomes -- A_011's data argument plus
   the channel fields fcn.00002D16 derives from the header. `data` points into
   `res`, so the resource must outlive the voice. */
typedef struct {
    const uint8_t *data;     /* payload bytes (after the 28-byte header) */
    size_t         len;      /* payload byte count */
    uint16_t       bits;     /* sample width: 8 (unsigned, 0x80 bias) or 16 */
    bool           coded;    /* chan+0x7F: 4-bit IMA ADPCM payload */
    bool           forced;   /* chan+0x7B: start regardless of priority */
    int16_t        priority; /* chan+0x72 */
} jg_audio_src;

/* Build the mixer source for a type-7 resource. The priority chain is
   hdr+8 -> chan+0x72 with fcn.00002D16's quirk: the second flag byte gates
   both the gate override (chan+0x7B = hdr+5 != 0) and the priority, which is
   forced to 0 when that byte is set. */
jg_status jg_audio_source(const jg_blob *res, jg_audio_src *src,
                          jg_audio_hdr *h, jg_error *e);

/* --- 4-bit IMA/DVI ADPCM ------------------------------------------------ */

/* Streaming decoder state -- JUNGA01 chan+0x5C, the mono half (pred_L, idx_L;
   the stereo half at +0x62 is unused by this title). `index` is the delta
   table's word offset 0..0x2C0 (89 steps x 8), not the step number, exactly
   as JUNGA01's DS:0x770 table is pre-multiplied. Zeroed on rewind. */
typedef struct {
    int32_t  pred;
    uint16_t index;
} jg_ima_state;

void    jg_ima_reset(jg_ima_state *st);
int16_t jg_ima_sample(jg_ima_state *st, uint8_t nibble);

/* --- multi-channel mixer ------------------------------------------------ */

/* JUNGA01 mixes every voice into one device format; DS:0x106, the format the
   game requests, is 22050 Hz mono 16-bit. The voice count is a port design
   cap (the original's ring depth is not decoded); 8 covers the shipped
   content's concurrent sounds. */
#define JG_MIX_RATE     22050u
#define JG_MIX_CHANNELS 8

typedef struct {
    jg_audio_src src;
    size_t       pos;      /* byte offset into src.data */
    uint8_t      nibble;   /* 0 = low nibble next, 1 = high (coded only) */
    uint8_t      volume;   /* 0..255; 255 = unity */
    bool         queued;   /* started and not stopped: device+0x0C != 0 */
    bool         active;   /* producing samples right now (not paused) */
    bool         finished; /* played to its end; the slot may be recycled */
    jg_ima_state ima;      /* chan+0x5C */
} jg_mix_channel;

typedef struct {
    jg_mix_channel ch[JG_MIX_CHANNELS];
    int16_t        device_priority;   /* device+0x40 */
    uint8_t        device_busy;       /* device+0x0C != 0: a voice is playing */
} jg_mixer;

void     jg_mixer_init(jg_mixer *m);

/* A_011: allocate a voice for `src` and return its handle (1..N), or 0 when
   every channel is still owed to a source that has neither finished nor been
   stopped. Only a finished/stopped slot is recycled -- an opened but
   never-started voice is never silently re-pointed. Rejects a malformed
   source (no data, width other than 8/16, or an 8-bit coded stream, which
   the original's coded path does not define). No priority gate here -- that
   is jg_mixer_start (JUNGA01 0x4032). */
unsigned jg_mixer_open(jg_mixer *m, const jg_audio_src *src);

/* Start a voice through JUNGA01 0x4032 (the path tag 0x08 / A_029 takes). The
   gate is `chan+0x7B || device+0x0C == 0 || device+0x40 <= chan+0x72`, so a
   lower-priority voice is refused while a higher-priority one is queued (and
   the negative priorities -1/-5 always yield). Returns false when the gate
   refuses or the voice has no samples left; a refused voice stays open and
   unqueued, so it is silent -- exactly like a channel whose headers were
   never queued. Starting an already-queued voice re-activates it (the gate is
   not re-checked), which is how A_029's select+start resumes a paused channel;
   A_025's operand remains the explicit jg_mixer_pause/jg_mixer_resume pair. */
bool     jg_mixer_start(jg_mixer *m, unsigned voice);

/* A_025's two halves, i.e. waveOutPause/waveOutRestart on the active channel.
   Pausing keeps the position and the decoder state, resuming continues from
   there, and neither goes through the priority gate. */
void     jg_mixer_pause(jg_mixer *m, unsigned voice);
bool     jg_mixer_resume(jg_mixer *m, unsigned voice);

/* A_012: stop and free the voice. */
void     jg_mixer_stop(jg_mixer *m, unsigned voice);

/* A_008: stop/reset the audio context -- every voice stops. */
void     jg_mixer_stop_all(jg_mixer *m);

/* Rewind to the first byte and zero the decoder state (chan+0x5C), so a coded
   stream decodes identically the second time. */
void     jg_mixer_rewind(jg_mixer *m, unsigned voice);

/* A_026-shaped volume: 0..255, applied per sample as (s * volume) / 255.
   The scaling law is an assumption: no shipped tag/builtin maps A_026 yet
   (TODO.md P1), so only 255 (unity) is exercised by content. */
void     jg_mixer_set_volume(jg_mixer *m, unsigned voice, uint8_t volume);

bool     jg_mixer_playing(const jg_mixer *m, unsigned voice);

/* Sum every active (unstarted or paused voices are skipped) voice into `dst`
   (22050 Hz mono 16-bit). Always writes `frames` frames -- silence once the
   voices run out, so the output stream keeps its timeline -- and returns
   `frames`. Returns 0 when no voice was active, so an idle scene produces no
   data at all. Voice end is detected when the last sample is mixed, up to the
   caller's lookahead before the device finishes it (documented divergence). */
size_t   jg_mixer_mix(jg_mixer *m, int16_t *dst, size_t frames);

#endif
