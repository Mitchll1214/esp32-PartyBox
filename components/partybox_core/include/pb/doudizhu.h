/*
 * PartyBox core - Dou Dizhu (3 player, one landlord against two farmers).
 *
 * The engine is a pure state machine: it never allocates, never blocks and
 * carries no ESP-IDF dependency. The network layer feeds it `pb_ddz_action_t`
 * values and turns the resulting events into protocol messages.
 *
 * Flow:
 *   PB_DDZ_DEALING -> PB_DDZ_BIDDING -> PB_DDZ_PLAYING -> PB_DDZ_OVER
 * With a config that sets `auto_bid` the bidding phase is skipped and the
 * landlord is chosen at random (or by the first player holding a rocket).
 */
#ifndef PB_DOUDIZHU_H
#define PB_DOUDIZHU_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/cards.h"
#include "pb/combo.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_DDZ_PLAYERS 3
#define PB_DDZ_BOTTOM 3
#define PB_DDZ_HAND 17
#define PB_DDZ_HAND_LANDLORD 20
#define PB_DDZ_MAX_TURNS 512
/* How many redeals a bidding round may go through before a landlord is forced.
 * Every seat can pass (不叫), and pb_ddz_redeal() resets the turn counter, so
 * without this cap a table where nobody ever bids would redeal for ever. */
#define PB_DDZ_MAX_REDEALS 3

typedef enum {
    PB_DDZ_PHASE_DEALING = 0,
    PB_DDZ_PHASE_BIDDING,
    PB_DDZ_PHASE_PLAYING,
    PB_DDZ_PHASE_OVER,
} pb_ddz_phase_t;

typedef enum {
    PB_DDZ_ACTION_BID = 0, /* value 0..3 (0 = pass on bidding) */
    PB_DDZ_ACTION_PLAY,    /* cards bitmap */
    PB_DDZ_ACTION_PASS,
    /* 欢乐斗地主: reveal the hand before the landlord is decided. Does not
     * consume the turn; each reveal doubles the round multiplier. */
    PB_DDZ_ACTION_SHOW,
} pb_ddz_action_type_t;

typedef struct {
    pb_ddz_action_type_t type;
    uint8_t value;      /* bid points for PB_DDZ_ACTION_BID */
    pb_cards_t cards;   /* cards for PB_DDZ_ACTION_PLAY */
} pb_ddz_action_t;

typedef struct {
    uint8_t player;
} pb_ddz_event_t;

typedef struct {
    /* Configuration */
    uint16_t base_score;    /* score unit per point bid, default 1 */
    uint8_t max_bid;        /* 1..3, default 3 */
    bool auto_bid;          /* skip bidding, pick landlord by rocket/first player */
    bool bomb_doubles;      /* every bomb/rocket doubles the multiplier */
    bool spring_doubles;    /* landlord wins without farmers playing a single card */
    /* 欢乐斗地主 明牌: a seat may reveal its hand before the landlord is
     * decided. Each reveal doubles the multiplier (腾讯规则里的"明牌加倍"). */
    bool show_doubles;
    uint16_t turn_seconds;  /* used by the network layer for timeouts */
} pb_ddz_config_t;

typedef struct {
    pb_ddz_phase_t phase;
    pb_ddz_config_t cfg;

    pb_cards_t hands[PB_DDZ_PLAYERS];
    pb_cards_t bottom;
    uint8_t landlord;          /* 255 until decided */
    uint8_t current;           /* player to act */
    uint8_t last_player;       /* last player that played, 255 = none */
    pb_combo_t last_combo;
    uint8_t passes;            /* consecutive passes since last play */

    /* Bidding */
    uint8_t bids[PB_DDZ_PLAYERS];
    uint8_t bid_high;          /* highest bid so far */
    uint8_t bid_leader;        /* player with the highest bid */
    uint8_t bid_count;         /* how many players have acted */
    uint8_t bid_acted;         /* bitmask of seats that have acted; a seat can
                                * bid 0 (不叫), so bids[] alone cannot tell
                                * "has not acted" from "passed" */
    uint8_t bid_redeals;       /* redeals this bidding round has gone through,
                                * carried across pb_ddz_redeal() */

    /* Bookkeeping */
    uint8_t bombs;             /* bombs + rockets played */
    bool farmer_played;        /* any farmer played a card */
    uint8_t played_cards[PB_DDZ_PLAYERS]; /* number of cards played per player */
    uint8_t plays[PB_DDZ_PLAYERS]; /* number of tricks played per player */
    uint16_t turns;            /* actions processed, guards against runaway loops */

    /* 明牌: seats that revealed their hand, and how often the multiplier has
     * been doubled for it. Kept separate from `multiplier` so the settlement
     * can recompute the total from the round's facts. */
    bool shown[PB_DDZ_PLAYERS];
    uint8_t show_count;

    /* Result */
    bool finished;
    uint8_t winner;            /* 255 = not decided */
    bool landlord_won;
    int32_t score_delta[PB_DDZ_PLAYERS];
    uint16_t multiplier;
} pb_ddz_t;

/* Fill in the default configuration. */
void pb_ddz_config_default(pb_ddz_config_t *cfg);

/* Reset the engine and deal a new round. `seed` drives both the shuffle and
 * automatic bidding, so a given seed always produces the same deal (used by the
 * tests). */
void pb_ddz_start(pb_ddz_t *g, const pb_ddz_config_t *cfg, uint64_t seed);

/* Apply an action from `player`. Returns true when the action was accepted;
 * `reason` receives a short static error string on rejection. */
bool pb_ddz_action(pb_ddz_t *g, uint8_t player, const pb_ddz_action_t *action,
                   const char **reason);

/* Is it `player`'s turn to act in the current phase? */
bool pb_ddz_is_turn(const pb_ddz_t *g, uint8_t player);

/* Cards that `player` may legally play right now. Returned as a bitmap of the
 * player's hand; used by the "hint" button and the robot. Returns 0 when the
 * player must pass (only when following). */
int pb_ddz_legal_plays(const pb_ddz_t *g, uint8_t player, pb_combo_t *out, int out_max);

/* 欢乐斗地主: may `player` reveal its hand right now? True only while the
 * landlord is still being decided, the rule is enabled and the seat has not
 * shown already. */
bool pb_ddz_can_show(const pb_ddz_t *g, uint8_t player);

/* Replace cards with a fresh deal but keep the configuration. */
void pb_ddz_redeal(pb_ddz_t *g, uint64_t seed);

/* Score that the round would settle at, given the current state. */
void pb_ddz_settle(pb_ddz_t *g);

#ifdef __cplusplus
}
#endif

#endif /* PB_DOUDIZHU_H */
