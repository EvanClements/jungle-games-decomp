#include "jungle/audio.h"
#include <stdlib.h>
#include <string.h>

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Standard IMA/DVI ADPCM step table (89 entries). */
static const int32_t IMA_STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37,
    41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173,
    190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
    16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
static const int8_t IMA_INDEX_ADJ[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static int32_t ima_delta(int32_t step, int32_t magnitude) {
    int32_t d = step >> 3;
    if (magnitude & 1) d += step >> 2;
    if (magnitude & 2) d += step >> 1;
    if (magnitude & 4) d += step;
    return d;
}

void jg_ima_reset(jg_ima_state *st) {
    st->pred = 0;
    st->index = 0;
}

/* One nibble through JUNGA01's decoder loop (file offset 0x4590): the delta is
   looked up by step and magnitude, applied with the nibble's sign bit, clamped
   *before* the index moves, and the index advances by the pre-multiplied
   *8 adjustment and clamps to [0, 0x2C0]. */
int16_t jg_ima_sample(jg_ima_state *st, uint8_t nibble) {
    int32_t step = IMA_STEP[st->index / 8];
    int32_t d = ima_delta(step, nibble & 7);
    st->pred += (nibble & 8) ? -d : d;
    if (st->pred > 32767) st->pred = 32767;
    else if (st->pred < -32768) st->pred = -32768;

    int32_t index = (int32_t)st->index + IMA_INDEX_ADJ[nibble & 7] * 8;
    if (index < 0) index = 0;
    else if (index > 0x2C0) index = 0x2C0;
    st->index = (uint16_t)index;
    return (int16_t)st->pred;
}

jg_status jg_audio_parse_header(const jg_blob *res, jg_audio_hdr *h,
                                jg_blob *payload, jg_error *e) {
    if (res->size < 28) {
        jg_error_set(e, "audio: resource shorter than 28-byte header");
        return JG_ERR;
    }
    h->payload_len = rd32(res->data + 0x00);
    h->flags       = rd16(res->data + 0x04);
    h->coded       = rd16(res->data + 0x06);
    h->param       = (int16_t)rd16(res->data + 0x08);
    h->uid         = rd16(res->data + 0x0A);
    h->format      = rd16(res->data + 0x0C);
    h->channels    = rd16(res->data + 0x0E);
    h->rate        = rd32(res->data + 0x10);
    h->avg_bytes   = rd32(res->data + 0x14);
    h->align       = rd16(res->data + 0x18);
    h->bits        = rd16(res->data + 0x1A);

    if (28 + (size_t)h->payload_len > res->size) {
        jg_error_set(e, "audio: payload length overruns resource");
        return JG_ERR;
    }
    payload->data = res->data + 28;
    payload->size = h->payload_len;
    return JG_OK;
}

jg_status jg_audio_decode(const jg_blob *res, int16_t **pcm, size_t *pcm_len,
                          jg_audio_hdr *h, jg_error *e) {
    jg_blob payload;
    if (jg_audio_parse_header(res, h, &payload, e) != JG_OK)
        return JG_ERR;
    if (h->format != 1 || h->bits != 16 || h->channels != 1) {
        jg_error_set(e, "audio: unsupported format (%u ch, %u bit)",
                     h->channels, h->bits);
        return JG_ERR;
    }

    size_t samples = h->coded ? payload.size * 2 : payload.size / 2;
    int16_t *out = malloc((samples ? samples : 1) * sizeof *out);
    if (!out) { jg_error_set(e, "audio: out of memory"); return JG_ERR; }

    if (h->coded) {
        jg_ima_state st;
        jg_ima_reset(&st);
        size_t o = 0;
        for (size_t i = 0; i < payload.size; i++) {
            out[o++] = jg_ima_sample(&st, (uint8_t)(payload.data[i] & 0xF));
            out[o++] = jg_ima_sample(&st, (uint8_t)(payload.data[i] >> 4));
        }
        samples = o;
    } else {
        memcpy(out, payload.data, payload.size);
    }

    *pcm = out;
    *pcm_len = samples * sizeof *out;
    return JG_OK;
}

jg_status jg_audio_source(const jg_blob *res, jg_audio_src *src,
                          jg_audio_hdr *h, jg_error *e) {
    jg_blob payload;
    if (jg_audio_parse_header(res, h, &payload, e) != JG_OK)
        return JG_ERR;
    if (h->format != 1 || h->channels != 1 ||
        (h->bits != 8 && h->bits != 16)) {
        jg_error_set(e, "audio: unsupported source format (%u ch, %u bit)",
                     h->channels, h->bits);
        return JG_ERR;
    }
    if (payload.size == 0) {
        jg_error_set(e, "audio: empty payload");
        return JG_ERR;
    }
    /* The original's IMA kernel is a 16-bit path; an 8-bit coded source has
       no decoded ordering (all 628 shipped resources are coded 16-bit), so
       reject it rather than invent a re-quantisation law. */
    if (h->coded && h->bits != 16) {
        jg_error_set(e, "audio: 8-bit coded stream has no defined decode");
        return JG_ERR;
    }

    src->data = payload.data;
    src->len = payload.size;
    src->bits = h->bits;
    src->coded = h->coded != 0;
    /* fcn.00002D16: hdr+5 (the high flag byte) sets chan+0x7B, the gate
       override, and also forces chan+0x72 to 0 instead of hdr+8. 400 of the
       628 shipped resources carry a priority, 10 of them negative. */
    src->forced = (h->flags >> 8) != 0;
    src->priority = src->forced ? 0 : h->param;
    return JG_OK;
}
