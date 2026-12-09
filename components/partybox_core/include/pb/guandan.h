/*
 * PartyBox core - Guandan (throwing eggs), 4 players in two partnerships.
 *
 * Two full decks (108 cards), 27 tiles each. Seats 0 and 2 are one team, seats
 * 1 and 3 the other. The game is played "at a level": the rank the team is
 * currently playing is the level card, which outranks A but ranks below the
 * small joker. A round ends as soon as one team has both of its players out.
 *
 * Combo set:
 *   single, pair, triple, triple+pair, straight (exactly 5), pair straight
 *   (exactly 3 pairs, "木板"), steel plate (exactly 2 consecutive triples),
 *   bomb (4..8 of a rank), straight flush (5 cards, same suit) and the four
 *   joker bomb. A-2-3-4-5 is the lowest straight; 2 may not appear in any
 *   other chain. Two jokers of the same size form a pair.
 *
 * Bomb strength, weakest first: 4 card bomb < 5 card bomb < straight flush <
 * 6 card bomb < 7 card bomb < 8 card bomb < four jokers.
 *
 * A team is "double downed" (双下) when both of its players finish last: the
 * winning team promotes 3 levels. 1st + 3rd promotes 2, 1st + 4th promotes 1.
 * When a player runs out and everybody else passes, the trick passes to that
 * player's partner ("接风") when the partner still holds tiles.
 *
 * Simplifications documented in docs/RULES.md: the wild-card rule for the heart
 * level card ("逢人配") is not implemented, the level card takes part in
 * straights at its natural position, and the opening lead is drawn from the
 * shuffle seed so no seat is favoured.
 */
#ifndef PB_GUANDAN_H
#define PB_GUANDAN_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/cards.h"
#include "pb/tiles.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_GD_MAX_PLAYERS 4
#define PB_GD_HAND 27
#define PB_GD_MAX_TURNS 2048
#define PB_GD_MAX_PLAYS 64

typedef enum {
    PB_GD_PHASE_DEALING = 0,
    PB_GD_PHASE_PLAYING,
    PB_GD_PHASE_OVER,
} pb_gd_phase_t;

typedef enum {
    PB_GD_NONE = 0,
    PB_GD_SINGLE,
    PB_GD_PAIR,
    PB_GD_TRIPLE,
    PB_GD_TRIPLE_PAIR,
    PB_GD_STRAIGHT,
    PB_GD_PAIR_STRAIGHT,
    PB_GD_STEEL_PLATE,
    PB_GD_BOMB,
    PB_GD_STRAIGHT_FLUSH,
    PB_GD_JOKER_BOMB,
} pb_gd_combo_type_t;

typedef struct {
    pb_gd_combo_type_t type;
    uint8_t main;      /* level aware power of the comparing rank, 0..14 */
    uint8_t count;     /* physical tiles */
    uint8_t chain;     /* number of consecutive rank groups */
    pb_tiles_t tiles;  /* the tiles that make it up */
} pb_gd_combo_t;

typedef struct {
    uint16_t base_score;  /* points per promoted level, default 10 */
    uint8_t level_no;     /* 0 = 2, 1 = 3, ... 12 = A, default 0 */
    uint16_t turn_seconds;
} pb_gd_config_t;

typedef struct {
    pb_gd_phase_t phase;
    pb_gd_config_t cfg;
    uint8_t seats;

    pb_tiles_t hands[PB_GD_MAX_PLAYERS];
    uint8_t hand_count[PB_GD_MAX_PLAYERS];

    uint8_t level_rank;   /* rank id of the level card, see pb_gd_level_rank() */
    uint8_t level_no;     /* 0..12, the same value as cfg.level_no after a round */

    uint8_t current;
    uint8_t last_player;  /* 0xFF = free lead */
    uint8_t passes;
    pb_gd_combo_t last_combo;

    uint8_t finish_order[PB_GD_MAX_PLAYERS];
    uint8_t finished_count;
    bool finished;
    uint8_t winner;       /* best placed seat of the winning team, 0xFF until decided */
    uint8_t winning_team; /* 0 = seats 0/2, 1 = seats 1/3 */
    uint8_t promoted;     /* levels the winning team gains, 0 when finished */
    bool match_over;      /* the winning team passed A */
    int32_t score_delta[PB_GD_MAX_PLAYERS];
    uint16_t turns;
} pb_gd_t;

void pb_gd_config_default(pb_gd_config_t *cfg);

/* Rank id of the level card: level 0 -> 2, 1 -> 3, ... 12 -> A. */
uint8_t pb_gd_level_rank(uint8_t level_no);

/* Deal a new round. `seed` makes the deal reproducible. */
void pb_gd_start(pb_gd_t *g, const pb_gd_config_t *cfg, uint64_t seed);

bool pb_gd_is_turn(const pb_gd_t *g, uint8_t seat);

/* Tiles still in `seat`'s hand. */
uint8_t pb_gd_cards_left(const pb_gd_t *g, uint8_t seat);

/* Recognise `tiles` as a Guandan combo at `level_rank`. */
bool pb_gd_parse(const pb_tiles_t *tiles, uint8_t level_rank, pb_gd_combo_t *out);

/* Can `candidate` beat `prev`? `prev` may be NULL for a free lead. */
bool pb_gd_beats(const pb_gd_combo_t *candidate, const pb_gd_combo_t *prev);

/* Apply an action: type "play" with a tile list or "pass". */
bool pb_gd_action(pb_gd_t *g, uint8_t seat, const char *type, const pb_tiles_t *tiles,
                  const char **reason);

/* Legal plays for `seat` right now. Returns the number written to `out`. */
int pb_gd_legal_plays(const pb_gd_t *g, uint8_t seat, pb_gd_combo_t *out, int out_max);

/* Robot decision for `seat`: writes the chosen play and returns true, or
 * returns false when the robot should pass. Deterministic for a given state.
 * Only call it when it is `seat`'s turn and the round is live. */
bool pb_gd_bot_choose(const pb_gd_t *g, uint8_t seat, pb_gd_combo_t *out);

const char *pb_gd_combo_name(pb_gd_combo_type_t type);

#ifdef __cplusplus
}
#endif

#endif /* PB_GUANDAN_H */
