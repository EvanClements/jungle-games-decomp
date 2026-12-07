#include "jungle/json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* See jungle/json.h. Recursive descent, one pass, no lookahead beyond one
   character. Every allocation is owned by the returned root (free walks the
   tree), and a failed parse frees what it had built. */

#define JSON_MAX_DEPTH 64   /* the manifest nests 4 deep; 64 is generous */

typedef struct {
    const char *base, *p, *end;
    jg_error   *e;
    int         depth;
} parser;

static void *xalloc(size_t n) { return calloc(1, n); }

static jg_json *node_new(jg_json_kind kind) {
    jg_json *n = xalloc(sizeof *n);
    if (n) n->kind = kind;
    return n;
}

void jg_json_free(jg_json *root) {
    while (root) {
        jg_json *next = root->next;
        jg_json_free(root->child);
        free(root->string);
        free(root->key);
        free(root);
        root = next;
    }
}

static void skip_ws(parser *s) {
    while (s->p < s->end &&
           (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r'))
        s->p++;
}

static bool junk(parser *s, const char *what) {
    jg_error_set(s->e, "json: %s at byte %ld", what, (long)(s->p - s->base));
    return false;
}

/* ---- strings ---------------------------------------------------------- */

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Decode the string literal at s->p (which points at the opening quote) into a
   fresh buffer. Returns false with an error set on malformed input. */
static bool parse_string(parser *s, char **out, size_t *out_len) {
    if (s->p >= s->end || *s->p != '"') return junk(s, "expected a string");
    s->p++;
    /* Worst case the decoded string is no longer than the source, so grow into
       a buffer the size of the rest and shrink is unnecessary. */
    size_t cap = (size_t)(s->end - s->p) + 1;
    char *buf = xalloc(cap);
    if (!buf) return junk(s, "out of memory");
    size_t n = 0;
    while (s->p < s->end) {
        unsigned char c = (unsigned char)*s->p++;
        if (c == '"') {
            buf[n] = 0;
            *out = buf;
            if (out_len) *out_len = n;
            return true;
        }
        if (c < 0x20) { free(buf); return junk(s, "control character in string"); }
        if (c != '\\') { buf[n++] = (char)c; continue; }
        if (s->p >= s->end) { free(buf); return junk(s, "truncated escape"); }
        char esc = *s->p++;
        switch (esc) {
        case '"':  buf[n++] = '"';  break;
        case '\\': buf[n++] = '\\'; break;
        case '/':  buf[n++] = '/';  break;
        case 'b':  buf[n++] = '\b'; break;
        case 'f':  buf[n++] = '\f'; break;
        case 'n':  buf[n++] = '\n'; break;
        case 'r':  buf[n++] = '\r'; break;
        case 't':  buf[n++] = '\t'; break;
        case 'u': {
            if (s->end - s->p < 4) { free(buf); return junk(s, "short \\u escape"); }
            unsigned cp = 0;
            for (int i = 0; i < 4; i++) {
                int v = hexval(s->p[i]);
                if (v < 0) { free(buf); return junk(s, "bad \\u escape"); }
                cp = (cp << 4) | (unsigned)v;
            }
            s->p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && s->end - s->p >= 6 &&
                s->p[0] == '\\' && s->p[1] == 'u') {      /* surrogate pair */
                unsigned lo = 0;
                bool ok = true;
                for (int i = 0; i < 4; i++) {
                    int v = hexval(s->p[2 + i]);
                    if (v < 0) { ok = false; break; }
                    lo = (lo << 4) | (unsigned)v;
                }
                if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                    s->p += 6;
                }
            }
            /* UTF-8. U+FFFD for a lone surrogate, which no manifest contains. */
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
            if (cp < 0x80) buf[n++] = (char)cp;
            else if (cp < 0x800) {
                buf[n++] = (char)(0xC0 | (cp >> 6));
                buf[n++] = (char)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                buf[n++] = (char)(0xE0 | (cp >> 12));
                buf[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                buf[n++] = (char)(0x80 | (cp & 0x3F));
            } else {
                buf[n++] = (char)(0xF0 | (cp >> 18));
                buf[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                buf[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                buf[n++] = (char)(0x80 | (cp & 0x3F));
            }
            break;
        }
        default:
            free(buf);
            return junk(s, "unknown escape");
        }
    }
    free(buf);
    return junk(s, "unterminated string");
}

/* ---- values ----------------------------------------------------------- */

static jg_json *parse_value(parser *s);

static jg_json *parse_object(parser *s) {
    jg_json *obj = node_new(JG_JSON_OBJECT);
    if (!obj) return NULL;
    jg_json **tail = &obj->child;
    s->p++;                                     /* '{' */
    skip_ws(s);
    if (s->p < s->end && *s->p == '}') { s->p++; return obj; }
    for (;;) {
        skip_ws(s);
        char *key = NULL;
        size_t key_len = 0;
        if (!parse_string(s, &key, &key_len)) { jg_json_free(obj); return NULL; }
        skip_ws(s);
        if (s->p >= s->end || *s->p != ':') {
            free(key);
            jg_json_free(obj);
            junk(s, "expected ':'");
            return NULL;
        }
        s->p++;
        jg_json *val = parse_value(s);
        if (!val) { free(key); jg_json_free(obj); return NULL; }
        val->key = key;
        val->key_len = key_len;
        *tail = val;
        tail = &val->next;
        skip_ws(s);
        if (s->p < s->end && *s->p == ',') { s->p++; continue; }
        if (s->p < s->end && *s->p == '}') { s->p++; return obj; }
        jg_json_free(obj);
        junk(s, "expected ',' or '}'");
        return NULL;
    }
}

static jg_json *parse_array(parser *s) {
    jg_json *arr = node_new(JG_JSON_ARRAY);
    if (!arr) return NULL;
    jg_json **tail = &arr->child;
    s->p++;                                     /* '[' */
    skip_ws(s);
    if (s->p < s->end && *s->p == ']') { s->p++; return arr; }
    for (;;) {
        jg_json *val = parse_value(s);
        if (!val) { jg_json_free(arr); return NULL; }
        *tail = val;
        tail = &val->next;
        skip_ws(s);
        if (s->p < s->end && *s->p == ',') { s->p++; continue; }
        if (s->p < s->end && *s->p == ']') { s->p++; return arr; }
        jg_json_free(arr);
        junk(s, "expected ',' or ']'");
        return NULL;
    }
}

static jg_json *parse_number(parser *s) {
    const char *start = s->p;
    if (s->p < s->end && (*s->p == '-' || *s->p == '+')) s->p++;
    bool digits = false;
    while (s->p < s->end && *s->p >= '0' && *s->p <= '9') { s->p++; digits = true; }
    if (s->p < s->end && *s->p == '.') {
        s->p++;
        while (s->p < s->end && *s->p >= '0' && *s->p <= '9') { s->p++; digits = true; }
    }
    if (digits && s->p < s->end && (*s->p == 'e' || *s->p == 'E')) {
        s->p++;
        if (s->p < s->end && (*s->p == '-' || *s->p == '+')) s->p++;
        bool exp = false;
        while (s->p < s->end && *s->p >= '0' && *s->p <= '9') { s->p++; exp = true; }
        if (!exp) { junk(s, "bad exponent"); return NULL; }
    }
    if (!digits) { junk(s, "expected a value"); return NULL; }
    jg_json *n = node_new(JG_JSON_NUMBER);
    if (!n) return NULL;
    /* Copy, because strtod needs a terminator and the source is not ours. */
    char tmp[64];
    size_t len = (size_t)(s->p - start);
    if (len >= sizeof tmp) { free(n); junk(s, "number too long"); return NULL; }
    memcpy(tmp, start, len);
    tmp[len] = 0;
    n->number = strtod(tmp, NULL);
    return n;
}

static jg_json *parse_literal(parser *s, const char *word, jg_json_kind kind,
                              bool boolean) {
    size_t n = strlen(word);
    if ((size_t)(s->end - s->p) < n || memcmp(s->p, word, n) != 0) {
        junk(s, "expected a value");
        return NULL;
    }
    s->p += n;
    jg_json *node = node_new(kind);
    if (node) node->boolean = boolean;
    return node;
}

static jg_json *parse_value(parser *s) {
    if (s->depth++ >= JSON_MAX_DEPTH) { junk(s, "nesting too deep"); return NULL; }
    skip_ws(s);
    jg_json *out = NULL;
    if (s->p >= s->end) { junk(s, "unexpected end of input"); goto done; }
    switch (*s->p) {
    case '{': out = parse_object(s); break;
    case '[': out = parse_array(s); break;
    case '"': {
        char *str = NULL;
        size_t len = 0;
        if (parse_string(s, &str, &len)) {
            out = node_new(JG_JSON_STRING);
            if (out) { out->string = str; out->string_len = len; }
            else free(str);
        }
        break;
    }
    case 't': out = parse_literal(s, "true", JG_JSON_BOOL, true); break;
    case 'f': out = parse_literal(s, "false", JG_JSON_BOOL, false); break;
    case 'n': out = parse_literal(s, "null", JG_JSON_NULL, false); break;
    default:  out = parse_number(s); break;
    }
done:
    s->depth--;
    return out;
}

jg_json *jg_json_parse(const char *text, size_t n, jg_error *e) {
    parser s = { text, text, text + n, e, 0 };
    jg_error tmp;
    if (!e) e = &tmp;
    jg_json *root = parse_value(&s);
    if (!root) return NULL;
    skip_ws(&s);
    if (s.p != s.end) {
        jg_json_free(root);
        jg_error_set(e, "json: trailing data after the top-level value");
        return NULL;
    }
    return root;
}

jg_json *jg_json_parse_file(const char *path, jg_error *e) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        jg_error_set(e, "json: cannot open %s", path);
        return NULL;
    }
    size_t cap = 8192, n = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(f); jg_error_set(e, "json: out of memory"); return NULL; }
    for (;;) {
        if (n == cap) {
            char *bigger = realloc(buf, cap * 2);
            if (!bigger) {
                free(buf);
                fclose(f);
                jg_error_set(e, "json: out of memory reading %s", path);
                return NULL;
            }
            buf = bigger;
            cap *= 2;
        }
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0) break;
    }
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) {
        free(buf);
        jg_error_set(e, "json: read error on %s", path);
        return NULL;
    }
    jg_json *root = jg_json_parse(buf, n, e);
    free(buf);                     /* the tree keeps its own copies */
    return root;
}

