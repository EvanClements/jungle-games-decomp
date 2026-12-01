#include "jungle/scene.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Corpus test: needs the shipped .BIN containers. Reads JUNGLE_DATA (a
   directory). Exit 77 => ctest SKIP when JUNGLE_DATA is unset. */

static int test_jungmain(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);

    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    jg_runtime *rt = jg_scene_runtime(s);
    /* The main script's prologue sets these; the IF at +0x0083 takes the
       true arm (v13a7 is 0 and v000c is builtin 140 -> 0, so 0 <= 53). */
    CHECK(jg_runtime_var_get(rt, 0x13A7) == 1);
    CHECK(jg_runtime_var_get(rt, 0x138A) == 1);

    /* Script-function calls now resolve: the main script calls resource 62
       and 55 (fn handle = resource index). Resource 62 sets v0001 = 63, so
       its presence proves the call chain executed the callee bodies. */
    CHECK(jg_scene_script_calls(s) >= 2);
    CHECK(jg_runtime_var_get(rt, 0x0001) == 63);

    jg_scene_close(s);
    return 0;
}

static int test_slot3_inits(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);

    jg_runtime *rt = jg_scene_runtime(s);
    /* First slot-3 pair in JUNGBUGD.BIN is {uid 1621, init 200}. */
    CHECK(jg_runtime_var_get(rt, 1621) == 200);

    /* The scene still has a runnable main script. */
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    jg_scene_close(s);
    return 0;
}

int main(void) {
    const char *dir = getenv("JUNGLE_DATA");
    if (!dir || !dir[0]) { fprintf(stderr, "JUNGLE_DATA unset; skipping\n"); return 77; }

    if (test_jungmain(dir)) return 1;
    if (test_slot3_inits(dir)) return 1;
    printf("scene: main script + slot-3 inits ok\n");
    return 0;
}
