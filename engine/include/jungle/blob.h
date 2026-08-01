#ifndef JG_BLOB_H
#define JG_BLOB_H
#include <stddef.h>
#include <stdint.h>

/* A borrowed, read-only view. Owns nothing. */
typedef struct { const uint8_t *data; size_t size; } jg_blob;

#endif
