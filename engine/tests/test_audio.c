#include "jungle/audio.h"
#include "jungle/container.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Unit tests for the mixer (synthetic sources, no content needed) plus the
   corpus decode: JUNGBUGD.BIN's first type-7 resource must still decode and
   must agree with the streaming path the mixer uses. The corpus half skips
   with exit 77 when JUNGLE_DATA is unset; the unit half always runs. */

static void put16(uint8_t *p, int16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((uint16_t)v >> 8);
}

static jg_audio_src make_src(const uint8_t *data, size_t len, uint16_t bits,
                             bool coded, int16_t priority, bool forced) {
    jg_audio_src s;
    memset(&s, 0, sizeof s);
    s.data = data;
    s.len = len;
    s.bits = bits;
    s.coded = coded;
    s.priority = priority;
    s.forced = forced;
    return s;
}

/* 16-bit sources pass through the mix unchanged, and volume scales by
   (sample * volume) / 255. */
static int test_width16_and_volume(void) {
    uint8_t raw[8];
    put16(raw + 0, 1000);
    put16(raw + 2, -1000);
    put16(raw + 4, 32767);
    put16(raw + 6, -32768);

    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src src = make_src(raw, sizeof raw, 16, false, 10, false);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0);
    CHECK(!jg_mixer_playing(&m, v));       /* open does not start */
    CHECK(jg_mixer_start(&m, v));
    CHECK(jg_mixer_playing(&m, v));

    int16_t out[4];
    CHECK(jg_mixer_mix(&m, out, 4) == 4);
    CHECK(out[0] == 1000);
    CHECK(out[1] == -1000);
    CHECK(out[2] == 32767);
    CHECK(out[3] == -32768);
    CHECK(!jg_mixer_playing(&m, v));       /* source exhausted */

    /* Past the end the mix keeps its timeline: silence, not a short read. */
    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    jg_mixer_set_volume(&m, v, 0);
    CHECK(jg_mixer_mix(&m, out, 2) == 2);
    CHECK(out[0] == 0 && out[1] == 0);

    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    jg_mixer_set_volume(&m, v, 128);
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == (1000 * 128) / 255);
    return 0;
}

/* 8-bit PCM is unsigned with a 0x80 bias (JUNGA01's converter does
   `eax -= 0x8000` on the zero-extended byte). */
static int test_width8_conversion(void) {
    const uint8_t raw[4] = { 0x80, 0xFF, 0x00, 0x81 };
    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src src = make_src(raw, sizeof raw, 8, false, 0, false);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0);
    CHECK(jg_mixer_start(&m, v));

    int16_t out[4];
    CHECK(jg_mixer_mix(&m, out, 4) == 4);
    CHECK(out[0] == 0);
    CHECK(out[1] == 32512);                /* (0xFF - 0x80) << 8 */
    CHECK(out[2] == -32768);               /* (0x00 - 0x80) << 8 */
    CHECK(out[3] == 256);

    /* A trailing odd byte cannot form a sample. */
    jg_audio_src odd = make_src(raw, 3, 8, false, 0, false);
    unsigned w = jg_mixer_open(&m, &odd);
    CHECK(w != 0);
    CHECK(jg_mixer_start(&m, w));
    CHECK(jg_mixer_mix(&m, out, 4) == 4);
    CHECK(out[2] == -32768 && out[3] == 0);   /* third sample, then silence */
    return 0;
}

