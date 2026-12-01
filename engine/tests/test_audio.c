#include "jungle/audio.h"
#include "jungle/container.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Corpus test: decodes the first type-7 audio resource in JUNGBUGD.BIN.
   Reads JUNGLE_DATA (a directory). Exit 77 => ctest SKIP when unset. */
int main(void) {
    const char *dir = getenv("JUNGLE_DATA");
    if (!dir || !dir[0]) { fprintf(stderr, "JUNGLE_DATA unset; skipping\n"); return 77; }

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

    free(pcm);
    jg_container_close(&c);
    printf("audio: decoded %zu bytes of PCM from res %zu (uid %u)\n",
           pcm_len, chosen, h.uid);
    return 0;
}
