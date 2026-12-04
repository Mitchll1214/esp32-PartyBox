/*
 * PartyBox core - multi-deck tile container for Guandan and Sichuan Mahjong.
 *
 * Dou Dizhu and Pao De Kuai fit in a 54-bit `pb_cards_t` bitmap because no card
 * appears twice. Guandan deals two full decks (108 cards) and Mahjong uses four
 * copies of 34 kinds, so "one bit per card" no longer works. Those games carry a
 * per-kind copy count instead.
 *
 * The kind id space is shared on purpose:
 *   poker  - the existing card id (rank * 4 + suit, 52 = small joker, 53 = big)
 *   Mahjong- 0..8  dots, 9..17 bamboo, 18..26 characters, 27..33 honours
 * A game only ever uses one of the two mappings, so the overlap is harmless.
 */
#ifndef PB_TILES_H
#define PB_TILES_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/cards.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 54 poker kinds cover two decks; Mahjong needs 34 of them. */
#define PB_TILES_KINDS 54

/* Two decks hold at most four suits times two copies of one rank. */
#define PB_TILES_MAX_COPIES 8

/* A single action may never put down more than a whole hand. */
#define PB_TILES_ACTION_MAX 16

typedef struct {
    uint8_t count[PB_TILES_KINDS];
} pb_tiles_t;

/* Zero the set. */
void pb_tiles_clear(pb_tiles_t *t);

/* Add `copies` of `kind` (clamped to PB_TILES_MAX_COPIES). */
void pb_tiles_add(pb_tiles_t *t, uint8_t kind, uint8_t copies);

/* Remove `copies` of `kind`, never going below zero. */
void pb_tiles_remove(pb_tiles_t *t, uint8_t kind, uint8_t copies);

/* Remove everything in `what` from `from`. Returns false (and leaves `from`
 * untouched) when `from` does not hold enough copies. */
bool pb_tiles_take(pb_tiles_t *from, const pb_tiles_t *what);

/* True when `have` holds at least everything in `need`. */
bool pb_tiles_has(const pb_tiles_t *have, const pb_tiles_t *need);

/* Total number of physical tiles. */
int pb_tiles_total(const pb_tiles_t *t);

/* Copies of one kind. */
uint8_t pb_tiles_count(const pb_tiles_t *t, uint8_t kind);

bool pb_tiles_empty(const pb_tiles_t *t);
bool pb_tiles_equal(const pb_tiles_t *a, const pb_tiles_t *b);

/* Explode into tile ids, `count[k]` repetitions of kind `k`, ascending by kind.
 * Returns the number written (never more than `max`). */
int pb_tiles_expand(const pb_tiles_t *t, uint8_t *out, int max);

/* Build a set from a list of kind ids. Ids outside 0..PB_TILES_KINDS-1 are
 * ignored; repeats are counted. Returns the number of accepted ids. */
int pb_tiles_from_ids(const uint8_t *ids, int n, pb_tiles_t *out);

/* Parse a comma separated kind list ("0,0,3") into a set. Used by the tests and
 * the protocol debug page. Returns false on a malformed list. */
bool pb_tiles_parse(const char *text, pb_tiles_t *out);

#ifdef __cplusplus
}
#endif

#endif /* PB_TILES_H */