/* Voices sum, and the sum saturates at the 16-bit rails rather than wrapping. */
static int test_mix_sum_saturation(void) {
    uint8_t a[4], b[4], c[8];
    put16(a + 0, 1000); put16(a + 2, 30000);
    put16(b + 0, 2000); put16(b + 2, 30000);
    for (size_t i = 0; i < 4; i++)
        put16(c + i * 2, i == 0 ? -30000 : (i == 1 ? -30000 : 0));

    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src sa = make_src(a, sizeof a, 16, false, 10, false);
    jg_audio_src sb = make_src(b, sizeof b, 16, false, 20, false);
    jg_audio_src sc = make_src(c, sizeof c, 16, false, 30, false);
    unsigned va = jg_mixer_open(&m, &sa);
    unsigned vb = jg_mixer_open(&m, &sb);
    unsigned vc = jg_mixer_open(&m, &sc);
    CHECK(va && vb && vc && va != vb && vb != vc);
    CHECK(jg_mixer_start(&m, va));
    CHECK(jg_mixer_start(&m, vb));

    int16_t out[4];
    CHECK(jg_mixer_mix(&m, out, 2) == 2);
    CHECK(out[0] == 3000);
    CHECK(out[1] == 32767);                /* 60000 clamps */
    CHECK(!jg_mixer_playing(&m, va));
    CHECK(!jg_mixer_playing(&m, vb));

    /* Two negatives saturate low. vc is open but was never started, and no
       other voice is playing, so the mixer yields no frames at all. */
    CHECK(jg_mixer_mix(&m, out, 1) == 0);

    jg_audio_src sd = make_src(c, 2, 16, false, 40, false);
    unsigned vd = jg_mixer_open(&m, &sd);
    CHECK(vd != 0);
    CHECK(jg_mixer_start(&m, vc));
    CHECK(jg_mixer_start(&m, vd));
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == -32768);               /* -60000 clamps */

    jg_mixer_stop_all(&m);
    CHECK(jg_mixer_mix(&m, out, 4) == 0);  /* nothing playing -> no data */
    return 0;
}

/* A_025's pause/resume halves (waveOutPause / waveOutRestart): pausing stops
   the mix but keeps the position and the decoder state, resuming continues
   where it left off, and neither goes through the priority gate. */
static int test_pause_resume(void) {
    uint8_t raw[8];
    put16(raw + 0, 100);
    put16(raw + 2, 200);
    put16(raw + 4, 300);
    put16(raw + 6, 400);

    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src src = make_src(raw, sizeof raw, 16, false, 0, false);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0);
    CHECK(jg_mixer_start(&m, v));

    int16_t out[4];
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == 100);

    jg_mixer_pause(&m, v);
    CHECK(!jg_mixer_playing(&m, v));
    CHECK(jg_mixer_mix(&m, out, 4) == 0);      /* paused: nothing to mix */
    CHECK(jg_mixer_resume(&m, v));
    CHECK(jg_mixer_mix(&m, out, 3) == 3);
    CHECK(out[0] == 200 && out[1] == 300 && out[2] == 400);
    CHECK(!jg_mixer_playing(&m, v));           /* played out */
    CHECK(!jg_mixer_resume(&m, v));            /* nothing queued any more */

    /* A paused voice still holds its channel and its priority, so a
       lower-priority start is still refused while it is queued. */
    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    jg_mixer_pause(&m, v);
    jg_audio_src neg = make_src(raw, sizeof raw, 16, false, -1, false);
    unsigned w = jg_mixer_open(&m, &neg);
    CHECK(w != 0);
    CHECK(!jg_mixer_start(&m, w));

    jg_mixer_stop(&m, v);
    CHECK(jg_mixer_start(&m, w));              /* device idle again */
    return 0;
}

/* JUNGA01 0x4032: chan+0x7B override, else idle device, else the playing
   priority must not outrank the new one. Negative priorities always yield. */
