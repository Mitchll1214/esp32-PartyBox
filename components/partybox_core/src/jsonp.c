#include "pb/jsonp.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    pb_jsonp_pool_t *pool;
    const char *p;
    int depth;
} jp_ctx_t;

static pb_jsonp_value_t *jp_node(jp_ctx_t *c)
{
    if (c->pool->used >= PB_JSONP_MAX_NODES) {
        c->pool->ok = false;
        return NULL;
    }
    pb_jsonp_value_t *v = &c->pool->nodes[c->pool->used++];
    memset(v, 0, sizeof(*v));
    return v;
}

static void jp_ws(jp_ctx_t *c)
{
    while (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r') {
        c->p++;
    }
}

static bool jp_match(jp_ctx_t *c, const char *lit)
{
    size_t n = strlen(lit);
    if (strncmp(c->p, lit, n) != 0) {
        return false;
    }
    c->p += n;
    return true;
}

/* Strings are decoded into the pool so read-only input is safe. */
static bool jp_string(jp_ctx_t *c, char **out, size_t *out_len)
{
    if (*c->p != '"') {
        return false;
    }
    c->p++;
    char *dst = c->pool->text + c->pool->text_used;
    char *w = dst;
    while (*c->p) {
        unsigned char ch = (unsigned char)*c->p;
        if (ch == '"') {
            *w = '\0';
            c->p++;
            *out = dst;
            *out_len = (size_t)(w - dst);
            c->pool->text_used = (size_t)(w - c->pool->text) + 1u;
            if (c->pool->text_used >= PB_JSONP_TEXT_CAP) {
                c->pool->ok = false;
                return false;
            }
            return true;
        }
        if ((size_t)(w - c->pool->text) + 8u >= PB_JSONP_TEXT_CAP) {
            c->pool->ok = false;
            return false;
        }
        if (ch == '\\') {
            c->p++;
            switch (*c->p) {
            case '"':
                *w++ = '"';
                break;
            case '\\':
                *w++ = '\\';
                break;
            case '/':
                *w++ = '/';
                break;
            case 'b':
                *w++ = '\b';
                break;
            case 'f':
                *w++ = '\f';
                break;
            case 'n':
                *w++ = '\n';
                break;
            case 'r':
                *w++ = '\r';
                break;
            case 't':
                *w++ = '\t';
                break;
            case 'u': {
                /* Decode the BMP subset as UTF-8; surrogates are passed through
                 * as '?' because the UI never needs them. */
                unsigned code = 0;
                for (int i = 0; i < 4; i++) {
                    c->p++;
                    char h = *c->p;
                    unsigned d;
                    if (h >= '0' && h <= '9') {
                        d = (unsigned)(h - '0');
                    } else if (h >= 'a' && h <= 'f') {
                        d = (unsigned)(h - 'a' + 10);
                    } else if (h >= 'A' && h <= 'F') {
                        d = (unsigned)(h - 'A' + 10);
                    } else {
                        return false;
                    }
                    code = code * 16u + d;
                }
                if (code < 0x80) {
                    *w++ = (char)code;
                } else if (code < 0x800) {
                    *w++ = (char)(0xC0 | (code >> 6));
                    *w++ = (char)(0x80 | (code & 0x3F));
                } else {
                    *w++ = (char)(0xE0 | (code >> 12));
                    *w++ = (char)(0x80 | ((code >> 6) & 0x3F));
                    *w++ = (char)(0x80 | (code & 0x3F));
                }
                break;
            }
            default:
                return false;
            }
            c->p++;
            continue;
        }
        *w++ = (char)ch;
        c->p++;
    }
    return false;
}

static pb_jsonp_value_t *jp_value(jp_ctx_t *c);

static pb_jsonp_value_t *jp_object(jp_ctx_t *c)
{
    pb_jsonp_value_t *obj = jp_node(c);
    if (!obj) {
        return NULL;
    }
    obj->type = PB_JSONP_OBJECT;
    c->p++; /* '{' */
    jp_ws(c);
    if (*c->p == '}') {
        c->p++;
        return obj;
    }
    pb_jsonp_value_t *last = NULL;
    while (*c->p) {
        jp_ws(c);
        pb_jsonp_value_t *member = jp_node(c);
        if (!member) {
            return NULL;
        }
        if (!jp_string(c, &member->key, &member->key_len)) {
            return NULL;
        }
        jp_ws(c);
        if (*c->p != ':') {
            return NULL;
        }
        c->p++;
        jp_ws(c);
        pb_jsonp_value_t *val = jp_value(c);
        if (!val) {
            return NULL;
        }
        member->type = val->type;
        member->boolean = val->boolean;
        member->number = val->number;
        member->str = val->str;
        member->str_len = val->str_len;
        member->first_child = val->first_child;
        if (!last) {
            obj->first_child = member;
        } else {
            last->next_sibling = member;
        }
        last = member;
        jp_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == '}') {
            c->p++;
            return obj;
        }
        return NULL;
    }
    return NULL;
}

