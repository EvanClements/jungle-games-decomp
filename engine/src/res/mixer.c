#include "jungle/audio.h"
#include <string.h>

/* The mixer is JUNGA01's playback core with the Windows side removed: N
   voices summed into the one device format the game requests (DS:0x106 =
   22050 Hz mono 16-bit) instead of a waveOut ring. The voice lifecycle keeps
   the original's separate operations:

     jg_mixer_open    A_011  -- allocate a channel for a streaming source
     jg_mixer_start   0x4032 -- the playback-priority gate (from A_029)
     jg_mixer_pause   A_025(0) -- waveOutPause on the active channel
     jg_mixer_resume  A_025(1) -- waveOutRestart, no gate
     jg_mixer_stop    A_012  -- stop/free the voice
     jg_mixer_rewind  0x337A -- back to byte 0 with chan+0x5C zeroed

   Source conversion is the format-converter's job in the original (kernels
   at 0x2361/0x2446; it recognises exactly two source widths, 8 and 16 bit):
   16-bit PCM is signed, 8-bit PCM is unsigned with a 0x80 bias. */

#define MIX_END INT32_MIN   /* no sample left in this voice */

static jg_mix_channel *voice_at(jg_mixer *m, unsigned voice) {
    if (voice == 0 || voice > JG_MIX_CHANNELS) return NULL;
    return &m->ch[voice - 1];
}

static const jg_mix_channel *voice_at_const(const jg_mixer *m, unsigned voice) {
    if (voice == 0 || voice > JG_MIX_CHANNELS) return NULL;
    return &m->ch[voice - 1];
}

/* device+0x0C / device+0x40 follow the voices: the device is busy while any
   voice is queued (a paused voice still holds its queues). Clearing the
   priority when the last voice ends is an assumption -- A_040 is an explicit
   "clear +0x40" export, so the original may only clear on command; this is
   documented in TODO.md's divergence list and only observable after a forced
   start followed by a lower-priority one. */
static void device_refresh(jg_mixer *m) {
    bool busy = false;
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++)
        if (m->ch[i].queued) busy = true;
    m->device_busy = busy ? 1 : 0;
    if (!busy) m->device_priority = 0;
}

/* True once the voice has no sample left. A voice that just produced its last
   sample counts as finished immediately, so a caller can poll
   jg_mixer_playing after each block. */
static bool voice_at_end(const jg_mix_channel *c) {
    if (c->src.coded) return c->pos >= c->src.len;
    size_t step = c->src.bits == 16 ? 2 : 1;
    return c->pos + step > c->src.len;
}

/* Next sample of one voice, already in 16-bit signed form; MIX_END once the
   source is exhausted. Coded voices consume one nibble per sample (low first,
   two per byte) through chan+0x5C, so a rewind is exactly a decoder reset. */
static int32_t voice_next(jg_mix_channel *c) {
    int32_t sample;
    if (c->src.coded) {
        if (c->pos >= c->src.len) return MIX_END;
        uint8_t byte = c->src.data[c->pos];
        uint8_t nibble = c->nibble ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0xF);
        if (c->nibble) { c->nibble = 0; c->pos++; }
        else             c->nibble = 1;
        sample = jg_ima_sample(&c->ima, nibble);
    } else {
        size_t step = c->src.bits == 16 ? 2 : 1;
        if (c->pos + step > c->src.len) return MIX_END;
        if (step == 2) {
            sample = (int16_t)(c->src.data[c->pos] |
                               (c->src.data[c->pos + 1] << 8));
        } else {
            sample = ((int32_t)c->src.data[c->pos] - 0x80) * 256;
        }
        c->pos += step;
    }
    /* Coded streams are 16-bit only: jg_audio_source rejects 8-bit coded
       headers, and jg_mixer_open rejects them for hand-built sources. */
    return sample;
}

void jg_mixer_init(jg_mixer *m) {
    memset(m, 0, sizeof *m);
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++)
        m->ch[i].volume = 255;
}