/* ---- accessors -------------------------------------------------------- */

const jg_json *jg_json_get(const jg_json *obj, const char *key) {
    if (!obj || obj->kind != JG_JSON_OBJECT) return NULL;
    size_t n = strlen(key);
    for (const jg_json *c = obj->child; c; c = c->next)
        if (c->key_len == n && memcmp(c->key, key, n) == 0) return c;
    return NULL;
}

size_t jg_json_count(const jg_json *arr) {
    if (!arr || arr->kind != JG_JSON_ARRAY) return 0;
    size_t n = 0;
    for (const jg_json *c = arr->child; c; c = c->next) n++;
    return n;
}

const jg_json *jg_json_at(const jg_json *arr, size_t i) {
    if (!arr || arr->kind != JG_JSON_ARRAY) return NULL;
    for (const jg_json *c = arr->child; c; c = c->next, i--)
        if (i == 0) return c;
    return NULL;
}

long jg_json_int(const jg_json *node, long dflt) {
    if (!node || node->kind != JG_JSON_NUMBER) return dflt;
    return (long)node->number;
}

double jg_json_num(const jg_json *node, double dflt) {
    return (node && node->kind == JG_JSON_NUMBER) ? node->number : dflt;
}

bool jg_json_bool(const jg_json *node, bool dflt) {
    return (node && node->kind == JG_JSON_BOOL) ? node->boolean : dflt;
}

const char *jg_json_str(const jg_json *node, const char *dflt) {
    return (node && node->kind == JG_JSON_STRING) ? node->string : dflt;
}