static int test_priority_gate(void) {
    uint8_t buf[8];
    for (size_t i = 0; i < 4; i++) put16(buf + i * 2, 100);

    jg_mixer m;
    jg_mixer_init(&m);

    /* An idle device takes even a -1: nothing is playing to outrank. */
    jg_audio_src neg = make_src(buf, sizeof buf, 16, false, -1, false);
    unsigned v0 = jg_mixer_open(&m, &neg);
    CHECK(v0 != 0);
    CHECK(jg_mixer_start(&m, v0));
    jg_mixer_stop_all(&m);

    jg_audio_src low = make_src(buf, sizeof buf, 16, false, 10, false);
    unsigned v1 = jg_mixer_open(&m, &low);
    CHECK(v1 != 0);
    CHECK(jg_mixer_start(&m, v1));         /* device idle: starts */

    jg_audio_src high = make_src(buf, sizeof buf, 16, false, 20, false);
    unsigned v2 = jg_mixer_open(&m, &high);
    CHECK(v2 != 0);
    CHECK(jg_mixer_start(&m, v2));         /* 10 <= 20 */
    CHECK(jg_mixer_playing(&m, v2));

    jg_audio_src lower = make_src(buf, sizeof buf, 16, false, 5, false);
    unsigned v3 = jg_mixer_open(&m, &lower);
    CHECK(v3 != 0);
    CHECK(!jg_mixer_start(&m, v3));        /* 20 <= 5 is false */
    CHECK(!jg_mixer_playing(&m, v3));

    jg_audio_src equal = make_src(buf, sizeof buf, 16, false, 20, false);
    unsigned v4 = jg_mixer_open(&m, &equal);
    CHECK(v4 != 0);
    CHECK(jg_mixer_start(&m, v4));         /* 20 <= 20 */

    unsigned v5 = jg_mixer_open(&m, &neg);
    CHECK(v5 != 0);
    CHECK(!jg_mixer_start(&m, v5));        /* -1 yields to the playing 20 */

    jg_audio_src forced = make_src(buf, sizeof buf, 16, false, -5, true);
    unsigned v6 = jg_mixer_open(&m, &forced);
    CHECK(v6 != 0);
    CHECK(jg_mixer_start(&m, v6));         /* chan+0x7B override */

    /* A chan+0x7B override start leaves the remembered priority alone
       (JUNGA01 0x3BEE), so the playing 20 still outranks -1 even after the
       forced voice goes away. */
    jg_mixer_stop(&m, v6);
    jg_mixer_stop(&m, v4);
    jg_mixer_stop(&m, v2);
    CHECK(jg_mixer_playing(&m, v1));
    CHECK(!jg_mixer_start(&m, v5));

    /* With the device idle, even a -1 starts. */
    jg_mixer_stop(&m, v1);
    CHECK(jg_mixer_start(&m, v5));
    CHECK(jg_mixer_playing(&m, v5));
    return 0;
}

/* Stop frees the voice; a stopped voice contributes nothing and no longer
   holds a channel. */
static int test_stop(void) {
    uint8_t raw[4];
    put16(raw + 0, 5000);
    put16(raw + 2, 5000);

    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src src = make_src(raw, sizeof raw, 16, false, 0, false);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0);
    CHECK(jg_mixer_start(&m, v));
    int16_t out[4];
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == 5000);

    jg_mixer_stop(&m, v);
    CHECK(!jg_mixer_playing(&m, v));
    CHECK(jg_mixer_mix(&m, out, 1) == 0);

    /* The channel is reusable, and JG_MIX_CHANNELS voices can coexist. */
    uint8_t many[JG_MIX_CHANNELS * 2];
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++)
        put16(many + i * 2, (int16_t)(i + 1));
    unsigned voices[JG_MIX_CHANNELS];
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++) {
        jg_audio_src s = make_src(many + i * 2, 2, 16, false, 0, false);
        voices[i] = jg_mixer_open(&m, &s);
        CHECK(voices[i] != 0);
        CHECK(jg_mixer_start(&m, voices[i]));
    }
    CHECK(jg_mixer_open(&m, &src) == 0);   /* all channels hold unstopped voices */
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == (int16_t)((JG_MIX_CHANNELS * (JG_MIX_CHANNELS + 1)) / 2));
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++)
        jg_mixer_stop(&m, voices[i]);
    return 0;
}

/* Rewind restores the stream position, and for a coded source it zeroes the
   decoder state (chan+0x5C), so the second pass decodes identically. */
static int test_rewind(void) {
    uint8_t raw[8];
    put16(raw + 0, 11);
    put16(raw + 2, 22);
    put16(raw + 4, 33);
    put16(raw + 6, 44);

    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src src = make_src(raw, sizeof raw, 16, false, 0, false);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0);
    CHECK(jg_mixer_start(&m, v));
    int16_t first[4], out[4];
    CHECK(jg_mixer_mix(&m, first, 4) == 4);
    CHECK(!jg_mixer_playing(&m, v));

    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    CHECK(jg_mixer_mix(&m, out, 4) == 4);
    CHECK(memcmp(first, out, sizeof first) == 0);
    CHECK(first[0] == 11 && first[3] == 44);

    /* Halfway rewind: the tail of pass 1 becomes the head of pass 2. */
    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    CHECK(jg_mixer_mix(&m, out, 2) == 2);
    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    CHECK(jg_mixer_mix(&m, out, 2) == 2);
    CHECK(out[0] == 11 && out[1] == 22);
    return 0;
}