static pb_jsonp_value_t *jp_array(jp_ctx_t *c)
{
    pb_jsonp_value_t *arr = jp_node(c);
    if (!arr) {
        return NULL;
    }
    arr->type = PB_JSONP_ARRAY;
    c->p++; /* '[' */
    jp_ws(c);
    if (*c->p == ']') {
        c->p++;
        return arr;
    }
    pb_jsonp_value_t *last = NULL;
    while (*c->p) {
        jp_ws(c);
        pb_jsonp_value_t *val = jp_value(c);
        if (!val) {
            return NULL;
        }
        if (!last) {
            arr->first_child = val;
        } else {
            last->next_sibling = val;
        }
        last = val;
        jp_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == ']') {
            c->p++;
            return arr;
        }
        return NULL;
    }
    return NULL;
}

static pb_jsonp_value_t *jp_value(jp_ctx_t *c)
{
    jp_ws(c);
    if (c->depth > 12) {
        c->pool->ok = false;
        return NULL;
    }
    switch (*c->p) {
    case '{':
        c->depth++;
        pb_jsonp_value_t *o = jp_object(c);
        c->depth--;
        return o;
    case '[':
        c->depth++;
        pb_jsonp_value_t *a = jp_array(c);
        c->depth--;
        return a;
    case '"': {
        pb_jsonp_value_t *s = jp_node(c);
        if (!s) {
            return NULL;
        }
        s->type = PB_JSONP_STRING;
        if (!jp_string(c, &s->str, &s->str_len)) {
            return NULL;
        }
        return s;
    }
    case 't':
        if (!jp_match(c, "true")) {
            return NULL;
        }
        {
            pb_jsonp_value_t *b = jp_node(c);
            if (!b) {
                return NULL;
            }
            b->type = PB_JSONP_BOOL;
            b->boolean = true;
            return b;
        }
    case 'f':
        if (!jp_match(c, "false")) {
            return NULL;
        }
        {
            pb_jsonp_value_t *b = jp_node(c);
            if (!b) {
                return NULL;
            }
            b->type = PB_JSONP_BOOL;
            b->boolean = false;
            return b;
        }
    case 'n':
        if (!jp_match(c, "null")) {
            return NULL;
        }
        {
            pb_jsonp_value_t *n = jp_node(c);
            if (!n) {
                return NULL;
            }
            n->type = PB_JSONP_NULL;
            return n;
        }
    default: {
        char *end = NULL;
        double v = strtod(c->p, &end);
        if (end == c->p) {
            return NULL;
        }
        c->p = end;
        pb_jsonp_value_t *n = jp_node(c);
        if (!n) {
            return NULL;
        }
        n->type = PB_JSONP_NUMBER;
        n->number = v;
        return n;
    }
    }
}

pb_jsonp_value_t *pb_jsonp_parse(pb_jsonp_pool_t *pool, const char *text)
{
    if (!pool || !text) {
        return NULL;
    }
    pool->used = 0;
    pool->text_used = 0;
    pool->ok = true;
    jp_ctx_t c = {pool, text, 0};
    pb_jsonp_value_t *root = jp_value(&c);
    if (!root) {
        return NULL;
    }
    jp_ws(&c);
    if (*c.p != '\0') {
        return NULL;
    }
    return root;
}

const pb_jsonp_value_t *pb_jsonp_get(const pb_jsonp_value_t *obj, const char *key)
{
    if (!obj || obj->type != PB_JSONP_OBJECT || !key) {
        return NULL;
    }
    for (const pb_jsonp_value_t *m = obj->first_child; m; m = m->next_sibling) {
        if (m->key && strcmp(m->key, key) == 0) {
            return m;
        }
    }
    return NULL;
}

const char *pb_jsonp_get_str(const pb_jsonp_value_t *obj, const char *key, const char *fallback)
{
    const pb_jsonp_value_t *v = pb_jsonp_get(obj, key);
    if (!v || v->type != PB_JSONP_STRING) {
        return fallback;
    }
    return v->str;
}

bool pb_jsonp_get_bool(const pb_jsonp_value_t *obj, const char *key, bool fallback)
{
    const pb_jsonp_value_t *v = pb_jsonp_get(obj, key);
    if (!v || v->type != PB_JSONP_BOOL) {
        return fallback;
    }
    return v->boolean;
}

long pb_jsonp_get_int(const pb_jsonp_value_t *obj, const char *key, long fallback)
{
    const pb_jsonp_value_t *v = pb_jsonp_get(obj, key);
    if (!v || v->type != PB_JSONP_NUMBER) {
        return fallback;
    }
    return (long)v->number;
}
