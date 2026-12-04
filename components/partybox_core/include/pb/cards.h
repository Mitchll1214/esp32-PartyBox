/*
 * PartyBox core - playing card model.
 *
 * Card encoding (54 cards, one standard deck plus two jokers):
 *   rank  = 0..12 -> 3 4 5 6 7 8 9 10 J Q K A 2
 *   rank  = 13    -> small joker
 *   rank  = 14    -> big joker
 *   normal card id = rank * 4 + suit   (0..51), suit 0=spade 1=heart 2=club 3=diamond
 *   small joker    = 52
 *   big joker      = 53
 *
 * A hand / set of cards is a 54-bit bitmap in a uint64_t (bit i == card id i).
 *
 * This header is free of any ESP-IDF dependency so that it can be compiled and
 * unit tested on a host machine.
 */
#ifndef PB_CARDS_H
#define PB_CARDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PB_RANK_COUNT 15
#define PB_CARD_COUNT 54
#define PB_SUIT_COUNT 4

typedef enum {
    PB_RANK_3 = 0,
    PB_RANK_4,
    PB_RANK_5,
    PB_RANK_6,
    PB_RANK_7,
    PB_RANK_8,
    PB_RANK_9,
    PB_RANK_10,
    PB_RANK_J,
    PB_RANK_Q,
    PB_RANK_K,
    PB_RANK_A,
    PB_RANK_2,
    PB_RANK_JOKER_SMALL,
    PB_RANK_JOKER_BIG
} pb_rank_t;

#define PB_CARD_JOKER_SMALL 52
#define PB_CARD_JOKER_BIG 53

/* Highest rank that may take part in a straight / consecutive pair / airplane. */
#define PB_MAX_CHAIN_RANK PB_RANK_A

typedef uint64_t pb_cards_t;

/* All 54 cards. */
#define PB_CARDS_ALL ((((uint64_t)1) << PB_CARD_COUNT) - 1u)

static inline pb_cards_t pb_card_bit(uint8_t card)
{
    return ((pb_cards_t)1) << card;
}

static inline uint8_t pb_card_rank(uint8_t card)
{
    if (card >= PB_CARD_JOKER_SMALL) {
        return (card == PB_CARD_JOKER_SMALL) ? PB_RANK_JOKER_SMALL : PB_RANK_JOKER_BIG;
    }
    return (uint8_t)(card >> 2);
}

static inline uint8_t pb_card_suit(uint8_t card)
{
    if (card >= PB_CARD_JOKER_SMALL) {
        return 0;
    }
    return (uint8_t)(card & 0x3u);
}

static inline pb_cards_t pb_rank_mask(uint8_t rank)
{
    if (rank >= PB_RANK_JOKER_SMALL) {
        return pb_card_bit((rank == PB_RANK_JOKER_SMALL) ? PB_CARD_JOKER_SMALL : PB_CARD_JOKER_BIG);
    }
    return ((pb_cards_t)0xFu) << (rank * 4);
}

/* Set helpers ------------------------------------------------------------------ */
static inline pb_cards_t pb_cards_add(pb_cards_t set, pb_cards_t add)
{
    return set | add;
}

static inline pb_cards_t pb_cards_remove(pb_cards_t set, pb_cards_t remove)
{
    return set & ~remove;
}

static inline bool pb_cards_has(pb_cards_t set, pb_cards_t sub)
{
    return (set & sub) == sub;
}

static inline bool pb_cards_intersects(pb_cards_t a, pb_cards_t b)
{
    return (a & b) != 0;
}

static inline int pb_cards_count(pb_cards_t set)
{
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_popcountll(set);
#else
    int n = 0;
    while (set) {
        set &= set - 1;
        n++;
    }
    return n;
#endif
}

static inline bool pb_cards_empty(pb_cards_t set)
{
    return set == 0;
}

/* Per-rank bitmap: rank_bitmap[rank] holds the bit of every card of that rank. */
void pb_rank_split(pb_cards_t set, pb_cards_t out[PB_RANK_COUNT]);

/* Number of cards of each rank. */
void pb_rank_counts(pb_cards_t set, uint8_t out[PB_RANK_COUNT]);

/* Lowest set card id, or -1 when empty. */
int pb_cards_lowest(pb_cards_t set);

/* Explode a bitmap into ascending card ids. Returns the number written. */
int pb_cards_to_array(pb_cards_t set, uint8_t *out, int max);

/* Lowest `n` cards of the set (rank order, suits in id order). Returns count. */
int pb_cards_take_lowest(pb_cards_t set, int n, pb_cards_t *out);

/* Human readable name such as "S3", "H10", "SJ", "BJ". */
void pb_card_name(uint8_t card, char *buf, size_t buflen);

/* Text form of a set, e.g. "S3 H3 C3". Returns bytes used (excluding NUL). */
size_t pb_cards_name(pb_cards_t set, char *buf, size_t buflen);

/* Build a full deck (54 cards), or 52 when with_jokers is false. */
pb_cards_t pb_deck_new(bool with_jokers);

/* Deterministic pseudo random generator (xoshiro256**). */
typedef struct {
    uint64_t s[4];
} pb_rng_t;

void pb_rng_seed(pb_rng_t *rng, uint64_t seed);
uint64_t pb_rng_next(pb_rng_t *rng);
uint32_t pb_rng_below(pb_rng_t *rng, uint32_t bound);

/* Fisher-Yates shuffle of the card ids of `set`; result is returned as a bitmap
 * and `order` (optional, must hold PB_CARD_COUNT entries) receives the dealt
 * sequence. */
pb_cards_t pb_shuffle_cards(pb_rng_t *rng, pb_cards_t set, uint8_t *order, int order_max);

/* Hand-sorting helper: ascending ids (3..2, small joker, big joker). */
void pb_cards_sort(uint8_t *cards, int count);

#ifdef __cplusplus
}
#endif

#endif /* PB_CARDS_H */