/* A coded source streams the same samples jg_audio_decode produces in bulk,
   and rewind makes the stream reproducible (chan+0x5C reset, not a restart
   from a stale predictor). */
static int test_coded_stream(void) {
    const uint8_t payload[4] = { 0x12, 0xF3, 0x47, 0xA9 };
    uint8_t res[28 + sizeof payload];
    memset(res, 0, sizeof res);
    res[0] = (uint8_t)sizeof payload;      /* payload_len */
    res[6] = 1;                            /* coded */
    res[8] = 0; res[9] = 0;                /* priority 0 */
    put16(res + 0x0C, 1);                  /* WAVE_FORMAT_PCM */
    put16(res + 0x0E, 1);                  /* mono */
    put16(res + 0x18, 2);                  /* block align */
    put16(res + 0x1A, 16);                 /* bits */
    memcpy(res + 28, payload, sizeof payload);

    jg_blob b = { res, sizeof res };
    jg_audio_hdr h;
    int16_t *ref = NULL;
    size_t ref_len = 0;
    jg_error e;
    CHECK(jg_audio_decode(&b, &ref, &ref_len, &h, &e) == JG_OK);
    CHECK(h.coded == 1);
    CHECK(ref_len == sizeof payload * 2 * sizeof(int16_t));

    jg_audio_src src;
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_OK);
    CHECK(src.coded);
    CHECK(src.bits == 16);
    CHECK(src.len == sizeof payload);
    CHECK(src.data == res + 28);

    jg_mixer m;
    jg_mixer_init(&m);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0);
    CHECK(jg_mixer_start(&m, v));

    size_t frames = ref_len / sizeof(int16_t);
    int16_t *streamed = malloc(ref_len);
    CHECK(streamed != NULL);
    CHECK(jg_mixer_mix(&m, streamed, frames) == frames);
    CHECK(memcmp(ref, streamed, ref_len) == 0);
    CHECK(!jg_mixer_playing(&m, v));

    /* The decoder state is zeroed on rewind, so pass 2 matches pass 1. */
    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    memset(streamed, 0, ref_len);
    CHECK(jg_mixer_mix(&m, streamed, 3) == 3);
    jg_mixer_rewind(&m, v);
    CHECK(jg_mixer_start(&m, v));
    CHECK(jg_mixer_mix(&m, streamed, 3) == 3);
    CHECK(memcmp(ref, streamed, 3 * sizeof(int16_t)) == 0);

    free(streamed);
    free(ref);
    return 0;
}

/* Every shipped type-7 resource must convert to a mixer source -- the same
   628/628 census tools/audio7l.py decodes. */
static int source_corpus(const char *dir) {
    static const char *const names[] = {
        "JUNGLE.BIN", "JUNGMAIN.BIN", "JUNGBUGD.BIN", "JUNGBURP.BIN",
        "JUNGHIPP.BIN", "JUNGPINB.BIN", "JUNGSHOT.BIN",
        "JUNGINT1.BIN", "JUNGINT2.BIN", "JUNGCRED.BIN", "JUNGOPTS.BIN",
        "JUNGPRTY.BIN", "JUNGSCOR.BIN",
    };
    size_t ok = 0, bad = 0;
    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, names[k]);
        jg_container c;
        jg_error e;
        if (jg_container_open(path, &c, &e) != JG_OK) continue;
        for (size_t i = 0; i < c.index_count; i++) {
            if (c.index[i].type != 7) continue;
            jg_blob b;
            jg_audio_hdr h;
            jg_audio_src src;
            if (jg_container_resource(&c, i, &b, &e) != JG_OK) { bad++; continue; }
            if (jg_audio_source(&b, &src, &h, &e) == JG_OK) ok++;
            else { bad++; fprintf(stderr, "%s res %zu: %s\n", names[k], i, e.msg); }
        }
        jg_container_close(&c);
    }
    CHECK(ok == 628);
    CHECK(bad == 0);
    printf("audio: %zu type-7 sources accepted, %zu rejected\n", ok, bad);
    return 0;
}

