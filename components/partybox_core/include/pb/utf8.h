/*
 * PartyBox core - UTF-8 helpers for the fixed size text fields.
 *
 * Nicknames arrive as UTF-8 and are stored in char[24]. Cutting such a field
 * at the byte level can leave half a character behind, and a WebSocket text
 * frame that carries an invalid sequence is closed by the browser.
 */
#ifndef PB_UTF8_H
#define PB_UTF8_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Copy `src` into `dst`, which holds `cap` bytes including the terminator.
 * When `src` does not fit, the copy is shortened to its last complete UTF-8
 * character, so the result is always a valid string. `src` may be NULL, which
 * produces an empty string. Returns the number of bytes written, not counting
 * the terminator. */
size_t pb_utf8_copy(char *dst, size_t cap, const char *src);

/* Same as pb_utf8_copy, and additionally drops every control character (C0 and
 * DEL) from the copy.
 *
 * Nicknames are the only text this project stores, and a name has no use for
 * control characters: they never render, and JSON escapes each one to six
 * bytes, which used to push a full record past the flash line buffer and make
 * the whole match vanish from the history. Dropping them keeps such a name
 * storable and printable. */
size_t pb_utf8_copy_name(char *dst, size_t cap, const char *src);

#ifdef __cplusplus
}
#endif

#endif /* PB_UTF8_H */