unsigned jg_mixer_open(jg_mixer *m, const jg_audio_src *src) {
    if (!m || !src || !src->data || src->len == 0) return 0;
    if (src->bits != 8 && src->bits != 16) return 0;
    if (src->coded && src->bits != 16) return 0;   /* no defined coded-8 law */

    unsigned pick = 0;
    for (unsigned i = 0; i < JG_MIX_CHANNELS && !pick; i++)
        if (m->ch[i].src.data == NULL) pick = i + 1;
    for (unsigned i = 0; i < JG_MIX_CHANNELS && !pick; i++)
        if (m->ch[i].finished) pick = i + 1;   /* played out or stopped */
    if (!pick) return 0;

    jg_mix_channel *c = &m->ch[pick - 1];
    memset(c, 0, sizeof *c);                  /* also zeroes chan+0x5C */
    c->src = *src;
    c->volume = 255;
    c->finished = false;
    return pick;
}

bool jg_mixer_start(jg_mixer *m, unsigned voice) {
    jg_mix_channel *c = voice_at(m, voice);
    if (!c || !c->src.data || voice_at_end(c)) return false;
    if (c->queued) {                          /* A_029 again: re-activate */
        c->active = true;
        return true;
    }

    /* JUNGA01 0x4032: chan+0x7B != 0 || device+0x0C == 0 ||
       device+0x40 <= chan+0x72. A negative priority therefore always yields
       to anything already queued. */
    if (!(c->src.forced || !m->device_busy ||
          m->device_priority <= c->src.priority))
        return false;

    c->queued = true;
    c->active = true;
    m->device_busy = 1;
    /* 0x3BEE: the device only remembers a priority from a normal start, not
       from a chan+0x7B override. */
    if (!c->src.forced) m->device_priority = c->src.priority;
    return true;
}

void jg_mixer_pause(jg_mixer *m, unsigned voice) {
    jg_mix_channel *c = voice_at(m, voice);
    if (c && c->queued) c->active = false;
}

bool jg_mixer_resume(jg_mixer *m, unsigned voice) {
    jg_mix_channel *c = voice_at(m, voice);
    if (!c || !c->queued || c->active || voice_at_end(c)) return false;
    c->active = true;                         /* A_025(1): waveOutRestart */
    return true;
}

void jg_mixer_stop(jg_mixer *m, unsigned voice) {
    jg_mix_channel *c = voice_at(m, voice);
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->volume = 255;
    c->finished = true;                       /* recyclable, but src.data NULL */
    device_refresh(m);
}

void jg_mixer_stop_all(jg_mixer *m) {
    if (!m) return;
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++) {
        memset(&m->ch[i], 0, sizeof m->ch[i]);
        m->ch[i].volume = 255;
    }
    m->device_busy = 0;
    m->device_priority = 0;
}

void jg_mixer_rewind(jg_mixer *m, unsigned voice) {
    jg_mix_channel *c = voice_at(m, voice);
    if (!c || !c->src.data) return;
    c->pos = 0;
    c->nibble = 0;
    jg_ima_reset(&c->ima);                    /* chan+0x5C (0x30E5 / 0x337A) */
}

void jg_mixer_set_volume(jg_mixer *m, unsigned voice, uint8_t volume) {
    jg_mix_channel *c = voice_at(m, voice);
    if (c) c->volume = volume;
}

bool jg_mixer_playing(const jg_mixer *m, unsigned voice) {
    const jg_mix_channel *c = m ? voice_at_const(m, voice) : NULL;
    return c && c->active;
}

size_t jg_mixer_mix(jg_mixer *m, int16_t *dst, size_t frames) {
    if (!m || !dst || frames == 0) return 0;
    bool any = false;
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++)
        if (m->ch[i].active) any = true;
    if (!any) return 0;

    for (size_t f = 0; f < frames; f++) {
        int32_t acc = 0;
        for (unsigned i = 0; i < JG_MIX_CHANNELS; i++) {
            jg_mix_channel *c = &m->ch[i];
            if (!c->active) continue;
            int32_t sample = voice_next(c);
            if (sample == MIX_END) {
                c->active = false; c->queued = false; c->finished = true;
                continue;
            }
            acc += (sample * (int32_t)c->volume) / 255;
            if (voice_at_end(c)) {
                c->active = false; c->queued = false; c->finished = true;
            }
        }
        if (acc > 32767) acc = 32767;
        else if (acc < -32768) acc = -32768;
        dst[f] = (int16_t)acc;
    }
    device_refresh(m);
    return frames;
}
