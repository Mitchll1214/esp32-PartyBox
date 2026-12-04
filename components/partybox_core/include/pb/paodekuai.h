/*
 * PartyBox core - Pao De Kuai (run fast), 3 or 4 players.
 *
 * Rule set implemented (documented in docs/RULES.md):
 *   - one deck, jokers and optional rank-2 cards removed (48 cards by default)
 *   - 3 players -> 16 cards each, 4 players -> 12 cards each
 *   - combos: single, pair, triple, triple+single, triple+pair, straight (>=5),
 *     consecutive pairs (>=2 pairs), four of a kind as the bomb
 *   - a trick must be beaten with the same combo shape and the same length
 *   - the holder of the spade 3 leads the first trick (configurable)
 *   - the first player to shed every card wins; scoring is by cards left
 */
#ifndef PB_PAODEKUAI_H
#define PB_PAODEKUAI_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/cards.h"
#include "pb/combo.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_PDK_MAX_PLAYERS 4
#define PB_PDK_MAX_TURNS 512

typedef enum {
    PB_PDK_PHASE_DEALING = 0,
    PB_PDK_PHASE_PLAYING,
    PB_PDK_PHASE_OVER,
} pb_pdk_phase_t;

typedef enum {
    PB_PDK_ACTION_PLAY = 0,
    PB_PDK_ACTION_PASS,
} pb_pdk_action_type_t;

typedef struct {
    pb_pdk_action_type_t type;
    pb_cards_t cards;
} pb_pdk_action_t;

typedef struct {
    uint8_t players;          /* 3 or 4 */
    bool remove_jokers;       /* default true */
    bool remove_twos;         /* default true (48 card deck) */
    bool first_lead_spade3;   /* default true */
    bool must_beat;           /* default false: a player may always pass */
    uint16_t base_score;      /* points per card left, default 1 */
    uint16_t turn_seconds;    /* default 30 */
} pb_pdk_config_t;

typedef struct {
    pb_pdk_phase_t phase;
    pb_pdk_config_t cfg;
    uint8_t seats;
    pb_cards_t hands[PB_PDK_MAX_PLAYERS];
    uint8_t current;
    uint8_t last_player;   /* 0xFF = free lead */
    pb_combo_t last_combo;
    uint8_t passes;
    uint8_t remaining[PB_PDK_MAX_PLAYERS];

    uint8_t finish_order[PB_PDK_MAX_PLAYERS];
    uint8_t finished_count;
    bool finished;
    uint8_t winner;        /* 0xFF until somebody sheds everything */
    int32_t score_delta[PB_PDK_MAX_PLAYERS];
    uint16_t turns;
} pb_pdk_t;

void pb_pdk_config_default(pb_pdk_config_t *cfg, uint8_t players);

/* Deal a new round. `seed` makes the deal reproducible. */
void pb_pdk_start(pb_pdk_t *g, const pb_pdk_config_t *cfg, uint64_t seed);

bool pb_pdk_is_turn(const pb_pdk_t *g, uint8_t player);

/* Apply an action. Returns false with `reason` set when rejected. */
bool pb_pdk_action(pb_pdk_t *g, uint8_t player, const pb_pdk_action_t *action,
                   const char **reason);

int pb_pdk_legal_plays(const pb_pdk_t *g, uint8_t player, pb_combo_t *out, int out_max);

/* Score the finished round into score_delta[]. */
void pb_pdk_settle(pb_pdk_t *g);

#ifdef __cplusplus
}
#endif

#endif /* PB_PAODEKUAI_H */
