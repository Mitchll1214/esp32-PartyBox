#include "pb/cards.h"

#include <stdio.h>
#include <string.h>

void pb_rank_split(pb_cards_t set, pb_cards_t out[PB_RANK_COUNT])
{
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        out[r] = set & pb_rank_mask((uint8_t)r);
    }
}

void pb_rank_counts(pb_cards_t set, uint8_t out[PB_RANK_COUNT])
{
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        out[r] = (uint8_t)pb_cards_count(set & pb_rank_mask((uint8_t)r));
    }
}

int pb_cards_lowest(pb_cards_t set)
{
    if (set == 0) {
        return -1;
    }
    int i = 0;
    while (((set >> i) & 1u) == 0) {
        i++;
    }
    return i;
}

int pb_cards_to_array(pb_cards_t set, uint8_t *out, int max)
{
    int n = 0;
    for (int i = 0; i < PB_CARD_COUNT; i++) {
        if ((set >> i) & 1u) {
            if (n >= max) {
                break;
            }
            out[n++] = (uint8_t)i;
        }
    }
    return n;
}

int pb_cards_take_lowest(pb_cards_t set, int n, pb_cards_t *out)
{
    pb_cards_t picked = 0;
    int count = 0;
    for (int i = 0; i < PB_CARD_COUNT && count < n; i++) {
        if ((set >> i) & 1u) {
            picked |= pb_card_bit((uint8_t)i);
            count++;
        }
    }
    if (out) {
        *out = picked;
    }
    return count;
}

void pb_card_name(uint8_t card, char *buf, size_t buflen)
{
    if (buflen == 0) {
        return;
    }
    if (card == PB_CARD_JOKER_SMALL) {
        snprintf(buf, buflen, "SJ");
        return;
    }
    if (card == PB_CARD_JOKER_BIG) {
        snprintf(buf, buflen, "BJ");
        return;
    }
    static const char suits[PB_SUIT_COUNT] = {'S', 'H', 'C', 'D'};
    static const char *ranks[13] = {"3", "4", "5", "6", "7", "8", "9", "10",
                                    "J", "Q", "K", "A", "2"};
    uint8_t r = pb_card_rank(card);
    uint8_t s = pb_card_suit(card);
    snprintf(buf, buflen, "%c%s", suits[s % PB_SUIT_COUNT], ranks[r % 13]);
}

size_t pb_cards_name(pb_cards_t set, char *buf, size_t buflen)
{
    if (buflen == 0) {
        return 0;
    }
    size_t used = 0;
    buf[0] = '\0';
    for (int i = 0; i < PB_CARD_COUNT; i++) {
        if (((set >> i) & 1u) == 0) {
            continue;
        }
        char name[8];
        pb_card_name((uint8_t)i, name, sizeof(name));
        size_t need = strlen(name) + (used ? 1u : 0u);
        if (used + need + 1u > buflen) {
            break;
        }
        if (used) {
            buf[used++] = ' ';
        }
        memcpy(buf + used, name, strlen(name));
        used += strlen(name);
        buf[used] = '\0';
    }
    return used;
}

pb_cards_t pb_deck_new(bool with_jokers)
{
    if (!with_jokers) {
        return (pb_cards_t)((1ULL << 52) - 1u);
    }
    return PB_CARDS_ALL;
}

void pb_rng_seed(pb_rng_t *rng, uint64_t seed)
{
    /* splitmix64 expansion */
    for (int i = 0; i < 4; i++) {
        seed += 0x9E3779B97F4A7C15ULL;
        uint64_t z = seed;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        rng->s[i] = z ^ (z >> 31);
    }
    if ((rng->s[0] | rng->s[1] | rng->s[2] | rng->s[3]) == 0) {
        rng->s[0] = 0x9E3779B97F4A7C15ULL;
    }
}

static inline uint64_t rotl64(uint64_t x, int k)
{
    return (x << k) | (x >> (64 - k));
}

uint64_t pb_rng_next(pb_rng_t *rng)
{
    uint64_t *s = rng->s;
    uint64_t result = rotl64(s[1] * 5, 7) * 9;
    uint64_t t = s[1] << 17;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl64(s[3], 45);
    return result;
}

uint32_t pb_rng_below(pb_rng_t *rng, uint32_t bound)
{
    if (bound == 0) {
        return 0;
    }
    /* Rejection sampling keeps the distribution uniform. */
    uint64_t limit = UINT64_MAX - (UINT64_MAX % bound);
    uint64_t v;
    do {
        v = pb_rng_next(rng);
    } while (v >= limit);
    return (uint32_t)(v % bound);
}

void pb_cards_sort(uint8_t *cards, int count)
{
    /* Insertion sort: at most a few dozen cards, and it keeps the order stable
     * for equal ranks (suit order follows the card id). */
    for (int i = 1; i < count; i++) {
        uint8_t key = cards[i];
        int j = i - 1;
        while (j >= 0 && cards[j] > key) {
            cards[j + 1] = cards[j];
            j--;
        }
        cards[j + 1] = key;
    }
}

pb_cards_t pb_shuffle_cards(pb_rng_t *rng, pb_cards_t set, uint8_t *order, int order_max)
{
    uint8_t cards[PB_CARD_COUNT];
    int n = pb_cards_to_array(set, cards, PB_CARD_COUNT);
    for (int i = n - 1; i > 0; i--) {
        uint32_t j = pb_rng_below(rng, (uint32_t)(i + 1));
        uint8_t tmp = cards[i];
        cards[i] = cards[j];
        cards[j] = tmp;
    }
    if (order) {
        int copy = (n < order_max) ? n : order_max;
        memcpy(order, cards, (size_t)copy);
    }
    pb_cards_t out = 0;
    for (int i = 0; i < n; i++) {
        out |= pb_card_bit(cards[i]);
    }
    return out;
}
