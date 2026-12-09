/*
 * PartyBox core - Niu Niu (bull fight), 2 to 6 players.
 *
 * One 52 card deck, no jokers, five cards per player. A hand is scored by
 * picking three cards whose points add up to a multiple of ten; the remaining
 * two cards then give the bull number (牛几). When no three cards make ten the
 * hand has no bull (无牛). A-2-3 style straights do not exist here: only the
 * modulo ten arithmetic matters.
 *
 * Card points: 3..10 keep their value, J/Q/K count as ten, A counts as one.
 *
 * Hand order, strongest first (see pb_nn_type_t):
 *   五小牛 > 炸弹 > 五花牛 > 四花牛 > 牛牛 > 牛九 > ... > 牛一 > 无牛
 *
 * Round flow:
 *   1. the dealer seat (庄家) is drawn from the seed, then everybody is dealt
 *      five cards face down;
 *   2. every non-dealer seat bets a unit multiple in turn (闲家下注);
 *   3. once the last bet is in, every hand is revealed and the round settles.
 *
 * Settlement compares each player against the dealer. The winner of that
 * comparison supplies the multiplier (庄赢用庄的倍数，闲赢用闲的倍数), which is
 * then scaled by the bet unit of that player, so a 牛牛 that beats the dealer
 * pays four times the table's 底分 per unit. Equal hands go to the dealer, which
 * is the usual house rule in the physical game.
 *
 * The engine is a pure state machine with a deterministic seeded shuffle, so a
 * given seed always deals the same hands (the tests rely on it).
 */
#ifndef PB_NIUNIU_H
#define PB_NIUNIU_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/cards.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_NN_MAX_PLAYERS 6
#define PB_NN_HAND 5
#define PB_NN_MAX_TURNS 256

typedef enum {
    PB_NN_PHASE_DEALING = 0,
    PB_NN_PHASE_BETTING,
    PB_NN_PHASE_OVER,
} pb_nn_phase_t;

/* Ordered by strength: a larger value beats a smaller one. */
typedef enum {
    PB_NN_NONE = 0,      /* 无牛 */
    PB_NN_BULL_1,        /* 牛一 */
    PB_NN_BULL_2,
    PB_NN_BULL_3,
    PB_NN_BULL_4,
    PB_NN_BULL_5,
    PB_NN_BULL_6,
    PB_NN_BULL_7,
    PB_NN_BULL_8,
    PB_NN_BULL_9,
    PB_NN_BULL_BULL,     /* 牛牛 */
    PB_NN_FOUR_FLOWER,   /* 四花牛: exactly four cards are 10/J/Q/K */
    PB_NN_FIVE_FLOWER,   /* 五花牛: all five cards are 10/J/Q/K */
    PB_NN_BOMB,          /* 炸弹: four of a kind */
    PB_NN_FIVE_SMALL,    /* 五小牛: every card below five, total at most ten */
} pb_nn_type_t;

typedef struct {
    pb_nn_type_t type;
    uint8_t bull;        /* 0..9, the bull number; 10 for 牛牛, 0 otherwise */
    uint8_t points[PB_NN_HAND];
    uint8_t max_point;   /* highest single card point, first tie-break */
    uint8_t max_rank;    /* highest card rank, second tie-break */
    uint8_t suit;        /* highest suit present (spade 3 .. diamond 0) */
    pb_cards_t cards;
} pb_nn_hand_t;

typedef enum {
    PB_NN_ACTION_BET = 0,   /* value = unit multiple, 1..max_bet_units */
    PB_NN_ACTION_SHOW,      /* turn the cards face up */
} pb_nn_action_type_t;

typedef struct {
    pb_nn_action_type_t type;
    uint8_t value;
} pb_nn_action_t;

typedef struct {
    uint8_t players;       /* 2..6 */
    uint16_t base_score;   /* 底分 per multiplier unit, default 1 */
    uint8_t max_bet_units; /* 闲家下注上限, default 5 */
    uint16_t turn_seconds; /* used by the network layer for timeouts */
} pb_nn_config_t;

typedef struct {
    pb_nn_phase_t phase;
    pb_nn_config_t cfg;
    uint8_t seats;

    pb_cards_t hands[PB_NN_MAX_PLAYERS];
    pb_nn_hand_t eval[PB_NN_MAX_PLAYERS];
    bool shown[PB_NN_MAX_PLAYERS];      /* cards face up */
    uint8_t bet[PB_NN_MAX_PLAYERS];     /* unit multiple; the dealer counts 1 */

    uint8_t banker;   /* 庄家 seat */
    uint8_t current;  /* seat that must act now */
    uint16_t turns;

    bool finished;
    uint8_t winner;   /* 0xFF until settled */
    int32_t score_delta[PB_NN_MAX_PLAYERS];

    /* Last settled comparison, kept for the table display. */
    uint8_t last_winner;
    uint8_t last_loser;
} pb_nn_t;

void pb_nn_config_default(pb_nn_config_t *cfg, uint8_t players);

/* Deal a new hand. `seed` decides both the cards and the dealer seat. */
void pb_nn_start(pb_nn_t *g, const pb_nn_config_t *cfg, uint64_t seed);

bool pb_nn_is_turn(const pb_nn_t *g, uint8_t player);

/* Cards a seat holds. Niu Niu keeps all five until the round settles, so this
 * is always PB_NN_HAND for a live seat and the room layer draws card backs. */
uint8_t pb_nn_cards_left(const pb_nn_t *g, uint8_t player);

/* Apply an action. Returns false with `reason` set when rejected. */
bool pb_nn_action(pb_nn_t *g, uint8_t player, const pb_nn_action_t *action,
                  const char **reason);

/* Evaluate five cards. Returns false when `cards` does not hold exactly five
 * distinct cards or contains a joker. */
bool pb_nn_eval(pb_cards_t cards, pb_nn_hand_t *out);

/* Positive when `a` beats `b`, negative when `b` wins, 0 when they tie. */
int pb_nn_compare(const pb_nn_hand_t *a, const pb_nn_hand_t *b);

/* Payout multiple for a hand type (1 for 无牛..牛六, up to 8 for 五小牛). */
uint8_t pb_nn_multiplier(pb_nn_type_t type);

const char *pb_nn_type_name(pb_nn_type_t type);

#ifdef __cplusplus
}
#endif

#endif /* PB_NIUNIU_H */
