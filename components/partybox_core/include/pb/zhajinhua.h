/*
 * PartyBox core - Zhajinhua (three card poker), 2 to 6 players.
 *
 * One 52 card deck, no jokers, three cards per player. Players bet around the
 * table: they may look at their cards (which doubles their stake), call, raise,
 * fold, or challenge one other player to a showdown ("compare"). The last player
 * still in, or the best hand at the forced showdown, takes the pot.
 *
 * Hand order, strongest first:
 *   trips > straight flush > flush > straight > pair > high card
 * A-2-3 counts as a straight but is the lowest one. Ties inside the same type
 * are broken by the card ranks; a full tie is impossible with one deck, but the
 * suit order spade > heart > club > diamond is kept as the last tie-break.
 *
 * The engine is a pure state machine with a deterministic seeded shuffle, so a
 * given seed always deals the same hands (the tests rely on it).
 */
#ifndef PB_ZHAJINHUA_H
#define PB_ZHAJINHUA_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/cards.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_ZJH_MAX_PLAYERS 6
#define PB_ZJH_HAND 3
#define PB_ZJH_MAX_TURNS 512

typedef enum {
    PB_ZJH_PHASE_DEALING = 0,
    PB_ZJH_PHASE_BETTING,
    PB_ZJH_PHASE_OVER,
} pb_zjh_phase_t;

typedef enum {
    PB_ZJH_HIGH = 0,        /* 散牌 */
    PB_ZJH_PAIR,            /* 对子 */
    PB_ZJH_STRAIGHT,        /* 顺子 */
    PB_ZJH_FLUSH,           /* 同花 */
    PB_ZJH_STRAIGHT_FLUSH,  /* 同花顺 */
    PB_ZJH_TRIPS,           /* 豹子 */
} pb_zjh_hand_type_t;

typedef struct {
    pb_zjh_hand_type_t type;
    uint8_t high;      /* rank used first inside the type (chain top / pair / trips) */
    uint8_t ranks[3];  /* card ranks, descending, for the remaining comparisons */
    uint8_t suit;      /* highest suit rank present: spade 3, heart 2, club 1, diamond 0 */
    pb_cards_t cards;
} pb_zjh_hand_t;

typedef enum {
    PB_ZJH_ACTION_LOOK = 0, /* peek at the hand; does not use up the turn */
    PB_ZJH_ACTION_CALL,     /* match the current stake */
    PB_ZJH_ACTION_RAISE,    /* value = number of units to add, 1 based */
    PB_ZJH_ACTION_FOLD,
    PB_ZJH_ACTION_COMPARE,  /* value = target seat, costs twice the call */
} pb_zjh_action_type_t;

typedef struct {
    pb_zjh_action_type_t type;
    uint8_t value; /* raise units or compare target */
} pb_zjh_action_t;

typedef struct {
    uint8_t players;          /* 2..6 */
    uint32_t ante;            /* forced bet per player when the hand starts */
    uint8_t blind_multiplier; /* looked players pay stake * this, default 2 */
    uint8_t max_raise_units;  /* stake may not exceed ante * this, default 8 */
    uint8_t max_rounds;       /* forced showdown after this many betting rounds */
    uint16_t turn_seconds;    /* used by the network layer for timeouts */
} pb_zjh_config_t;

typedef struct {
    pb_zjh_phase_t phase;
    pb_zjh_config_t cfg;
    uint8_t seats;

    pb_cards_t hands[PB_ZJH_MAX_PLAYERS];
    bool folded[PB_ZJH_MAX_PLAYERS];
    bool looked[PB_ZJH_MAX_PLAYERS];
    bool acted[PB_ZJH_MAX_PLAYERS];    /* already acted in the current round */
    uint32_t total_bet[PB_ZJH_MAX_PLAYERS];
    uint8_t active_count;

    uint32_t pot;
    uint32_t stake;      /* current blind stake, the ante is the unit */
    uint8_t current;     /* seat that must act */
    uint8_t round;       /* completed betting rounds */
    uint16_t turns;      /* actions processed, guards against runaway loops */

    bool finished;
    uint8_t winner;      /* 0xFF until decided */
    int32_t score_delta[PB_ZJH_MAX_PLAYERS];

    /* Last compare, kept for the table view (0xFF when none happened yet). */
    uint8_t last_compare_winner;
    uint8_t last_compare_loser;
} pb_zjh_t;

void pb_zjh_config_default(pb_zjh_config_t *cfg, uint8_t players);

/* Deal a new hand and take the antes. `seed` makes the deal reproducible. */
void pb_zjh_start(pb_zjh_t *g, const pb_zjh_config_t *cfg, uint64_t seed);

bool pb_zjh_is_turn(const pb_zjh_t *g, uint8_t player);

/* Cards a player still holds (0 once folded, 3 while in the hand). */
uint8_t pb_zjh_cards_left(const pb_zjh_t *g, uint8_t player);

/* Amount a seat would pay for a call right now. */
uint32_t pb_zjh_call_cost(const pb_zjh_t *g, uint8_t player);

/* Apply an action. Returns false with `reason` set when rejected. */
bool pb_zjh_action(pb_zjh_t *g, uint8_t player, const pb_zjh_action_t *action,
                   const char **reason);

/* Evaluate three cards. Returns false when `cards` does not hold exactly three
 * distinct cards. */
bool pb_zjh_eval(pb_cards_t cards, pb_zjh_hand_t *out);

/* Positive when `a` beats `b`, negative when `b` wins, 0 on a full tie. */
int pb_zjh_compare(const pb_zjh_hand_t *a, const pb_zjh_hand_t *b);

const char *pb_zjh_hand_type_name(pb_zjh_hand_type_t type);

#ifdef __cplusplus
}
#endif

#endif /* PB_ZHAJINHUA_H */
