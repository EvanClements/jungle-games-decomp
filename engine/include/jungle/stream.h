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

#endif
