#ifndef JG_JSON_H
#define JG_JSON_H
#include <stdbool.h>
#include <stddef.h>
#include "jungle/error.h"

/* A tiny JSON DOM, for the one document the rewrite reads as data: the
   `manifest.json` that `tools/assets7l.py export` writes next to the converted
   sprites and sounds (findings/... "Archival format"). It is deliberately not a
   general JSON library: no streaming, no duplicate-key policy, no big numbers
   beyond what a double holds. What it does do is the whole RFC 8259 value
   grammar, including \uXXXX escapes, and it rejects trailing garbage -- the
   manifest is machine-written, so a parse failure must be loud.

   Memory: every node and string hangs off the root; jg_json_free releases the
   whole tree. Accessors return pointers into it and are valid until the free. */

typedef enum {
    JG_JSON_NULL,
    JG_JSON_BOOL,
    JG_JSON_NUMBER,
    JG_JSON_STRING,
    JG_JSON_ARRAY,
    JG_JSON_OBJECT
} jg_json_kind;

typedef struct jg_json jg_json;
struct jg_json {
    jg_json_kind kind;
    bool         boolean;     /* JG_JSON_BOOL */
    double       number;      /* JG_JSON_NUMBER */
    char        *string;      /* JG_JSON_STRING: decoded, NUL-terminated */
    size_t       string_len;  /* decoded length (may contain NUL? no: JSON
                                 strings here are paths/hex ids -- but only
                                 strlen-free access is guaranteed by len) */
    char        *key;         /* member name when this node is an object value */
    size_t       key_len;
    jg_json     *child;       /* ARRAY/OBJECT: first element/member */
    jg_json     *next;        /* next sibling */
};

/* Parse `n` bytes of `text`. NULL on error, with `e` set ("json: ..."). */
jg_json *jg_json_parse(const char *text, size_t n, jg_error *e);

/* Parse a whole file. NULL on error (open failure or a parse failure). */
jg_json *jg_json_parse_file(const char *path, jg_error *e);

void jg_json_free(jg_json *root);

/* Object member by key (NULL when absent or when `obj` is not an object). */
const jg_json *jg_json_get(const jg_json *obj, const char *key);

/* Array length (0 when `arr` is not an array). */
size_t jg_json_count(const jg_json *arr);

/* Element i of an array (NULL when out of range / not an array). */
const jg_json *jg_json_at(const jg_json *arr, size_t i);

/* Typed reads with a fallback: a missing member or a wrong kind yields the
   default, which is what the manifest loader wants for optional fields. */
long   jg_json_int(const jg_json *node, long dflt);
double jg_json_num(const jg_json *node, double dflt);
bool   jg_json_bool(const jg_json *node, bool dflt);
/* NUL-terminated string, or dflt (which may be NULL). */
const char *jg_json_str(const jg_json *node, const char *dflt);

#endif
