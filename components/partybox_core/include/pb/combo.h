/*
 * PartyBox core - combo (trick) recognition for the shedding card games.
 *
 * One recogniser serves both Dou Dizhu and Pao De Kuai; the differences are
 * expressed through pb_combo_rules_t instead of duplicated code.
 */
#ifndef PB_COMBO_H
#define PB_COMBO_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/cards.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PB_COMBO_NONE = 0,
    PB_COMBO_SINGLE,
    PB_COMBO_PAIR,
    PB_COMBO_TRIPLE,
    PB_COMBO_TRIPLE_SINGLE,
    PB_COMBO_TRIPLE_PAIR,
    PB_COMBO_STRAIGHT,
    PB_COMBO_PAIR_STRAIGHT,
    PB_COMBO_AIRPLANE,
    PB_COMBO_AIRPLANE_SINGLE,
    PB_COMBO_AIRPLANE_PAIR,
    PB_COMBO_FOUR_TWO_SINGLE,
    PB_COMBO_FOUR_TWO_PAIR,
    PB_COMBO_BOMB,
    PB_COMBO_ROCKET,
    PB_COMBO_TYPE_COUNT
} pb_combo_type_t;

typedef struct {
    pb_combo_type_t type;
    uint8_t main_rank;  /* rank used for comparison (highest rank of the core) */
    uint8_t chain;      /* number of consecutive cores (straight/pair/airplane) */
    uint8_t count;      /* number of physical cards */
    pb_cards_t cards;
} pb_combo_t;

typedef struct {
    bool allow_rocket;
    bool allow_bomb;
    bool allow_four_two;   /* four with two singles / two pairs */
    bool allow_airplane;   /* pure airplane and winged airplanes */
    bool allow_triple_pair;/* triple with a pair */
    bool allow_triple_single; /* triple with a single */
    uint8_t bomb_min_count;   /* 4 for Dou Dizhu, 3 for Pao De Kuai */
    uint8_t min_straight;
    uint8_t min_pair_straight;
    uint8_t min_airplane;
    /* Rockets/bombs beat any non-bomb combo. */
    bool rocket_beats_bomb;
} pb_combo_rules_t;

/* Defaults used by Dou Dizhu. */
void pb_combo_rules_doudizhu(pb_combo_rules_t *rules);

/* Defaults used by Pao De Kuai 3p/4p. */
void pb_combo_rules_paodekuai(pb_combo_rules_t *rules);

/* Immutable rule sets, initialised on first use. */
const pb_combo_rules_t *pb_combo_rules_doudizhu_default(void);
const pb_combo_rules_t *pb_combo_rules_paodekuai_default(void);

/* Recognise `cards` as a legal combo. Returns false when the set is not a legal
 * combo (an empty set is NONE and returns false). */
bool pb_combo_parse(pb_cards_t cards, const pb_combo_rules_t *rules, pb_combo_t *out);

/* Can `candidate` be played on top of `prev`? `prev` may be NULL / NONE which
 * means `candidate` is a free lead and only has to be a legal combo. */
bool pb_combo_beats(const pb_combo_t *candidate, const pb_combo_t *prev,
                    const pb_combo_rules_t *rules);

/* Human readable combo type name, for logs and the docs. */
const char *pb_combo_type_name(pb_combo_type_t type);

/* Legal plays in `hand` that beat `prev` (prev may be NULL). At most `out_max`
 * of them are written to `out`; the number of plays *written* is returned, so
 * the result is never larger than `out_max` and every returned entry is
 * initialised. `out` may be NULL to only count every legal play. */
int pb_combo_find_plays(pb_cards_t hand, const pb_combo_t *prev,
                        const pb_combo_rules_t *rules, pb_combo_t *out, int out_max);

#ifdef __cplusplus
}
#endif

#endif /* PB_COMBO_H */
