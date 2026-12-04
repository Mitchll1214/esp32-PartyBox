#include "pb/tiles.h"

#include <string.h>

void pb_tiles_clear(pb_tiles_t *t)
{
    if (t) {
        memset(t, 0, sizeof(*t));
    }
}

void pb_tiles_add(pb_tiles_t *t, uint8_t kind, uint8_t copies)
{
    if (!t || kind >= PB_TILES_KINDS) {
        return;
    }
    unsigned sum = (unsigned)t->count[kind] + copies;
    t->count[kind] = (uint8_t)(sum > PB_TILES_MAX_COPIES ? PB_TILES_MAX_COPIES : sum);
}

void pb_tiles_remove(pb_tiles_t *t, uint8_t kind, uint8_t copies)
{
    if (!t || kind >= PB_TILES_KINDS) {
        return;
    }
    t->count[kind] = (uint8_t)(t->count[kind] > copies ? t->count[kind] - copies : 0);
}

bool pb_tiles_has(const pb_tiles_t *have, const pb_tiles_t *need)
{
    if (!have || !need) {
        return false;
    }
    for (int k = 0; k < PB_TILES_KINDS; k++) {
        if (have->count[k] < need->count[k]) {
            return false;
        }
    }
    return true;
}

bool pb_tiles_take(pb_tiles_t *from, const pb_tiles_t *what)
{
    if (!from || !what || !pb_tiles_has(from, what)) {
        return false;
    }
    for (int k = 0; k < PB_TILES_KINDS; k++) {
        from->count[k] = (uint8_t)(from->count[k] - what->count[k]);
    }
    return true;
}

int pb_tiles_total(const pb_tiles_t *t)
{
    if (!t) {
        return 0;
    }
    int n = 0;
    for (int k = 0; k < PB_TILES_KINDS; k++) {
        n += t->count[k];
    }
    return n;
}

uint8_t pb_tiles_count(const pb_tiles_t *t, uint8_t kind)
{
    if (!t || kind >= PB_TILES_KINDS) {
        return 0;
    }
    return t->count[kind];
}

bool pb_tiles_empty(const pb_tiles_t *t)
{
    return pb_tiles_total(t) == 0;
}

bool pb_tiles_equal(const pb_tiles_t *a, const pb_tiles_t *b)
{
    if (!a || !b) {
        return false;
    }
    return memcmp(a->count, b->count, sizeof(a->count)) == 0;
}

int pb_tiles_expand(const pb_tiles_t *t, uint8_t *out, int max)
{
    if (!t || !out) {
        return 0;
    }
    int n = 0;
    for (int k = 0; k < PB_TILES_KINDS && n < max; k++) {
        for (uint8_t c = 0; c < t->count[k] && n < max; c++) {
            out[n++] = (uint8_t)k;
        }
    }
    return n;
}

int pb_tiles_from_ids(const uint8_t *ids, int n, pb_tiles_t *out)
{
    if (!out) {
        return 0;
    }
    pb_tiles_clear(out);
    if (!ids) {
        return 0;
    }
    int accepted = 0;
    for (int i = 0; i < n; i++) {
        uint8_t kind = ids[i];
        if (kind >= PB_TILES_KINDS) {
            continue;
        }
        /* Silently drop copies beyond the container limit instead of clamping,
         * so a malformed list cannot create tiles out of thin air. */
        if (out->count[kind] >= PB_TILES_MAX_COPIES) {
            continue;
        }
        out->count[kind]++;
        accepted++;
    }
    return accepted;
}

bool pb_tiles_parse(const char *text, pb_tiles_t *out)
{
    if (!out) {
        return false;
    }
    pb_tiles_clear(out);
    if (!text) {
        return false;
    }
    const char *p = text;
    bool any = false;
    while (*p) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (*p < '0' || *p > '9') {
            return false;
        }
        unsigned value = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10u + (unsigned)(*p - '0');
            if (value >= PB_TILES_KINDS) {
                return false;
            }
            p++;
        }
        if (out->count[value] >= PB_TILES_MAX_COPIES) {
            return false;
        }
        out->count[value]++;
        any = true;
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == ',') {
            p++;
        } else if (*p != '\0') {
            return false;
        }
    }
    return any;
}
