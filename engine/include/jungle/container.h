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

#endif
