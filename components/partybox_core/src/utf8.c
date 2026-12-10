#include "pb/utf8.h"

#include <stdbool.h>
#include <string.h>

/* Byte length a lead byte announces, or 0 when it is no lead byte at all.
 * Continuation bytes, ASCII and the territory above 0xF4 are rejected: they
 * cannot start a character. */
static size_t lead_length(unsigned char c)
{
    if (c >= 0xC2 && c <= 0xDF) {
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        return 4;
    }
    return 0;
}

/* Whether s[0..need) is exactly one well formed character. */
static bool valid_char_at(const unsigned char *s, size_t avail, size_t need)
{
    if (avail < need) {
        return false;
    }
    for (size_t i = 1; i < need; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            return false;
        }
    }
    const unsigned char lead = s[0];
    if (lead == 0xE0 && s[1] < 0xA0) {
        return false; /* overlong */
    }
    if (lead == 0xED && s[1] >= 0xA0) {
        return false; /* surrogate */
    }
    if (lead == 0xF0 && s[1] < 0x90) {
        return false; /* overlong */
    }
    if (lead == 0xF4 && s[1] >= 0x90) {
        return false; /* above U+10FFFF */
    }
    return true;
}

/* Decodes the prefix of s[0..len) that is well formed UTF-8 and stops at the
 * first byte that is not part of a complete character, so a name that ends on
 * half a character, or carries stray bytes, is shortened to the last whole
 * character. Returns the number of bytes kept. */
static size_t valid_prefix(const unsigned char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        if (s[i] < 0x80) {
            i++;
            continue;
        }
        const size_t need = lead_length(s[i]);
        if (need == 0 || !valid_char_at(s + i, len - i, need)) {
            break;
        }
        i += need;
    }
    return i;
}

size_t pb_utf8_copy(char *dst, size_t cap, const char *src)
{
    if (cap == 0) {
        return 0;
    }
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    size_t limit = cap - 1;
    size_t len = 0;
    while (len <= limit && src[len]) {
        len++;
    }
    if (len > limit) {
        len = limit;
    }
    len = valid_prefix((const unsigned char *)src, len);
    if (len > 0) {
        memcpy(dst, src, len);
    }
    dst[len] = '\0';
    return len;
}

size_t pb_utf8_copy_name(char *dst, size_t cap, const char *src)
{
    if (cap == 0) {
        return 0;
    }
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    const size_t limit = cap - 1;
    size_t len = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        if (*p < 0x20 || *p == 0x7F) {
            continue; /* control characters cannot show, and only inflate JSON */
        }
        if (len >= limit) {
            break;
        }
        dst[len++] = (char)*p;
    }
    /* Filtering removes bytes, never splits a character, but the copy may still
     * have stopped inside one when the field ran out. */
    len = valid_prefix((const unsigned char *)dst, len);
    dst[len] = '\0';
    return len;
}

