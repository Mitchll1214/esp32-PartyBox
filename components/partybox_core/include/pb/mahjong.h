/*
 * PartyBox core - Sichuan Mahjong (血战到底), 4 players.
 *
 * Tiles: 108, three suits (characters 万, bamboo 条, dots 筒) x 9 ranks x 4
 * copies. There are no honours and no flowers. Tile kind ids are 0..26:
 *
 *   0..8    characters 1..9  (一万 .. 九万)
 *   9..17   bamboo     1..9  (一条 .. 九条)
 *   18..26  dots       1..9  (一筒 .. 九筒)
 *
 * The kind space is shared with `pb_tiles_t` (54 poker kinds), so a Guandan
 * hand and a Mahjong hand never mean the same thing: a game only uses one of
 * the two mappings.
 *
 * Round flow:
 *   DINGQUE  every seat picks the one suit it will give up (定缺). The dealer
 *            (drawn from the shuffle seed) picks first, then the turn runs
 *            clockwise; the round starts once all four seats have picked.
 *   PLAYING  tiles are drawn and discarded, with peng / gang / hu.
 *   OVER     a winner has been recorded and only one seat is still drawing,
 *            or the wall is empty.
 *
 * Rule simplifications, kept in sync with docs/RULES.md:
 *   - Only peng (碰) and gang (明杠 / 暗杠 / 补杠) are allowed; chi (吃) is not
 *     a Sichuan rule and is not implemented.
 *   - A seat must discard every tile of its missing suit before it may hu.
 *     A tile of the missing suit therefore cannot be penged or ganged.
 *   - 血战到底: a seat that hu's stops playing but the others continue. The
 *     round ends when one seat is left or the wall runs out.
 *   - Scoring is a simplification of the table rules: fan values are 1 (平胡),
 *     2 (对对胡), 4 (七对 / 金钩钓), 8 (龙七对), +3 for 清一色, +1 for 自摸 and
 *     +1 for 杠上花. A discarder pays one fan unit per winner; a self draw is
 *     paid by every other live seat.
 *   - 欢乐麻将 (the default, `pb_mj_config_t.joy_rules`):
 *       抢杠胡  a 补杠 opens a hu window before the kong stands; the robbed
 *               tile is paid by the seat that tried to kong it and the 碰
 *               stays a 碰.
 *       查花猪  on a drawn wall a seat still holding its 定缺 suit pays every
 *               clean seat four fan units.
 *       查大叫  on a drawn wall a seat that is not 听 pays every 听 seat the
 *               best fan that seat was waiting on.
 *     Turning `joy_rules` off restores the plain 四川麻将 settlement.
 *   - No 呼叫转移, no 过水, no 一炮多响 beyond the sequential pass windows
 *     described above (every candidate is asked in turn, so more than one seat
 *     can still hu from the same discard).
 */
#ifndef PB_MAHJONG_H
#define PB_MAHJONG_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/tiles.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_MJ_MAX_PLAYERS 4
#define PB_MJ_KINDS 27
#define PB_MJ_SUIT_KINDS 9
#define PB_MJ_WALL 108
#define PB_MJ_HAND 13
#define PB_MJ_MAX_MELDS 4
#define PB_MJ_MAX_DISCARDS 96
#define PB_MJ_MAX_TURNS 4096

typedef enum {
    PB_MJ_PHASE_DINGQUE = 0,
    PB_MJ_PHASE_PLAYING,
    PB_MJ_PHASE_OVER,
} pb_mj_phase_t;

typedef enum {
    PB_MJ_MELD_NONE = 0,
    PB_MJ_MELD_PENG,  /* 3 tiles, one of them from another seat */
    PB_MJ_MELD_GANG,  /* 4 tiles; always played as a 3 tile group plus a bonus */
} pb_mj_meld_type_t;

typedef struct {
    uint8_t type; /* pb_mj_meld_type_t */
    uint8_t kind;
    uint8_t from; /* seat that supplied the tile, 0xFF for a concealed gang */
} pb_mj_meld_t;

typedef enum {
    PB_MJ_HU_NONE = 0,
    PB_MJ_HU_PING,       /* 平胡 */
    PB_MJ_HU_DUIDUI,     /* 对对胡 */
    PB_MJ_HU_QINGYISE,   /* 清一色 */
    PB_MJ_HU_QINGDUI,    /* 清一色 + 对对胡 */
    PB_MJ_HU_QIDUI,      /* 七对 */
    PB_MJ_HU_LONGQIDUI,  /* 龙七对 */
    PB_MJ_HU_JINGOU,     /* 金钩钓 (all four melds exposed, single tile wait) */
} pb_mj_hu_type_t;

typedef struct {
    uint8_t seat;
    uint8_t kind;     /* tile that completed the hand */
    uint8_t from;     /* discarder, 0xFF for a self draw */
    pb_mj_hu_type_t type;
    uint8_t fan;
    bool zimo;
} pb_mj_win_t;

