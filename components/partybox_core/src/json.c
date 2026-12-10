#include "pb/json.h"

#include <stdio.h>
#include <string.h>

void pb_json_init(pb_json_t *j, char *buf, size_t cap)
{
    j->buf = buf;
    j->cap = cap;
    j->len = 0;
    j->overflow = false;
    j->need_comma = false;
    if (cap) {
        buf[0] = '\0';
    }
}

static void j_putc(pb_json_t *j, char c)
{
    if (j->cap == 0) {
        j->overflow = true;
        return;
    }
    if (j->len + 1u >= j->cap) {
        j->overflow = true;
        return;
    }
    j->buf[j->len++] = c;
    j->buf[j->len] = '\0';
}

static void j_put(pb_json_t *j, const char *s)
{
    while (*s) {
        j_putc(j, *s++);
    }
}

/* Write a string literal without touching the member separator state. */
static void j_put_string(pb_json_t *j, const char *text)
{
    j_putc(j, '"');
    if (text) {
        for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
            switch (*p) {
            case '"':
                j_put(j, "\\\"");
                break;
            case '\\':
                j_put(j, "\\\\");
                break;
            case '\n':
                j_put(j, "\\n");
                break;
            case '\r':
                j_put(j, "\\r");
                break;
            case '\t':
                j_put(j, "\\t");
                break;
            default:
                if (*p < 0x20) {
                    char esc[8];
                    snprintf(esc, sizeof(esc), "\\u%04x", *p);
                    j_put(j, esc);
                } else {
                    j_putc(j, (char)*p);
                }
                break;
            }
        }
    }
    j_putc(j, '"');
}

void pb_json_raw(pb_json_t *j, const char *text)
{
    if (!text) {
        return;
    }
    j_put(j, text);
}

void pb_json_fmt(pb_json_t *j, const char *fmt, ...)
{
    char tmp[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    if ((size_t)n >= sizeof(tmp)) {
        /* Callers only use this for short fragments. */
        tmp[sizeof(tmp) - 1] = '\0';
    }
    j_put(j, tmp);
}

/* ---- structural helpers ---------------------------------------------------- */

static void j_sep(pb_json_t *j)
{
    if (j->need_comma) {
        j_putc(j, ',');
    }
    j->need_comma = true;
}

void pb_json_obj_open(pb_json_t *j)
{
    j_sep(j);
    j_putc(j, '{');
    j->need_comma = false;
}

void pb_json_obj_close(pb_json_t *j)
{
    j_putc(j, '}');
    j->need_comma = true;
}

void pb_json_arr_open(pb_json_t *j)
{
    j_sep(j);
    j_putc(j, '[');
    j->need_comma = false;
}

void pb_json_arr_close(pb_json_t *j)
{
    j_putc(j, ']');
    j->need_comma = true;
}

void pb_json_key(pb_json_t *j, const char *key)
{
    j_sep(j);
    /* j_put_string does not touch the separator state, pb_json_str would add a
     * second comma here. */
    j_put_string(j, key);
    j_putc(j, ':');
    j->need_comma = false;
}

/* ---- scalars --------------------------------------------------------------- */

void pb_json_str(pb_json_t *j, const char *text)
{
    j_sep(j);
    j_put_string(j, text);
    /* A string is a complete value: the next member needs a comma again. */
    j->need_comma = true;
}

void pb_json_int(pb_json_t *j, long long value)
{
    j_sep(j);
    pb_json_fmt(j, "%lld", value);
    j->need_comma = true;
}

void pb_json_bool(pb_json_t *j, bool value)
{
    j_sep(j);
    j_put(j, value ? "true" : "false");
    j->need_comma = true;
}

void pb_json_null(pb_json_t *j)
{
    j_sep(j);
    j_put(j, "null");
    j->need_comma = true;
}

/* ---- savepoints ------------------------------------------------------------ */

void pb_json_save(const pb_json_t *j, pb_json_mark_t *mark)
{
    if (!j || !mark) {
        return;
    }
    mark->len = j->len;
    mark->need_comma = j->need_comma;
}

void pb_json_restore(pb_json_t *j, const pb_json_mark_t *mark)
{
    if (!j || !mark) {
        return;
    }
    if (mark->len > j->cap) {
        return; /* a mark can never point past the buffer; ignore corrupt input */
    }
    j->len = mark->len;
    j->need_comma = mark->need_comma;
    j->overflow = false;
    if (j->cap) {
        j->buf[j->len] = '\0';
    }
}
