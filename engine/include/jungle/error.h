#ifndef JG_ERROR_H
#define JG_ERROR_H
#include <stddef.h>

typedef enum { JG_OK = 0, JG_ERR = 1 } jg_status;

typedef struct { char msg[256]; } jg_error;

/* Formats into e->msg (never overflows). Safe when e is NULL. */
void jg_error_set(jg_error *e, const char *fmt, ...);

#endif