typedef enum {
    PB_MJ_PEND_NONE = 0,
    PB_MJ_PEND_HU,
    PB_MJ_PEND_PENG,
    PB_MJ_PEND_GANG,
    /* 欢乐麻将 抢杠胡: another seat declared a 补杠 and the table may claim the
     * tile. Only "hu" / "pass" are accepted in this window. */
    PB_MJ_PEND_QIANGGANG,
} pb_mj_pending_t;

typedef struct {
    uint16_t base_score; /* points per fan unit, default 10 */
    uint16_t turn_seconds;
    /* 欢乐麻将: adds 抢杠胡 and the end-of-round 查花猪 / 查大叫 settlement on
     * top of the Sichuan rules. On by default; turning it off gives the plain
     * 四川麻将 table back. */
    bool joy_rules;
} pb_mj_config_t;

typedef struct {
    pb_mj_phase_t phase;
    pb_mj_config_t cfg;
    uint8_t seats;

    uint8_t dealer;
    uint8_t dingque[PB_MJ_MAX_PLAYERS]; /* 0..2, 0xFF while undecided */

    pb_tiles_t hands[PB_MJ_MAX_PLAYERS];
    uint8_t hand_count[PB_MJ_MAX_PLAYERS];
    pb_mj_meld_t melds[PB_MJ_MAX_PLAYERS][PB_MJ_MAX_MELDS];
    uint8_t meld_count[PB_MJ_MAX_PLAYERS];

    uint8_t wall[PB_MJ_WALL];
    uint8_t wall_pos;

    uint8_t discards[PB_MJ_MAX_DISCARDS];
    uint8_t discard_from[PB_MJ_MAX_DISCARDS];
    uint8_t discard_count;

    uint8_t current;      /* seat that must act */
    bool drew;            /* the current seat already holds its drawn tile */
    bool gang_draw;       /* the current tile came from a gang replacement */
    bool must_discard;    /* a peng happened: discard without drawing */
    uint8_t last_draw;    /* kind just drawn, 0xFF when the seat penged */

    /* Response window opened by the last discard. */
    pb_mj_pending_t pending;
    uint8_t pending_kind;
    uint8_t pending_from;
    uint8_t pending_seat; /* seat being asked right now */
    uint8_t pending_mask; /* seats still to ask in this stage */
    uint8_t pending_stage; /* 0 = hu round, 1 = peng / gang round */

    bool hu[PB_MJ_MAX_PLAYERS];
    uint8_t hu_count;
    pb_mj_win_t wins[PB_MJ_MAX_PLAYERS];
    uint8_t win_count;

    /* 抢杠胡: a 补杠 that is suspended while the other seats answer. The tile
     * is still in `qg_seat`'s hand and the meld is still a 碰 until the window
     * closes without a claim. */
    bool qiang_gang;
    uint8_t qg_seat;
    uint8_t qg_kind;
    uint8_t qg_meld;

    /* 查花猪 / 查大叫 results, filled when the round ends. */
    bool flower_pig[PB_MJ_MAX_PLAYERS];
    bool ready[PB_MJ_MAX_PLAYERS];
    uint8_t flower_pig_count;

    bool finished;
    uint8_t winner; /* first seat that hu'd, 0xFF while live */
    int32_t score_delta[PB_MJ_MAX_PLAYERS];
    uint16_t turns;
} pb_mj_t;

void pb_mj_config_default(pb_mj_config_t *cfg);

/* Deal a fresh round and enter DINGQUE. `seed` makes the deal reproducible. */
void pb_mj_start(pb_mj_t *g, const pb_mj_config_t *cfg, uint64_t seed);

bool pb_mj_is_turn(const pb_mj_t *g, uint8_t seat);

/* Tiles still in `seat`'s hand. */
uint8_t pb_mj_cards_left(const pb_mj_t *g, uint8_t seat);

/* Tiles left in the wall. */
uint8_t pb_mj_wall_left(const pb_mj_t *g);

/* Suit of a tile kind, 0..2. */
uint8_t pb_mj_kind_suit(uint8_t kind);

/* Can `seat` complete its hand with `kind` (0xFF = use the hand as is)? */
bool pb_mj_can_hu(const pb_mj_t *g, uint8_t seat, uint8_t kind);

/* Is `seat` allowed to hu right now (self draw or an open response window)? */
bool pb_mj_can_hu_now(const pb_mj_t *g, uint8_t seat);

/* Apply an action:
 *   "dingque" value 0..2
 *   "discard" tiles holding exactly one kind
 *   "peng" / "gang" value = kind (and tiles may carry the same kind)
 *   "hu"
 *   "pass"   (decline a peng / gang / hu window)
 */
bool pb_mj_action(pb_mj_t *g, uint8_t seat, const char *type, const pb_tiles_t *tiles,
                  uint8_t value, const char **reason);

/* Robot decision for `seat`: performs one action and returns true, or returns
 * false when there is nothing to do. Deterministic for a given state. */
bool pb_mj_bot_action(pb_mj_t *g, uint8_t seat, const char **reason);

const char *pb_mj_hu_name(pb_mj_hu_type_t type);
const char *pb_mj_meld_name(pb_mj_meld_type_t type);

#ifdef __cplusplus
}
#endif

#endif /* PB_MAHJONG_H */
