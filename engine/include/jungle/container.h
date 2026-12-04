#ifndef JG_CONTAINER_H
#define JG_CONTAINER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "jungle/blob.h"
#include "jungle/error.h"

typedef struct { uint16_t type; uint32_t off; uint32_t size; } jg_index_rec;

typedef struct {
    uint8_t      *data;          /* owned copy of the file */
    size_t        size;
    uint32_t      slot_off[9];
    uint32_t      slot_size[9];
    jg_index_rec *index;         /* owned */
    size_t        index_count;
    jg_blob       palette;       /* view into data (slot 6) */
} jg_container;

jg_status jg_container_open(const char *path, jg_container *c, jg_error *e);
jg_status jg_container_open_mem(const uint8_t *bytes, size_t n,
                               jg_container *c, jg_error *e);
void      jg_container_close(jg_container *c);

jg_status jg_container_resource(const jg_container *c, size_t index,
                               jg_blob *out, jg_error *e);

/* Reads uid from the resource header: type 1 at +0x0E, type 7 at +0x0A.
   Returns false if no matching (type,uid) exists. */
bool jg_container_find_uid(const jg_container *c, uint16_t type, uint16_t uid,
                          size_t *index_out);

/* Nth NUL-separated string of slot 4, the container's names table (the format
   tools/parse7l.py:parse_names reads). Empty fields are skipped, exactly like
   parse_names, so the indices agree with the Python tool. `*s` points into the
   container and is NUL-terminated, so it is only valid while the container is
   open; `len` is optional. False when the table has fewer than i+1 non-empty
   entries or its final entry is not NUL-terminated (parse_names would return
   that trailing chunk; this accessor cannot, since it must return a
   NUL-terminated pointer). */
bool jg_container_name(const jg_container *c, size_t i, const char **s,
                       size_t *len);

#endif
