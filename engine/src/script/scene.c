#include "jungle/scene.h"
#include <stdlib.h>

struct jg_scene {
    jg_container container;
    jg_runtime   *runtime;
};

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

jg_scene *jg_scene_open(const char *path, jg_error *e) {
    jg_scene *s = calloc(1, sizeof *s);
    if (!s) { jg_error_set(e, "scene: out of memory"); return NULL; }

    if (jg_container_open(path, &s->container, e) != JG_OK) {
        free(s);
        return NULL;
    }

    jg_runtime_ops ops;
    /* No ops for now: the interpreter runs control flow, variable writes and
       builtins; effect records (sprite/audio/window) are no-ops until the
       player wires them up. */
    ops.effect = NULL;
    ops.builtin = NULL;
    ops.compare = NULL;
    ops.ctx = NULL;

    s->runtime = jg_runtime_create(&ops);
    if (!s->runtime) {
        jg_container_close(&s->container);
        free(s);
        jg_error_set(e, "scene: out of memory");
        return NULL;
    }

    if (jg_scene_load_inits(s, e) != JG_OK) {
        jg_scene_close(s);
        return NULL;
    }
    return s;
}

void jg_scene_close(jg_scene *s) {
    if (!s) return;
    jg_runtime_destroy(s->runtime);
    jg_container_close(&s->container);
    free(s);
}

jg_container *jg_scene_container(jg_scene *s) { return &s->container; }
jg_runtime  *jg_scene_runtime(jg_scene *s)  { return s->runtime; }

jg_status jg_scene_load_inits(jg_scene *s, jg_error *e) {
    uint32_t off = s->container.slot_off[3];
    uint32_t size = s->container.slot_size[3];
    if (size == 0) return JG_OK;
    if (size % 4 != 0 || (size_t)off + size > s->container.size) {
        jg_error_set(e, "scene: slot 3 out of range or misaligned");
        return JG_ERR;
    }
    const uint8_t *p = s->container.data + off;
    for (uint32_t i = 0; i < size; i += 4) {
        uint16_t uid  = rd16(p + i);
        uint16_t init = rd16(p + i + 2);
        jg_runtime_var_set(s->runtime, uid, (int16_t)init);
    }
    return JG_OK;
}

bool jg_scene_find_script(const jg_scene *s, uint32_t slot5_off,
                          size_t *index_out) {
    const jg_container *c = &s->container;
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type == 14 && c->index[i].off == slot5_off) {
            if (index_out) *index_out = i;
            return true;
        }
    }
    return false;
}

jg_status jg_scene_run_main(jg_scene *s, int32_t *retval, jg_error *e) {
    size_t index;
    if (!jg_scene_find_script(s, 0, &index)) {
        jg_error_set(e, "scene: no main type-14 script (slot-5 offset 0)");
        return JG_ERR;
    }
    jg_blob b;
    if (jg_container_resource(&s->container, index, &b, e) != JG_OK)
        return JG_ERR;
    return jg_script_exec(s->runtime, b.data, b.size, retval, e);
}
