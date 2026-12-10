/*
 * PartyBox core - minimal streaming JSON writer.
 *
 * Enough to emit the protocol payloads and the persisted records without
 * pulling in a heavyweight JSON library. The writer never allocates; the
 * caller owns the buffer.
 */
#ifndef PB_JSON_H
#define PB_JSON_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    bool overflow;
    bool need_comma; /* next value needs a leading comma */
} pb_json_t;

void pb_json_init(pb_json_t *j, char *buf, size_t cap);
void pb_json_raw(pb_json_t *j, const char *text);
void pb_json_fmt(pb_json_t *j, const char *fmt, ...);
void pb_json_str(pb_json_t *j, const char *text);
void pb_json_int(pb_json_t *j, long long value);
void pb_json_bool(pb_json_t *j, bool value);
void pb_json_null(pb_json_t *j);
void pb_json_key(pb_json_t *j, const char *key);

void pb_json_obj_open(pb_json_t *j);
void pb_json_obj_close(pb_json_t *j);
void pb_json_arr_open(pb_json_t *j);
void pb_json_arr_close(pb_json_t *j);

/* Savepoint inside an array or object: a caller that writes one element at a
 * time can drop that element again when it did not fit, so whatever survives
 * stays valid JSON instead of ending mid-value. */
typedef struct {
    size_t len;
    bool need_comma;
} pb_json_mark_t;

void pb_json_save(const pb_json_t *j, pb_json_mark_t *mark);

/* Trim the output back to `mark` and clear the overflow flag, so the caller can
 * close the enclosing structure and emit a shorter but complete document. */
void pb_json_restore(pb_json_t *j, const pb_json_mark_t *mark);

/* Length of the emitted text (may be less than cap when truncated). */
static inline size_t pb_json_len(const pb_json_t *j)
{
    return j->len;
}

/* NUL-terminated view of the emitted text (always terminated when cap > 0). */
static inline const char *pb_json_text(const pb_json_t *j)
{
    return j->buf;
}

#ifdef __cplusplus
}
#endif

#endif /* PB_JSON_H */
