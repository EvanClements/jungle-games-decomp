#ifndef JG_STREAM_H
#define JG_STREAM_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

/* Total byte size of the record at buf[pos], or 0 if it cannot be framed
   (unknown tag, or a size field that runs past `len`). Faithful port of
   parse7l.py record_size. */
uint16_t jg_record_size_raw(const uint8_t *buf, size_t len, size_t pos);

/* Framing wrapper. On success sets *tag and *size (either may be NULL) and
   returns JG_OK. Returns JG_ERR (and sets *e) if the record at pos is
   unframeable or out of bounds. */
jg_status jg_record_size(const uint8_t *buf, size_t len, size_t pos,
                         uint16_t *tag, uint16_t *size, jg_error *e);

#define JG_MAX_SUCC 260

typedef struct {
    int32_t  offset;   /* record start within the resource */
    uint16_t tag;
    uint16_t size;     /* size as the walk records it (== --trace) */
    int32_t  succ[JG_MAX_SUCC];  /* branch targets, in engine order */
    uint16_t succ_count;
} jg_walk_rec;

/* Branch-following disassembly from `entry`. Calls emit(ctx, &rec) once per
   reachable record, in worklist order. Sets *stops_out (may be NULL) to the
   number of records that could not be framed. Returns JG_ERR only on OOM or a
   switch exceeding JG_MAX_SUCC cases. Port of parse7l.py disassemble_stream. */
jg_status jg_stream_walk(const uint8_t *buf, size_t len, size_t entry,
                         void (*emit)(void *ctx, const jg_walk_rec *r),
                         void *ctx, size_t *stops_out, jg_error *e);

#endif
