/*
 * PartyBox core - small JSON parser used by the management API and the
 * persisted configuration. Only the subset needed by the project is
 * implemented: objects, arrays, strings, numbers, booleans, null.
 */
#ifndef PB_JSONP_H
#define PB_JSONP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PB_JSONP_NULL = 0,
    PB_JSONP_BOOL,
    PB_JSONP_NUMBER,
    PB_JSONP_STRING,
    PB_JSONP_ARRAY,
    PB_JSONP_OBJECT,
} pb_jsonp_type_t;

typedef struct pb_jsonp_value pb_jsonp_value_t;

struct pb_jsonp_value {
    pb_jsonp_type_t type;
    bool boolean;
    double number;
    /* Strings and object keys are stored as offsets into the parse buffer so
     * that no allocation is needed; `str` points at the decode target. */
    char *str;
    size_t str_len;
    pb_jsonp_value_t *first_child;
    pb_jsonp_value_t *next_sibling;
    char *key;
    size_t key_len;
};

#define PB_JSONP_MAX_NODES 192
/* Decoded strings are copied into this area of the pool, so the caller's text
 * may be read-only (a string literal is a legal input). */
#define PB_JSONP_TEXT_CAP 6144

typedef struct {
    pb_jsonp_value_t nodes[PB_JSONP_MAX_NODES];
    char text[PB_JSONP_TEXT_CAP];
    size_t text_used;
    int used;
    bool ok;
} pb_jsonp_pool_t;

/* Parse `text`. Returns the root value or NULL when the document is malformed.
 * The returned nodes point into `pool`, so the pool must outlive the values.
 * `text` may be read-only: strings are decoded into the pool. */
pb_jsonp_value_t *pb_jsonp_parse(pb_jsonp_pool_t *pool, const char *text);

/* Object member lookup (returns NULL when absent). */
const pb_jsonp_value_t *pb_jsonp_get(const pb_jsonp_value_t *obj, const char *key);

const char *pb_jsonp_get_str(const pb_jsonp_value_t *obj, const char *key, const char *fallback);
bool pb_jsonp_get_bool(const pb_jsonp_value_t *obj, const char *key, bool fallback);
long pb_jsonp_get_int(const pb_jsonp_value_t *obj, const char *key, long fallback);

#ifdef __cplusplus
}
#endif

#endif /* PB_JSONP_H */
