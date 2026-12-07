/* jg_dump_audio — dump type-7 audio from a scene, for the converted-asset gate.

   Usage:
     jg_dump_audio <scene.BIN> [--assets DIR] --out DIR

   For every type-7 resource in the container it writes `<res>.pcm` (16-bit
   signed mono) into --out and prints one line per sound:

     res=<n> uid=<hex> flags=<n> param=<n> rate=<n> bits=<n> coded=<0|1> bytes=<n>

   With --assets the samples come from the converted manifest's WAVs instead of
   the container's ADPCM payload (which is decoded through jg_audio_decode, the
   bulk reference decoder). tests/assets_gate.py runs it both ways and requires
   the PCM files and the metadata lines to be identical -- the audio half of
   "the converted assets are what the engine plays".

   Exit 0 on success, 1 on an I/O or decode error, 2 on a usage error. */

#include "jungle/assets.h"
#include "jungle/audio.h"
#include "jungle/container.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(const char *argv0) {
    fprintf(stderr, "usage: %s <scene.BIN> [--assets DIR] --out DIR\n", argv0);
}

int main(int argc, char **argv) {
    const char *path = NULL, *outdir = NULL, *assets_dir = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *val = NULL;
        if (!strncmp(a, "--", 2)) {
            const char *eq = strchr(a, '=');
            if (eq) val = eq + 1;
        }
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(argv[0]); return 0; }
        else if (a[0] != '-') { path = a; continue; }
        else if (!strncmp(a, "--out", 5)) {
            if (val) outdir = val;
            else if (i + 1 < argc) outdir = argv[++i];
            else { usage(argv[0]); return 2; }
        } else if (!strncmp(a, "--assets", 8)) {
            if (val) assets_dir = val;
            else if (i + 1 < argc) assets_dir = argv[++i];
            else { usage(argv[0]); return 2; }
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (!path || !outdir) { usage(argv[0]); return 2; }

    jg_error e;
    jg_container c;
    if (jg_container_open(path, &c, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", e.msg);
        return 1;
    }
    jg_assets *assets = NULL;
    if (assets_dir) {
        assets = jg_assets_open(assets_dir, &e);
        if (!assets) {
            fprintf(stderr, "error: %s\n", e.msg);
            jg_container_close(&c);
            return 1;
        }
    }

    int failures = 0, dumped = 0;
    for (size_t i = 0; i < c.index_count; i++) {
        if (c.index[i].type != 7) continue;
        const uint8_t *pcm = NULL;
        size_t bytes = 0;
        jg_audio_hdr h;
        int16_t *owned = NULL;

        if (assets) {
            jg_audio_src src;
            if (jg_assets_sound(assets, i, &src, &h, &e) != JG_OK) {
                fprintf(stderr, "error: res %zu: %s\n", i, e.msg);
                failures++;
                continue;
            }
            pcm = src.data;
            bytes = src.len;
        } else {
            jg_blob res;
            if (jg_container_resource(&c, i, &res, &e) != JG_OK ||
                jg_audio_decode(&res, &owned, &bytes, &h, &e) != JG_OK) {
                fprintf(stderr, "error: res %zu: %s\n", i, e.msg);
                failures++;
                continue;
            }
            pcm = (const uint8_t *)owned;
        }

        char file[1024];
        snprintf(file, sizeof file, "%s/%04zu.pcm", outdir, i);
        FILE *f = fopen(file, "wb");
        if (!f || fwrite(pcm, 1, bytes, f) != bytes) {
            fprintf(stderr, "error: cannot write %s\n", file);
            if (f) fclose(f);
            free(owned);
            failures++;
            continue;
        }
        fclose(f);
        printf("res=%zu uid=%04x flags=%u param=%d rate=%u bits=%u coded=%u "
               "bytes=%zu\n", i, h.uid, h.flags, (int)h.param, h.rate,
               h.bits, h.coded, bytes);
        free(owned);
        dumped++;
    }
    jg_assets_close(assets);
    jg_container_close(&c);
    fprintf(stderr, "dumped %d sound(s)\n", dumped);
    return failures ? 1 : 0;
}