/* fcn.00002D16's field mapping: hdr+5 (the high flag byte) both overrides the
   gate and suppresses hdr+8 as the priority. */
static int test_source_fields(void) {
    uint8_t res[28 + 4];
    jg_audio_hdr h;
    jg_audio_src src;
    jg_blob b = { res, sizeof res };
    jg_error e;

    memset(res, 0, sizeof res);
    res[0] = 4;
    put16(res + 0x04, 0x0001);             /* hdr+4 = 1, hdr+5 = 0 */
    put16(res + 0x08, -1);
    put16(res + 0x0C, 1);
    put16(res + 0x0E, 1);
    put16(res + 0x1A, 16);
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_OK);
    CHECK(!src.forced);
    CHECK(src.priority == -1);
    CHECK(!src.coded);

    put16(res + 0x04, 0x0100);             /* hdr+5 = 1: gate override */
    put16(res + 0x08, 9000);
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_OK);
    CHECK(src.forced);
    CHECK(src.priority == 0);

    put16(res + 0x04, 0x0101);
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_OK);
    CHECK(src.forced && src.priority == 0);

    put16(res + 0x04, 0x0000);
    put16(res + 0x08, 100);
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_OK);
    CHECK(!src.forced && src.priority == 100);

    /* Unsupported source formats are rejected, not guessed at. */
    put16(res + 0x0E, 2);                  /* stereo */
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_ERR);
    put16(res + 0x0E, 1);
    put16(res + 0x1A, 12);                 /* 12-bit */
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_ERR);
    put16(res + 0x1A, 8);                  /* an 8-bit source is fine */
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_OK);
    CHECK(src.bits == 8);

    /* ... but an 8-bit *coded* stream has no defined decode. */
    put16(res + 0x06, 1);                  /* coded */
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_ERR);
    put16(res + 0x1A, 16);
    CHECK(jg_audio_source(&b, &src, &h, &e) == JG_OK);
    CHECK(src.coded && src.bits == 16);
    return 0;
}

/* A_011's slot contract: 8 opened-but-unstarted voices fill the mixer, so the
   9th open is refused (never silently re-pointed); a voice that reaches its
   end frees its slot for reuse. */
static int test_slot_lifecycle(void) {
    const uint8_t pcm[8] = { 0x10, 0, 0x20, 0, 0x30, 0, 0x40, 0 };
    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src src = make_src(pcm, sizeof pcm, 16, false, 0, false);

    unsigned v[JG_MIX_CHANNELS];
    for (unsigned i = 0; i < JG_MIX_CHANNELS; i++) {
        v[i] = jg_mixer_open(&m, &src);
        CHECK(v[i] == i + 1);
    }
    CHECK(jg_mixer_open(&m, &src) == 0);   /* all owed to unstarted voices */

    CHECK(jg_mixer_start(&m, v[0]));
    int16_t out[8];
    CHECK(jg_mixer_mix(&m, out, 8) == 8);  /* 4 samples, then silence */
    CHECK(!jg_mixer_playing(&m, v[0]));
    CHECK(out[0] == 0x10 && out[3] == 0x40);

    unsigned nv = jg_mixer_open(&m, &src);
    CHECK(nv != 0);                        /* the finished slot was recycled */
    CHECK(jg_mixer_start(&m, nv));
    return 0;
}

/* Starting an already-queued voice re-activates it without rewinding (A_029's
   select+start path); position and decoder state survive the pause. */
static int test_start_resumes(void) {
    const uint8_t pcm[8] = { 0x10, 0, 0x20, 0, 0x30, 0, 0x40, 0 };
    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src src = make_src(pcm, sizeof pcm, 16, false, 0, false);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0 && jg_mixer_start(&m, v));

    int16_t out[1];
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == 0x10);

    jg_mixer_pause(&m, v);
    CHECK(jg_mixer_mix(&m, out, 1) == 0);
    CHECK(jg_mixer_start(&m, v));          /* not a rewind */
    CHECK(jg_mixer_playing(&m, v));
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == 0x20);                 /* continued, did not restart */
    return 0;
}

