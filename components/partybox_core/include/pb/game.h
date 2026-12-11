/*
 * PartyBox core - uniform game adapter.
 *
 * The room layer only talks to `pb_game_t`; each game module (Dou Dizhu, Pao De
 * Kuai, …) is plugged in through this adapter so that the lobby, robots, timers
 * and protocol handling stay game agnostic.
 */
#ifndef PB_GAME_H
#define PB_GAME_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/config.h"
#include "pb/doudizhu.h"
#include "pb/guandan.h"
#include "pb/json.h"
#include "pb/mahjong.h"
#include "pb/niuniu.h"
#include "pb/paodekuai.h"
#include "pb/tiles.h"
#include "pb/zhajinhua.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    pb_game_id_t kind;
    uint8_t seats;
    uint16_t stake;
    uint16_t round_no;
    bool over;
    bool started;
    uint64_t seed;
    union {
        pb_ddz_t ddz;
        pb_pdk_t pdk;
        pb_zjh_t zjh;
        pb_gd_t gd;
        pb_mj_t mj;
        pb_nn_t nn;
    } u;
} pb_game_t;

/* Rules a room hands over when a round starts. */
typedef struct {
    pb_game_id_t game;
    uint8_t seats;          /* 0 = game default */
    uint16_t stake;         /* points per base unit */
    bool ddz_auto_bid;      /* start playing phase directly */
    bool pdk_remove_twos;   /* 48 card deck */
    bool pdk_remove_jokers;
    bool pdk_spade3_leads;
    uint8_t gd_level_no;    /* Guandan level carried over: 0 = 2 ... 12 = A */
} pb_round_rules_t;

/* True when the game module for `id` is available (Dou Dizhu, Pao De Kuai,
 * Zhajinhua, Guandan and Sichuan Mahjong). */
bool pb_game_available(pb_game_id_t id);

/* Number of seats the game supports by default. */
uint8_t pb_game_default_seats(pb_game_id_t id);

/* Seat range accepted by the game. */
void pb_game_seat_range(pb_game_id_t id, uint8_t *min_seats, uint8_t *max_seats);

/* Start a round. Returns false when the game is not implemented or the seat
 * count is out of range. */
bool pb_game_start(pb_game_t *g, const pb_round_rules_t *rules, uint64_t seed);

/* Apply a remote (human) action.
 *   type "play" with a card list, "pass", or "bid" with a value.
 *
 * `cards` is the 54-bit bitmap used by Dou Dizhu and Pao De Kuai. `tiles`
 * carries the same selection as a multi-deck set for the games whose deck does
 * not fit in 64 bits (Guandan, Sichuan Mahjong); a single card id is a valid
 * tile kind, so both views of the same input agree. Either may be NULL/0 when
 * the game at hand does not use it. */
bool pb_game_action(pb_game_t *g, uint8_t seat, const char *type, pb_cards_t cards,
                    const pb_tiles_t *tiles, uint8_t value, const char **reason);

/* Robots act through exactly the same entry points. Returns false when the bot
 * had no action to take (should not happen while the round is live). */
bool pb_game_bot_action(pb_game_t *g, uint8_t seat, const char **reason);

/* The same, for a seat the lobby plays on behalf of a human who timed out or
 * dropped. It never takes the optional reveals (欢乐斗地主 明牌): those turn a
 * private hand into table information and only the player may choose that. */
bool pb_game_bot_action_auto(pb_game_t *g, uint8_t seat, const char **reason);

/* Is it `seat`'s turn? */
bool pb_game_is_turn(const pb_game_t *g, uint8_t seat);

/* Seat that must act now, 0xFF when nobody. */
uint8_t pb_game_current_seat(const pb_game_t *g);

/* Per-seat private view; `out` receives JSON. `hand` receives the seat's cards
 * bitmap so the caller can render it without re-reading the engine. */
void pb_game_view(const pb_game_t *g, uint8_t seat, pb_json_t *out, pb_cards_t *hand);

/* Legal plays for the hint button. Writes up to `max` plays to `out`.
 *
 * A play is returned as a list of physical tile / card ids, so it works for
 * both the 54 card games and the multi-deck ones (Guandan). Duplicate ids are
 * meaningful: two copies of the same card id are two different tiles. */
#define PB_HINT_TILES 20

typedef struct {
    const char *type;                    /* combo name for the table display */
    uint8_t ids[PB_HINT_TILES];
    uint8_t count;
} pb_hint_t;

int pb_game_hint(const pb_game_t *g, uint8_t seat, pb_hint_t *out, int max);

/* Result accessors, valid after pb_game_over(). */
bool pb_game_over(const pb_game_t *g);
int32_t pb_game_score(const pb_game_t *g, uint8_t seat);
uint8_t pb_game_winner(const pb_game_t *g);

/* Final places of the round, `places[seat]` = 1..seats with 1 for first.
 *
 * The value comes from the game's own notion of order (the finish order of
 * Pao De Kuai and Guandan, the hu order of Mahjong, the landlord of Dou Dizhu)
 * rather than from the score, because the two disagree: in Guandan the winning
 * team can score the same as its losing opponents' unit and the first player
 * out is not always the highest scorer. Both members of a winning Guandan team
 * get place 1 (they won together).
 *
 * Returns false when the game has no ranking of its own (Zhajinhua, Niu Niu);
 * the caller then ranks by score. */
bool pb_game_places(const pb_game_t *g, uint8_t *places);

/* Number of cards a seat still holds. */
uint8_t pb_game_cards_left(const pb_game_t *g, uint8_t seat);

#ifdef __cplusplus
}
#endif

#endif /* PB_GAME_H */