/* Two voices mix; pausing one leaves the other audible. */
static int test_two_voice_pause(void) {
    const uint8_t a[4] = { 0x10, 0, 0x11, 0 };
    const uint8_t b[4] = { 0x20, 0, 0x21, 0 };
    jg_mixer m;
    jg_mixer_init(&m);
    jg_audio_src sa = make_src(a, sizeof a, 16, false, 0, false);
    jg_audio_src sb = make_src(b, sizeof b, 16, false, 0, false);
    unsigned va = jg_mixer_open(&m, &sa);
    unsigned vb = jg_mixer_open(&m, &sb);
    CHECK(va != 0 && vb != 0 && va != vb);
    CHECK(jg_mixer_start(&m, va));
    CHECK(jg_mixer_start(&m, vb));

    int16_t out[1];
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == 0x30);

    jg_mixer_pause(&m, va);
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == 0x21);                 /* b's second sample only */
    CHECK(jg_mixer_resume(&m, va));
    CHECK(jg_mixer_mix(&m, out, 1) == 1);
    CHECK(out[0] == 0x11);                 /* a's second sample; b finished */
    return 0;
}

/* Corpus: the first type-7 resource in JUNGBUGD.BIN still bulk-decodes, and
   the mixer's streaming path reproduces it sample for sample. */
static int corpus(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_container c;
    jg_error e;
    if (jg_container_open(path, &c, &e) != JG_OK) {
        fprintf(stderr, "open failed: %s\n", e.msg);
        return 1;
    }

    size_t chosen = (size_t)-1;
    for (size_t i = 0; i < c.index_count; i++)
        if (c.index[i].type == 7) { chosen = i; break; }
    CHECK(chosen != (size_t)-1);

    jg_blob res;
    CHECK(jg_container_resource(&c, chosen, &res, &e) == JG_OK);

    jg_audio_hdr h;
    int16_t *pcm = NULL;
    size_t pcm_len = 0;
    CHECK(jg_audio_decode(&res, &pcm, &pcm_len, &h, &e) == JG_OK);

    CHECK(h.format == 1);
    CHECK(h.channels == 1);
    CHECK(h.rate == 22050);
    CHECK(h.bits == 16);
    CHECK(h.coded == 1);
    CHECK(pcm_len > 0);

    /* Streaming equivalence over the whole resource, in mix blocks. */
    jg_audio_src src;
    CHECK(jg_audio_source(&res, &src, &h, &e) == JG_OK);
    jg_mixer m;
    jg_mixer_init(&m);
    unsigned v = jg_mixer_open(&m, &src);
    CHECK(v != 0);
    CHECK(jg_mixer_start(&m, v));

    size_t frames = pcm_len / sizeof(int16_t);
    int16_t *streamed = malloc(pcm_len);
    CHECK(streamed != NULL);
    size_t done = 0;
    while (done < frames) {
        size_t want = frames - done;
        if (want > 512) want = 512;
        CHECK(jg_mixer_mix(&m, streamed + done, want) == want);
        done += want;
    }
    CHECK(memcmp(pcm, streamed, pcm_len) == 0);
    CHECK(!jg_mixer_playing(&m, v));

    free(streamed);
    free(pcm);
    jg_container_close(&c);
    printf("audio: decoded %zu bytes of PCM from res %zu (uid %u, priority %d)\n",
           pcm_len, chosen, h.uid, h.param);
    return 0;
}

int main(void) {
    if (test_width16_and_volume() != 0) return 1;
    if (test_width8_conversion() != 0) return 1;
    if (test_mix_sum_saturation() != 0) return 1;
    if (test_priority_gate() != 0) return 1;
    if (test_pause_resume() != 0) return 1;
    if (test_stop() != 0) return 1;
    if (test_rewind() != 0) return 1;
    if (test_coded_stream() != 0) return 1;
    if (test_source_fields() != 0) return 1;
    if (test_slot_lifecycle() != 0) return 1;
    if (test_start_resumes() != 0) return 1;
    if (test_two_voice_pause() != 0) return 1;

    const char *dir = getenv("JUNGLE_DATA");
    if (!dir || !dir[0]) { fprintf(stderr, "JUNGLE_DATA unset; skipping\n"); return 77; }
    if (corpus(dir) != 0) return 1;
    return source_corpus(dir);
}
