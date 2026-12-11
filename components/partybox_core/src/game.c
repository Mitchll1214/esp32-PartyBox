#include "pb/game.h"

#include <string.h>

#include "pb/bot.h"
#include "pb/combo.h"

bool pb_game_available(pb_game_id_t id)
{
    switch (id) {
    case PB_GAME_DOUDIZHU:
    case PB_GAME_PAODEKUAI:
    case PB_GAME_ZHAJINHUA:
    case PB_GAME_GUANDAN:
    case PB_GAME_MAHJONG:
    case PB_GAME_NIUNIU:
        return true;
    default:
        return false;
    }
}

uint8_t pb_game_default_seats(pb_game_id_t id)
{
    switch (id) {
    case PB_GAME_DOUDIZHU:
        return 3;
    case PB_GAME_PAODEKUAI:
        return 3;
    case PB_GAME_ZHAJINHUA:
        return 4;
    case PB_GAME_GUANDAN:
        return 4;
    case PB_GAME_MAHJONG:
        return 4;
    case PB_GAME_NIUNIU:
        return 4;
    default:
        return 0;
    }
}

void pb_game_seat_range(pb_game_id_t id, uint8_t *min_seats, uint8_t *max_seats)
{
    uint8_t mn = 0, mx = 0;
    switch (id) {
    case PB_GAME_DOUDIZHU:
        mn = mx = 3;
        break;
    case PB_GAME_PAODEKUAI:
        mn = 3;
        mx = 4;
        break;
    case PB_GAME_ZHAJINHUA:
        mn = 2;
        mx = 6;
        break;
    case PB_GAME_GUANDAN:
        mn = mx = 4;
        break;
    case PB_GAME_MAHJONG:
        mn = mx = 4;
        break;
    case PB_GAME_NIUNIU:
        mn = 2;
        mx = 6;
        break;
    default:
        break;
    }
    if (min_seats) {
        *min_seats = mn;
    }
    if (max_seats) {
        *max_seats = mx;
    }
}

bool pb_game_start(pb_game_t *g, const pb_round_rules_t *rules, uint64_t seed)
{
    if (!g || !rules || !pb_game_available(rules->game)) {
        return false;
    }
    uint8_t mn, mx;
    pb_game_seat_range(rules->game, &mn, &mx);
    uint8_t seats = rules->seats ? rules->seats : pb_game_default_seats(rules->game);
    if (seats < mn || seats > mx) {
        return false;
    }
    memset(g, 0, sizeof(*g));
    g->kind = rules->game;
    g->seats = seats;
    g->stake = rules->stake ? rules->stake : 10;
    g->round_no = 1;
    g->seed = seed;
    g->started = true;

    if (rules->game == PB_GAME_DOUDIZHU) {
        pb_ddz_config_t cfg;
        pb_ddz_config_default(&cfg);
        cfg.auto_bid = rules->ddz_auto_bid;
        cfg.base_score = g->stake;
        pb_ddz_start(&g->u.ddz, &cfg, seed);
        return true;
    }
    if (rules->game == PB_GAME_PAODEKUAI) {
        pb_pdk_config_t cfg;
        pb_pdk_config_default(&cfg, seats);
        cfg.remove_twos = rules->pdk_remove_twos;
        cfg.remove_jokers = rules->pdk_remove_jokers;
        cfg.first_lead_spade3 = rules->pdk_spade3_leads;
        cfg.base_score = g->stake;
        pb_pdk_start(&g->u.pdk, &cfg, seed);
        return true;
    }
    if (rules->game == PB_GAME_ZHAJINHUA) {
        pb_zjh_config_t cfg;
        pb_zjh_config_default(&cfg, seats);
        cfg.ante = g->stake;
        pb_zjh_start(&g->u.zjh, &cfg, seed);
        return true;
    }
    if (rules->game == PB_GAME_MAHJONG) {
        pb_mj_config_t cfg;
        pb_mj_config_default(&cfg);
        cfg.base_score = g->stake;
        pb_mj_start(&g->u.mj, &cfg, seed);
        return true;
    }
    if (rules->game == PB_GAME_GUANDAN) {
        pb_gd_config_t cfg;
        pb_gd_config_default(&cfg);
        cfg.base_score = g->stake;
        cfg.level_no = rules->gd_level_no > 12 ? 12 : rules->gd_level_no;
        pb_gd_start(&g->u.gd, &cfg, seed);
        return true;
    }
    if (rules->game == PB_GAME_NIUNIU) {
        pb_nn_config_t cfg;
        pb_nn_config_default(&cfg, seats);
        cfg.base_score = g->stake;
        pb_nn_start(&g->u.nn, &cfg, seed);
        return true;
    }
    return false;
}

static void build_bot_view(const pb_game_t *g, uint8_t seat, pb_bot_view_t *view)
{
    memset(view, 0, sizeof(*view));
    view->self_seat = seat;
    view->seat_count = g->seats;
    if (g->kind == PB_GAME_DOUDIZHU) {
        view->hand_cards = (uint8_t)pb_cards_count(g->u.ddz.hands[seat]);
        for (uint8_t s = 0; s < g->seats; s++) {
            view->opponent_cards[s] = (uint8_t)pb_cards_count(g->u.ddz.hands[s]);
            /* In Dou Dizhu the two farmers are team-mates. */
            view->teammate[s] = (g->u.ddz.landlord != seat) && (g->u.ddz.landlord != s) &&
                                (g->u.ddz.landlord != 0xFF);
        }
    } else if (g->kind == PB_GAME_PAODEKUAI) {
        view->hand_cards = (uint8_t)pb_cards_count(g->u.pdk.hands[seat]);
        for (uint8_t s = 0; s < g->seats; s++) {
            view->opponent_cards[s] = g->u.pdk.remaining[s];
        }
    } else if (g->kind == PB_GAME_ZHAJINHUA) {
        view->hand_cards = pb_zjh_cards_left(&g->u.zjh, seat);
        for (uint8_t s = 0; s < g->seats; s++) {
            view->opponent_cards[s] = pb_zjh_cards_left(&g->u.zjh, s);
        }
    } else if (g->kind == PB_GAME_GUANDAN) {
        view->hand_cards = pb_gd_cards_left(&g->u.gd, seat);
        for (uint8_t s = 0; s < g->seats; s++) {
            view->opponent_cards[s] = pb_gd_cards_left(&g->u.gd, s);
            /* Seats 0/2 and 1/3 play together. */
            view->teammate[s] = ((s & 1u) == (seat & 1u)) && s != seat;
        }
    } else if (g->kind == PB_GAME_MAHJONG) {
        view->hand_cards = pb_mj_cards_left(&g->u.mj, seat);
        for (uint8_t s = 0; s < g->seats; s++) {
            view->opponent_cards[s] = pb_mj_cards_left(&g->u.mj, s);
        }
    } else if (g->kind == PB_GAME_NIUNIU) {
        view->hand_cards = pb_nn_cards_left(&g->u.nn, seat);
        for (uint8_t s = 0; s < g->seats; s++) {
            view->opponent_cards[s] = pb_nn_cards_left(&g->u.nn, s);
        }
    }
}

/* Zhajinhua robot. It only "sees" its own cards after it has paid to look, which
 * keeps the robot bound by the same information rules as a human. Before that
 * the decision comes from the table state alone (round, stake, seat), so it is
 * fully deterministic. */
static bool zjh_bot_action(pb_game_t *g, uint8_t seat, const char **reason)
{
    pb_zjh_t *z = &g->u.zjh;
    if (!pb_zjh_is_turn(z, seat)) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    pb_zjh_action_t a;
    memset(&a, 0, sizeof(a));

    /* Decide on looking first. Cheap blinds are worth seeing; deep into a hand
     * the robot always looks before it commits more chips. */
    const uint32_t ante = z->cfg.ante;
    const bool late = (z->round >= 2) || (z->stake >= ante * 4u);
    const bool unlucky = ((seat + z->round + (uint8_t)z->stake) % 3u) == 0;
    if (!z->looked[seat] && (late || unlucky)) {
        a.type = PB_ZJH_ACTION_LOOK;
        return pb_zjh_action(z, seat, &a, reason);
    }

    pb_zjh_hand_t hand;
    bool have = pb_zjh_eval(z->hands[seat], &hand);
    /* Before looking, the robot plays the blinds as if they were average. */
    int strength = have && z->looked[seat] ? (int)hand.type * 10 + (int)hand.high : 40;

    uint32_t call = pb_zjh_call_cost(z, seat);
    const bool expensive = call >= ante * 4u;

    if (strength < 15) {
        /* Weak: fold once the stakes are meaningful, otherwise see one more. */
        a.type = expensive ? PB_ZJH_ACTION_FOLD : PB_ZJH_ACTION_CALL;
        return pb_zjh_action(z, seat, &a, reason);
    }
    if (z->active_count == 2 && strength >= 40) {
        /* Heads up with a strong hand: force the showdown. */
        for (uint8_t s = 0; s < z->seats; s++) {
            if (s != seat && !z->folded[s]) {
                a.type = PB_ZJH_ACTION_COMPARE;
                a.value = s;
                return pb_zjh_action(z, seat, &a, reason);
            }
        }
    }
    if (strength >= 45 && (uint8_t)((seat + z->round) % 3u) != 0) {
        uint8_t units = (uint8_t)(z->stake / ante + 1u);
        if (units < z->cfg.max_raise_units && units > z->stake / ante) {
            a.type = PB_ZJH_ACTION_RAISE;
            a.value = units;
            if (pb_zjh_action(z, seat, &a, reason)) {
                return true;
            }
        }
    }
    a.type = PB_ZJH_ACTION_CALL;
    return pb_zjh_action(z, seat, &a, reason);
}

static bool game_bot_action(pb_game_t *g, uint8_t seat, bool allow_show, const char **reason);

bool pb_game_bot_action(pb_game_t *g, uint8_t seat, const char **reason)
{
    return game_bot_action(g, seat, true, reason);
}

bool pb_game_bot_action_auto(pb_game_t *g, uint8_t seat, const char **reason)
{
    return game_bot_action(g, seat, false, reason);
}

static bool game_bot_action(pb_game_t *g, uint8_t seat, bool allow_show, const char **reason)
{
    if (!g || !g->started || g->over) {
        return false;
    }
    pb_bot_view_t view;
    build_bot_view(g, seat, &view);

    if (g->kind == PB_GAME_DOUDIZHU) {
        pb_ddz_t *d = &g->u.ddz;
        if (!pb_ddz_is_turn(d, seat)) {
            if (reason) {
                *reason = "not your turn";
            }
            return false;
        }
        if (d->phase == PB_DDZ_PHASE_BIDDING) {
            uint8_t counts[PB_RANK_COUNT];
            pb_rank_counts(d->hands[seat], counts);
            /* 欢乐斗地主 明牌: only a hand worth 3 points reveals itself. The
             * reveal doubles the whole table, so a weak hand would just be
             * handing the farmers a bigger loss. A seat played on behalf of a
             * human (`allow_show == false`) never reveals: the player owns that
             * decision. */
            if (allow_show && pb_ddz_can_show(d, seat)) {
                int strength = counts[PB_RANK_JOKER_BIG] * 4 + counts[PB_RANK_JOKER_SMALL] * 3 +
                               counts[PB_RANK_2] * 2 + counts[PB_RANK_A];
                if (strength >= 14) {
                    pb_ddz_action_t show = {.type = PB_DDZ_ACTION_SHOW, .value = 0, .cards = 0};
                    return pb_ddz_action(d, seat, &show, reason);
                }
            }
            uint8_t bid = pb_bot_ddz_bid(counts, d->bid_high, d->cfg.max_bid);
            pb_ddz_action_t a = {.type = PB_DDZ_ACTION_BID, .value = bid, .cards = 0};
            return pb_ddz_action(d, seat, &a, reason);
        }
        pb_combo_t plays[PB_DDZ_PHASE_OVER + 64];
        int n = pb_combo_find_plays(d->hands[seat], &d->last_combo,
                                    pb_combo_rules_doudizhu_default(), plays,
                                    (int)(sizeof(plays) / sizeof(plays[0])));
        const bool free_lead = (d->last_player == 0xFF) || (d->last_player == seat);
        pb_combo_t chosen;
        bool take = false;
        if (free_lead) {
            take = pb_bot_choose_lead(plays, n, &view, &chosen);
        } else {
            take = pb_bot_choose_follow(plays, n, &d->last_combo, &view, &chosen);
        }
        if (!take) {
            pb_ddz_action_t a = {.type = PB_DDZ_ACTION_PASS, .value = 0, .cards = 0};
            return pb_ddz_action(d, seat, &a, reason);
        }
        pb_ddz_action_t a = {.type = PB_DDZ_ACTION_PLAY, .value = 0, .cards = chosen.cards};
        return pb_ddz_action(d, seat, &a, reason);
    }

    if (g->kind == PB_GAME_ZHAJINHUA) {
        return zjh_bot_action(g, seat, reason);
    }

    if (g->kind == PB_GAME_MAHJONG) {
        return pb_mj_bot_action(&g->u.mj, seat, reason);
    }

    if (g->kind == PB_GAME_NIUNIU) {
        pb_nn_t *nn = &g->u.nn;
        if (!pb_nn_is_turn(nn, seat)) {
            if (reason) {
                *reason = "not your turn";
            }
            return false;
        }
        /* The robot bets more units the better its own hand looks. It sees its
         * own cards only, exactly like a human at the table. */
        const pb_nn_hand_t *hand = &nn->eval[seat];
        uint8_t units = 1;
        if (hand->type >= PB_NN_BULL_BULL) {
            units = nn->cfg.max_bet_units;
        } else if (hand->type >= PB_NN_BULL_7) {
            units = (uint8_t)((nn->cfg.max_bet_units + 1) / 2);
        } else if (hand->type == PB_NN_NONE) {
            units = 1;
        } else {
            units = 2;
        }
        if (units < 1) {
            units = 1;
        }
        pb_nn_action_t a = {.type = PB_NN_ACTION_BET, .value = units};
        return pb_nn_action(nn, seat, &a, reason);
    }

    if (g->kind == PB_GAME_GUANDAN) {
        pb_gd_t *gd = &g->u.gd;
        if (!pb_gd_is_turn(gd, seat)) {
            if (reason) {
                *reason = "not your turn";
            }
            return false;
        }
        pb_gd_combo_t chosen;
        if (!pb_gd_bot_choose(gd, seat, &chosen)) {
            /* Leading seat has no legal play left: nothing to do. */
            if (gd->last_player == 0xFF || gd->last_player == seat) {
                if (reason) {
                    *reason = "no legal play";
                }
                return false;
            }
            return pb_gd_action(gd, seat, "pass", NULL, reason);
        }
        return pb_gd_action(gd, seat, "play", &chosen.tiles, reason);
    }

    pb_pdk_t *p = &g->u.pdk;
    if (!pb_pdk_is_turn(p, seat)) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    pb_combo_t plays[96];
    int n = pb_pdk_legal_plays(p, seat, plays, (int)(sizeof(plays) / sizeof(plays[0])));
    const bool free_lead = (p->last_player == 0xFF) || (p->last_player == seat);
    pb_combo_t chosen;
    bool take;
    if (free_lead) {
        take = pb_bot_choose_lead(plays, n, &view, &chosen);
    } else {
        take = pb_bot_choose_follow(plays, n, &p->last_combo, &view, &chosen);
    }
    if (!take) {
        pb_pdk_action_t a = {.type = PB_PDK_ACTION_PASS, .cards = 0};
        return pb_pdk_action(p, seat, &a, reason);
    }
    pb_pdk_action_t a = {.type = PB_PDK_ACTION_PLAY, .cards = chosen.cards};
    return pb_pdk_action(p, seat, &a, reason);
}

bool pb_game_action(pb_game_t *g, uint8_t seat, const char *type, pb_cards_t cards,
                    const pb_tiles_t *tiles, uint8_t value, const char **reason)
{
    if (reason) {
        *reason = NULL;
    }
    if (!g || !g->started || g->over || !type) {
        if (reason) {
            *reason = "no round in progress";
        }
        return false;
    }
    if (seat >= g->seats) {
        if (reason) {
            *reason = "bad seat";
        }
        return false;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        pb_ddz_action_t a;
        memset(&a, 0, sizeof(a));
        if (strcmp(type, "bid") == 0) {
            a.type = PB_DDZ_ACTION_BID;
            a.value = value;
        } else if (strcmp(type, "play") == 0) {
            a.type = PB_DDZ_ACTION_PLAY;
            a.cards = cards;
        } else if (strcmp(type, "pass") == 0) {
            a.type = PB_DDZ_ACTION_PASS;
        } else if (strcmp(type, "show") == 0) {
            /* 欢乐斗地主 明牌: doubles the round and hands nothing else to the
             * seat, so it only exists while the 叫分 round is open. */
            a.type = PB_DDZ_ACTION_SHOW;
        } else {
            if (reason) {
                *reason = "unknown action";
            }
            return false;
        }
        return pb_ddz_action(&g->u.ddz, seat, &a, reason);
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        pb_pdk_action_t a;
        memset(&a, 0, sizeof(a));
        if (strcmp(type, "play") == 0) {
            a.type = PB_PDK_ACTION_PLAY;
            a.cards = cards;
        } else if (strcmp(type, "pass") == 0) {
            a.type = PB_PDK_ACTION_PASS;
        } else if (strcmp(type, "bid") == 0) {
            if (reason) {
                *reason = "paodekuai has no bidding";
            }
            return false;
        } else {
            if (reason) {
                *reason = "unknown action";
            }
            return false;
        }
        return pb_pdk_action(&g->u.pdk, seat, &a, reason);
    }
    if (g->kind == PB_GAME_ZHAJINHUA) {
        pb_zjh_action_t a;
        memset(&a, 0, sizeof(a));
        if (strcmp(type, "look") == 0) {
            a.type = PB_ZJH_ACTION_LOOK;
        } else if (strcmp(type, "call") == 0) {
            a.type = PB_ZJH_ACTION_CALL;
        } else if (strcmp(type, "raise") == 0) {
            a.type = PB_ZJH_ACTION_RAISE;
            a.value = value;
        } else if (strcmp(type, "fold") == 0) {
            a.type = PB_ZJH_ACTION_FOLD;
        } else if (strcmp(type, "compare") == 0) {
            a.type = PB_ZJH_ACTION_COMPARE;
            a.value = value;
        } else {
            if (reason) {
                *reason = "unknown action";
            }
            return false;
        }
        return pb_zjh_action(&g->u.zjh, seat, &a, reason);
    }
    if (g->kind == PB_GAME_GUANDAN) {
        if (strcmp(type, "play") == 0) {
            return pb_gd_action(&g->u.gd, seat, "play", tiles, reason);
        }
        if (strcmp(type, "pass") == 0) {
            return pb_gd_action(&g->u.gd, seat, "pass", NULL, reason);
        }
        if (reason) {
            *reason = "unknown action";
        }
        return false;
    }
    if (g->kind == PB_GAME_MAHJONG) {
        /* Mahjong speaks its own verbs; the card / tile arguments are passed
         * through so "discard" can carry the chosen tile. */
        return pb_mj_action(&g->u.mj, seat, type, tiles, value, reason);
    }
    if (g->kind == PB_GAME_NIUNIU) {
        if (strcmp(type, "bet") != 0) {
            if (reason) {
                *reason = "unknown action";
            }
            return false;
        }
        pb_nn_action_t a = {.type = PB_NN_ACTION_BET, .value = value};
        return pb_nn_action(&g->u.nn, seat, &a, reason);
    }
    if (reason) {
        *reason = "game not implemented";
    }
    return false;
}

bool pb_game_is_turn(const pb_game_t *g, uint8_t seat)
{
    if (!g || !g->started || g->over) {
        return false;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        return pb_ddz_is_turn(&g->u.ddz, seat);
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        return pb_pdk_is_turn(&g->u.pdk, seat);
    }
    if (g->kind == PB_GAME_ZHAJINHUA) {
        return pb_zjh_is_turn(&g->u.zjh, seat);
    }
    if (g->kind == PB_GAME_GUANDAN) {
        return pb_gd_is_turn(&g->u.gd, seat);
    }
    if (g->kind == PB_GAME_MAHJONG) {
        return pb_mj_is_turn(&g->u.mj, seat);
    }
    if (g->kind == PB_GAME_NIUNIU) {
        return pb_nn_is_turn(&g->u.nn, seat);
    }
    return false;
}

uint8_t pb_game_current_seat(const pb_game_t *g)
{
    if (!g || !g->started || g->over) {
        return 0xFF;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        return g->u.ddz.current;
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        return g->u.pdk.current;
    }
    if (g->kind == PB_GAME_ZHAJINHUA) {
        return g->u.zjh.finished ? 0xFF : g->u.zjh.current;
    }
    if (g->kind == PB_GAME_GUANDAN) {
        return g->u.gd.finished ? 0xFF : g->u.gd.current;
    }
    if (g->kind == PB_GAME_MAHJONG) {
        const pb_mj_t *m = &g->u.mj;
        if (m->finished) {
            return 0xFF;
        }
        return m->pending != PB_MJ_PEND_NONE ? m->pending_seat : m->current;
    }
    if (g->kind == PB_GAME_NIUNIU) {
        return g->u.nn.finished ? 0xFF : g->u.nn.current;
    }
    return 0xFF;
}

bool pb_game_over(const pb_game_t *g)
{
    if (!g || !g->started) {
        return false;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        return g->u.ddz.finished;
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        return g->u.pdk.finished;
    }
    if (g->kind == PB_GAME_ZHAJINHUA) {
        return g->u.zjh.finished;
    }
    if (g->kind == PB_GAME_GUANDAN) {
        return g->u.gd.finished;
    }
    if (g->kind == PB_GAME_MAHJONG) {
        return g->u.mj.finished;
    }
    if (g->kind == PB_GAME_NIUNIU) {
        return g->u.nn.finished;
    }
    return false;
}

int32_t pb_game_score(const pb_game_t *g, uint8_t seat)
{
    if (!g || seat >= g->seats) {
        return 0;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        return g->u.ddz.score_delta[seat];
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        return g->u.pdk.score_delta[seat];
    }
    if (g->kind == PB_GAME_ZHAJINHUA) {
        return g->u.zjh.score_delta[seat];
    }
    if (g->kind == PB_GAME_GUANDAN) {
        return g->u.gd.score_delta[seat];
    }
    if (g->kind == PB_GAME_MAHJONG) {
        return g->u.mj.score_delta[seat];
    }
    if (g->kind == PB_GAME_NIUNIU) {
        return g->u.nn.score_delta[seat];
    }
    return 0;
}

uint8_t pb_game_winner(const pb_game_t *g)
{
    if (!g || !g->started) {
        return 0xFF;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        return g->u.ddz.winner;
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        return g->u.pdk.winner;
    }
    if (g->kind == PB_GAME_ZHAJINHUA) {
        return g->u.zjh.winner;
    }
    if (g->kind == PB_GAME_GUANDAN) {
        return g->u.gd.winner;
    }
    if (g->kind == PB_GAME_MAHJONG) {
        return g->u.mj.winner;
    }
    if (g->kind == PB_GAME_NIUNIU) {
        return g->u.nn.winner;
    }
    return 0xFF;
}

/* Guandan teams: seats 0/2 and 1/3. */
#define GAME_GD_TEAM(seat) ((uint8_t)((seat) & 1u))

bool pb_game_places(const pb_game_t *g, uint8_t *places)
{
    if (!g || !places || !g->started || !pb_game_over(g) || g->seats == 0) {
        return false;
    }
    /* Zhajinhua and Niu Niu settle purely on chips: no ranking of their own. */
    if (g->kind == PB_GAME_ZHAJINHUA || g->kind == PB_GAME_NIUNIU) {
        return false;
    }
    /* 0 marks a seat whose place is not decided yet. */
    for (uint8_t s = 0; s < g->seats; s++) {
        places[s] = 0;
    }

    if (g->kind == PB_GAME_PAODEKUAI) {
        const pb_pdk_t *p = &g->u.pdk;
        uint8_t next = 1;
        for (uint8_t i = 0; i < p->finished_count && i < g->seats; i++) {
            uint8_t seat = p->finish_order[i];
            if (seat < g->seats && places[seat] == 0) {
                places[seat] = next++;
            }
        }
        for (uint8_t s = 0; s < g->seats; s++) {
            if (places[s] == 0) {
                places[s] = next++;
            }
        }
        return true;
    }
    if (g->kind == PB_GAME_GUANDAN) {
        /* Guandan is won by a pair, so both seats of the winning team get place
         * 1. Ranking them 1 and 3 would credit a win to only one half of the
         * pair and invent an order inside a team that plays as one. */
        const pb_gd_t *d = &g->u.gd;
        uint8_t team = d->winning_team;
        uint8_t next = 2;
        for (uint8_t s = 0; s < g->seats; s++) {
            if (GAME_GD_TEAM(s) == team) {
                places[s] = 1;
            }
        }
        for (uint8_t i = 0; i < d->finished_count && i < g->seats; i++) {
            uint8_t seat = d->finish_order[i];
            if (seat < g->seats && places[seat] == 0) {
                places[seat] = next++;
            }
        }
        for (uint8_t s = 0; s < g->seats; s++) {
            if (places[s] == 0) {
                places[s] = next++;
            }
        }
        return true;
    }
    if (g->kind == PB_GAME_MAHJONG) {
        const pb_mj_t *m = &g->u.mj;
        /* An exhausted wall hands nobody a win (流局). Every place stays 0, so
         * no seat gets a rank and the leaderboard counts no victory: ranking by
         * seat number would hand place 1 to seat 0, i.e. invent a winner. */
        if (m->win_count == 0) {
            return true;
        }
        /* Seats that hu'd rank above the seats that did not, in hu order. */
        uint8_t next = 1;
        for (uint8_t i = 0; i < m->win_count && i < g->seats; i++) {
            uint8_t seat = m->wins[i].seat;
            if (seat < g->seats && places[seat] == 0) {
                places[seat] = next++;
            }
        }
        for (uint8_t s = 0; s < g->seats; s++) {
            if (places[s] == 0) {
                places[s] = next++;
            }
        }
        return true;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        const pb_ddz_t *d = &g->u.ddz;
        uint8_t landlord = d->landlord;
        if (landlord >= g->seats || d->winner >= g->seats) {
            return false;
        }
        /* The two farmers are a team: they win and lose together, so they share
         * a place instead of being split by seat number. */
        for (uint8_t s = 0; s < g->seats; s++) {
            bool is_landlord = (s == landlord);
            places[s] = (d->landlord_won == is_landlord) ? 1 : 2;
        }
        return true;
    }
    return false;
}

uint8_t pb_game_cards_left(const pb_game_t *g, uint8_t seat)
{
    if (!g || seat >= g->seats) {
        return 0;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        return (uint8_t)pb_cards_count(g->u.ddz.hands[seat]);
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        return g->u.pdk.remaining[seat];
    }
    if (g->kind == PB_GAME_ZHAJINHUA) {
        return pb_zjh_cards_left(&g->u.zjh, seat);
    }
    if (g->kind == PB_GAME_GUANDAN) {
        return pb_gd_cards_left(&g->u.gd, seat);
    }
    if (g->kind == PB_GAME_MAHJONG) {
        return pb_mj_cards_left(&g->u.mj, seat);
    }
    if (g->kind == PB_GAME_NIUNIU) {
        return pb_nn_cards_left(&g->u.nn, seat);
    }
    return 0;
}

/* A 20 card hand can produce more than fifty legal leads, so the candidate
 * buffer has to hold every one of them before the best is known. */
#define PB_HINT_CANDIDATES 64

/* Cards that would be left unable to form anything: a rank the play takes one
 * card from while the hand keeps a single copy behind. Cutting a pair into a
 * lone low card is exactly what used to strand a 3 at the end of the hand. */
static int hint_orphans(pb_cards_t hand, pb_cards_t cards)
{
    uint8_t counts[PB_RANK_COUNT];
    pb_rank_counts(hand & ~cards, counts);
    int orphans = 0;
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (counts[r] == 1) {
            orphans++;
        }
    }
    return orphans;
}

/* Higher is a better suggestion. Emptying the hand comes first, then keeping
 * the rest of the hand whole, then shedding many cards, then saving the big
 * ones. Bombs sink because a hint should not talk the player into spending
 * them on a trick worth nothing. */
static int hint_score(const pb_combo_t *c, pb_cards_t hand, int hand_cards)
{
    int score = 0;
    if (c->count == hand_cards) {
        score += 1000;
    }
    score += (int)c->count * 10;
    score -= (int)c->main_rank;
    score -= hint_orphans(hand, c->cards) * 8;
    if (c->type == PB_COMBO_BOMB) {
        score -= 120;
    } else if (c->type == PB_COMBO_ROCKET) {
        score -= 200;
    }
    return score;
}

/* Order `plays` best first and convert the leading `max` of them. */
static int hint_output(pb_combo_t *plays, int n, pb_cards_t hand, pb_hint_t *out, int max)
{
    int hand_cards = pb_cards_count(hand);
    uint8_t order[PB_HINT_CANDIDATES];
    int16_t score[PB_HINT_CANDIDATES];
    if (n > PB_HINT_CANDIDATES) {
        n = PB_HINT_CANDIDATES;
    }
    for (int i = 0; i < n; i++) {
        order[i] = (uint8_t)i;
        score[i] = (int16_t)hint_score(&plays[i], hand, hand_cards);
    }
    /* Stable insertion sort: equal scores stay in the enumerator's order. */
    for (int i = 1; i < n; i++) {
        uint8_t key = order[i];
        int j = i - 1;
        while (j >= 0 && score[order[j]] < score[key]) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }
    int out_n = n < max ? n : max;
    for (int i = 0; i < out_n; i++) {
        const pb_combo_t *c = &plays[order[i]];
        out[i].type = pb_combo_type_name(c->type);
        out[i].count = (uint8_t)pb_cards_to_array(c->cards, out[i].ids, PB_HINT_TILES);
    }
    return out_n;
}

int pb_game_hint(const pb_game_t *g, uint8_t seat, pb_hint_t *out, int max)
{
    if (!g || !out || max <= 0 || !g->started || g->over) {
        return 0;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        pb_combo_t plays[PB_HINT_CANDIDATES];
        int n = pb_ddz_legal_plays(&g->u.ddz, seat, plays, PB_HINT_CANDIDATES);
        return hint_output(plays, n, g->u.ddz.hands[seat], out, max);
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        pb_combo_t plays[PB_HINT_CANDIDATES];
        int n = pb_pdk_legal_plays(&g->u.pdk, seat, plays, PB_HINT_CANDIDATES);
        return hint_output(plays, n, g->u.pdk.hands[seat], out, max);
    }
    if (g->kind == PB_GAME_GUANDAN) {
        pb_gd_combo_t plays[16];
        int cap = max < (int)(sizeof(plays) / sizeof(plays[0])) ? max
                                                               : (int)(sizeof(plays) / sizeof(plays[0]));
        int n = pb_gd_legal_plays(&g->u.gd, seat, plays, cap);
        for (int i = 0; i < n; i++) {
            out[i].type = pb_gd_combo_name(plays[i].type);
            out[i].count = (uint8_t)pb_tiles_expand(&plays[i].tiles, out[i].ids, PB_HINT_TILES);
        }
        return n;
    }
    return 0;
}

static void emit_cards(pb_json_t *out, const char *key, pb_cards_t cards)
{
    uint8_t ids[PB_CARD_COUNT];
    int n = pb_cards_to_array(cards, ids, PB_CARD_COUNT);
    pb_json_key(out, key);
    pb_json_arr_open(out);
    for (int i = 0; i < n; i++) {
        pb_json_int(out, ids[i]);
    }
    pb_json_arr_close(out);
}

/* Guandan hands do not fit in a bitmap: expand the tile set, repeated ids
 * included. */
static void emit_tiles(pb_json_t *out, const char *key, const pb_tiles_t *tiles)
{
    uint8_t ids[PB_GD_HAND];
    int n = pb_tiles_expand(tiles, ids, PB_GD_HAND);
    pb_json_key(out, key);
    pb_json_arr_open(out);
    for (int i = 0; i < n; i++) {
        pb_json_int(out, ids[i]);
    }
    pb_json_arr_close(out);
}

void pb_game_view(const pb_game_t *g, uint8_t seat, pb_json_t *out, pb_cards_t *hand)
{
    if (hand) {
        *hand = 0;
    }
    pb_json_obj_open(out);
    pb_json_key(out, "game");
    pb_json_str(out, pb_game_slug(g->kind));
    pb_json_key(out, "seats");
    pb_json_int(out, g->seats);
    pb_json_key(out, "stake");
    pb_json_int(out, g->stake);
    pb_json_key(out, "round");
    pb_json_int(out, g->round_no);

    if (g->kind == PB_GAME_DOUDIZHU) {
        const pb_ddz_t *d = &g->u.ddz;
        const char *phase = d->phase == PB_DDZ_PHASE_BIDDING ? "bidding"
                            : d->phase == PB_DDZ_PHASE_PLAYING ? "playing"
                            : d->phase == PB_DDZ_PHASE_OVER ? "over"
                                                            : "dealing";
        pb_json_key(out, "phase");
        pb_json_str(out, phase);
        pb_json_key(out, "landlord");
        if (d->landlord == 0xFF) {
            pb_json_null(out);
        } else {
            pb_json_int(out, d->landlord);
        }
        pb_json_key(out, "bidHigh");
        pb_json_int(out, d->bid_high);
        /* The 叫地主 round: what each seat bid, or -1 for "has not acted yet".
         * A seat that passed bids 0, so the bitset is what separates "not yet"
         * from "不叫"; otherwise the client would show 0 for both. */
        pb_json_key(out, "bids");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            if (s < PB_DDZ_PLAYERS && (d->bid_acted & (1u << s))) {
                pb_json_int(out, d->bids[s]);
            } else {
                pb_json_int(out, -1);
            }
        }
        pb_json_arr_close(out);
        pb_json_key(out, "bidLeader");
        if (d->bid_leader == 0xFF) {
            pb_json_null(out);
        } else {
            pb_json_int(out, d->bid_leader);
        }
        pb_json_key(out, "maxBid");
        pb_json_int(out, d->cfg.max_bid);
        pb_json_key(out, "bombs");
        pb_json_int(out, d->bombs);
        pb_json_key(out, "multiplier");
        /* 欢乐斗地主 明牌: the reveals already double the table while the 叫分
         * round is still open, so the banner has to show them. Once the hand
         * settled, pb_ddz_settle() has folded show_count into the value and
         * doubling again here would count the reveals twice. */
        int32_t shown_mult = d->multiplier;
        if (d->phase != PB_DDZ_PHASE_OVER && d->cfg.show_doubles) {
            for (uint8_t i = 0; i < d->show_count && shown_mult <= 16384; i++) {
                shown_mult *= 2;
            }
        }
        pb_json_int(out, shown_mult);
        /* 欢乐斗地主 明牌: which seats have revealed and how many doublings the
         * reveal added. `showDoubles` tells the client whether the button is
         * part of this ruleset at all. */
        pb_json_key(out, "showDoubles");
        pb_json_bool(out, d->cfg.show_doubles);
        pb_json_key(out, "showCount");
        pb_json_int(out, d->show_count);
        pb_json_key(out, "shown");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_bool(out, s < PB_DDZ_PLAYERS && d->shown[s]);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "canShow");
        pb_json_bool(out, seat < g->seats && pb_ddz_can_show(d, seat));
        /* 欢乐斗地主 明牌: a revealed hand is public. Each entry is either the
         * seat's current cards or null; the list shrinks as the seat plays, so
         * the table keeps seeing exactly what that seat still holds. */
        pb_json_key(out, "shownHands");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            if (s < PB_DDZ_PLAYERS && d->shown[s]) {
                uint8_t ids[PB_CARD_COUNT];
                int n = pb_cards_to_array(d->hands[s], ids, PB_CARD_COUNT);
                pb_json_arr_open(out);
                for (int i = 0; i < n; i++) {
                    pb_json_int(out, ids[i]);
                }
                pb_json_arr_close(out);
            } else {
                pb_json_null(out);
            }
        }
        pb_json_arr_close(out);
        pb_json_key(out, "cardsLeft");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, pb_cards_count(d->hands[s]));
        }
        pb_json_arr_close(out);
        if (seat < g->seats) {
            if (hand) {
                *hand = d->hands[seat];
            }
            emit_cards(out, "hand", d->hands[seat]);
        }
        pb_json_key(out, "bottom");
        pb_json_arr_open(out);
        /* The three bottom cards stay hidden until the landlord is decided:
         * a bidder must not see them before choosing whether to bid. Once play
         * starts they belong to the landlord and the pool is empty. */
        if (d->phase == PB_DDZ_PHASE_PLAYING || d->phase == PB_DDZ_PHASE_OVER) {
            uint8_t ids[PB_DDZ_BOTTOM];
            int n = pb_cards_to_array(d->bottom, ids, PB_DDZ_BOTTOM);
            for (int i = 0; i < n; i++) {
                pb_json_int(out, ids[i]);
            }
        }
        pb_json_arr_close(out);
    } else if (g->kind == PB_GAME_PAODEKUAI) {
        const pb_pdk_t *p = &g->u.pdk;
        pb_json_key(out, "phase");
        pb_json_str(out, p->finished ? "over" : "playing");
        pb_json_key(out, "cardsLeft");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, p->remaining[s]);
        }
        pb_json_arr_close(out);
        if (seat < g->seats) {
            if (hand) {
                *hand = p->hands[seat];
            }
            emit_cards(out, "hand", p->hands[seat]);
        }
    } else if (g->kind == PB_GAME_ZHAJINHUA) {
        const pb_zjh_t *z = &g->u.zjh;
        pb_json_key(out, "phase");
        pb_json_str(out, z->finished ? "over" : "betting");
        pb_json_key(out, "pot");
        pb_json_int(out, z->pot);
        pb_json_key(out, "blind");
        pb_json_int(out, z->stake);
        pb_json_key(out, "ante");
        pb_json_int(out, z->cfg.ante);
        /* Upper bound for the raise selector: stake may reach ante * maxRaise. */
        pb_json_key(out, "maxRaise");
        pb_json_int(out, z->cfg.max_raise_units);
        pb_json_key(out, "cardsLeft");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, pb_zjh_cards_left(z, s));
        }
        pb_json_arr_close(out);
        pb_json_key(out, "folded");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_bool(out, z->folded[s]);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "looked");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_bool(out, z->looked[s]);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "bets");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, z->total_bet[s]);
        }
        pb_json_arr_close(out);
        if (seat < g->seats) {
            /* The cards stay face down until the seat paid to look. */
            pb_json_key(out, "lookedAtHand");
            pb_json_bool(out, z->looked[seat]);
            pb_json_key(out, "callCost");
            pb_json_int(out, pb_zjh_call_cost(z, seat));
            if (z->looked[seat]) {
                if (hand) {
                    *hand = z->hands[seat];
                }
                emit_cards(out, "hand", z->hands[seat]);
                pb_zjh_hand_t eval;
                pb_json_key(out, "handType");
                if (pb_zjh_eval(z->hands[seat], &eval)) {
                    pb_json_str(out, pb_zjh_hand_type_name(eval.type));
                } else {
                    pb_json_null(out);
                }
            }
        }
        pb_json_key(out, "lastCompare");
        if (z->last_compare_winner == 0xFF) {
            pb_json_null(out);
        } else {
            pb_json_obj_open(out);
            pb_json_key(out, "winner");
            pb_json_int(out, z->last_compare_winner);
            pb_json_key(out, "loser");
            pb_json_int(out, z->last_compare_loser);
            pb_json_obj_close(out);
        }
    } else if (g->kind == PB_GAME_GUANDAN) {
        const pb_gd_t *gd = &g->u.gd;
        pb_json_key(out, "phase");
        pb_json_str(out, gd->finished ? "over" : "playing");
        pb_json_key(out, "level");
        pb_json_int(out, gd->level_no);
        pb_json_key(out, "levelRank");
        pb_json_int(out, gd->level_rank);
        pb_json_key(out, "cardsLeft");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, pb_gd_cards_left(gd, s));
        }
        pb_json_arr_close(out);
        pb_json_key(out, "finishOrder");
        pb_json_arr_open(out);
        for (uint8_t i = 0; i < gd->finished_count; i++) {
            pb_json_int(out, gd->finish_order[i]);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "promoted");
        pb_json_int(out, gd->promoted);
        pb_json_key(out, "matchOver");
        pb_json_bool(out, gd->match_over);
        if (seat < g->seats) {
            emit_tiles(out, "hand", &gd->hands[seat]);
        }
        pb_json_key(out, "lastPlayer");
        if (gd->last_player == 0xFF) {
            pb_json_null(out);
        } else {
            pb_json_int(out, gd->last_player);
        }
        pb_json_key(out, "table");
        if (gd->last_combo.type == PB_GD_NONE) {
            pb_json_null(out);
        } else {
            pb_json_obj_open(out);
            pb_json_key(out, "type");
            pb_json_str(out, pb_gd_combo_name(gd->last_combo.type));
            pb_json_key(out, "main");
            pb_json_int(out, gd->last_combo.main);
            emit_tiles(out, "cards", &gd->last_combo.tiles);
            pb_json_obj_close(out);
        }
        pb_json_key(out, "yourTurn");
        pb_json_bool(out, pb_game_is_turn(g, seat));
        pb_json_key(out, "currentSeat");
        pb_json_int(out, pb_game_current_seat(g));
        pb_json_key(out, "over");
        pb_json_bool(out, pb_game_over(g));
        pb_json_obj_close(out);
        return;
    } else if (g->kind == PB_GAME_MAHJONG) {
        const pb_mj_t *m = &g->u.mj;
        pb_json_key(out, "phase");
        pb_json_str(out, m->phase == PB_MJ_PHASE_DINGQUE ? "dingque"
                        : m->phase == PB_MJ_PHASE_PLAYING ? "playing"
                                                          : "over");
        pb_json_key(out, "dealer");
        pb_json_int(out, m->dealer);
        pb_json_key(out, "wall");
        pb_json_int(out, pb_mj_wall_left(m));
        pb_json_key(out, "dingque");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            if (m->dingque[s] == 0xFF) {
                pb_json_null(out);
            } else {
                pb_json_int(out, m->dingque[s]);
            }
        }
        pb_json_arr_close(out);
        pb_json_key(out, "cardsLeft");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, pb_mj_cards_left(m, s));
        }
        pb_json_arr_close(out);
        pb_json_key(out, "meldCount");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, m->meld_count[s]);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "melds");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_arr_open(out);
            for (uint8_t i = 0; i < m->meld_count[s]; i++) {
                pb_json_obj_open(out);
                pb_json_key(out, "type");
                pb_json_str(out, pb_mj_meld_name(m->melds[s][i].type));
                pb_json_key(out, "tile");
                pb_json_int(out, m->melds[s][i].kind);
                pb_json_key(out, "from");
                pb_json_int(out, m->melds[s][i].from);
                pb_json_obj_close(out);
            }
            pb_json_arr_close(out);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "hu");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_bool(out, m->hu[s]);
        }
        pb_json_arr_close(out);
        /* 欢乐麻将: 查花猪 / 查大叫 verdicts, only meaningful once the round has
         * ended. `flowerPig` marks the seats that never dropped their 定缺
         * suit; `ready` marks the seats that were 听 when the wall ran out. */
        pb_json_key(out, "joyRules");
        pb_json_bool(out, m->cfg.joy_rules);
        pb_json_key(out, "flowerPig");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_bool(out, m->flower_pig[s]);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "ready");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_bool(out, m->ready[s]);
        }
        pb_json_arr_close(out);
        pb_json_key(out, "winners");
        pb_json_arr_open(out);
        for (uint8_t i = 0; i < m->win_count; i++) {
            pb_json_obj_open(out);
            pb_json_key(out, "seat");
            pb_json_int(out, m->wins[i].seat);
            pb_json_key(out, "type");
            pb_json_str(out, pb_mj_hu_name(m->wins[i].type));
            pb_json_key(out, "fan");
            pb_json_int(out, m->wins[i].fan);
            pb_json_key(out, "tile");
            pb_json_int(out, m->wins[i].kind);
            pb_json_key(out, "zimo");
            pb_json_bool(out, m->wins[i].zimo);
            pb_json_obj_close(out);
        }
        pb_json_arr_close(out);
        /* The discard pile is public: tile kind plus the seat that threw it. */
        pb_json_key(out, "discards");
        pb_json_arr_open(out);
        for (uint8_t i = 0; i < m->discard_count; i++) {
            pb_json_obj_open(out);
            pb_json_key(out, "tile");
            pb_json_int(out, m->discards[i]);
            pb_json_key(out, "from");
            pb_json_int(out, m->discard_from[i]);
            pb_json_obj_close(out);
        }
        pb_json_arr_close(out);
        if (seat < g->seats) {
            emit_tiles(out, "hand", &m->hands[seat]);
        }
        pb_json_key(out, "pending");
        if (m->pending == PB_MJ_PEND_NONE) {
            pb_json_null(out);
        } else {
            pb_json_obj_open(out);
            pb_json_key(out, "type");
            pb_json_str(out, m->pending == PB_MJ_PEND_HU ? "hu"
                          : m->pending == PB_MJ_PEND_PENG ? "peng"
                          : m->pending == PB_MJ_PEND_GANG ? "gang"
                          : m->pending == PB_MJ_PEND_QIANGGANG ? "qianggang"
                                                               : "none");
            pb_json_key(out, "tile");
            pb_json_int(out, m->pending_kind);
            pb_json_key(out, "from");
            pb_json_int(out, m->pending_from);
            pb_json_key(out, "seat");
            pb_json_int(out, m->pending_seat);
            pb_json_obj_close(out);
        }
        pb_json_key(out, "yourTurn");
        pb_json_bool(out, pb_game_is_turn(g, seat));
        pb_json_key(out, "currentSeat");
        pb_json_int(out, pb_game_current_seat(g));
        pb_json_key(out, "over");
        pb_json_bool(out, pb_game_over(g));
        pb_json_obj_close(out);
        return;
    }

    if (g->kind == PB_GAME_NIUNIU) {
        const pb_nn_t *nn = &g->u.nn;
        pb_json_key(out, "phase");
        pb_json_str(out, nn->finished ? "over" : "betting");
        pb_json_key(out, "banker");
        pb_json_int(out, nn->banker);
        pb_json_key(out, "maxBet");
        pb_json_int(out, nn->cfg.max_bet_units);
        pb_json_key(out, "bet");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, nn->bet[s]);
        }
        pb_json_arr_close(out);
        /* The dealer's cards only go public once the round settled; every other
         * seat sees just its own hand and the table sees how many cards each
         * seat still holds. */
        pb_json_key(out, "cardsLeft");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            pb_json_int(out, pb_nn_cards_left(nn, s));
        }
        pb_json_arr_close(out);
        pb_json_key(out, "hands");
        pb_json_arr_open(out);
        for (uint8_t s = 0; s < g->seats; s++) {
            const bool visible = nn->finished || s == seat;
            if (!visible) {
                pb_json_null(out);
                continue;
            }
            pb_json_obj_open(out);
            pb_json_key(out, "type");
            pb_json_str(out, pb_nn_type_name(nn->eval[s].type));
            pb_json_key(out, "multiplier");
            pb_json_int(out, pb_nn_multiplier(nn->eval[s].type));
            pb_json_key(out, "bull");
            pb_json_int(out, nn->eval[s].bull);
            emit_cards(out, "cards", nn->hands[s]);
            pb_json_obj_close(out);
        }
        pb_json_arr_close(out);
        if (seat < g->seats) {
            if (hand) {
                *hand = nn->hands[seat];
            }
            /* A Niu Niu seat always sees its own five cards; the reveal only
             * matters for the other seats, which stay null until settle. */
            emit_cards(out, "hand", nn->hands[seat]);
            pb_json_key(out, "handType");
            pb_json_str(out, pb_nn_type_name(nn->eval[seat].type));
        }
        pb_json_key(out, "lastCompare");
        if (nn->last_winner == 0xFF) {
            pb_json_null(out);
        } else {
            pb_json_obj_open(out);
            pb_json_key(out, "winner");
            pb_json_int(out, nn->last_winner);
            pb_json_key(out, "loser");
            if (nn->last_loser == 0xFF) {
                pb_json_null(out);
            } else {
                pb_json_int(out, nn->last_loser);
            }
            pb_json_obj_close(out);
        }
        pb_json_key(out, "yourTurn");
        pb_json_bool(out, pb_game_is_turn(g, seat));
        pb_json_key(out, "currentSeat");
        pb_json_int(out, pb_game_current_seat(g));
        pb_json_key(out, "over");
        pb_json_bool(out, pb_game_over(g));
        pb_json_obj_close(out);
        return;
    }

    /* Table state is public for the shedding games; Zhajinhua keeps its bets. */
    if (g->kind == PB_GAME_ZHAJINHUA) {
        pb_json_key(out, "yourTurn");
        pb_json_bool(out, pb_game_is_turn(g, seat));
        pb_json_key(out, "currentSeat");
        pb_json_int(out, pb_game_current_seat(g));
        pb_json_key(out, "over");
        pb_json_bool(out, pb_game_over(g));
        pb_json_obj_close(out);
        return;
    }

    /* Table state is public. */
    pb_combo_t last;
    memset(&last, 0, sizeof(last));
    if (g->kind == PB_GAME_DOUDIZHU) {
        last = g->u.ddz.last_combo;
        pb_json_key(out, "lastPlayer");
        if (g->u.ddz.last_player == 0xFF) {
            pb_json_null(out);
        } else {
            pb_json_int(out, g->u.ddz.last_player);
        }
    } else {
        last = g->u.pdk.last_combo;
        pb_json_key(out, "lastPlayer");
        if (g->u.pdk.last_player == 0xFF) {
            pb_json_null(out);
        } else {
            pb_json_int(out, g->u.pdk.last_player);
        }
    }
    pb_json_key(out, "table");
    if (last.type == PB_COMBO_NONE) {
        pb_json_null(out);
    } else {
        pb_json_obj_open(out);
        pb_json_key(out, "type");
        pb_json_str(out, pb_combo_type_name(last.type));
        pb_json_key(out, "rank");
        pb_json_int(out, last.main_rank);
        emit_cards(out, "cards", last.cards);
        pb_json_obj_close(out);
    }
    pb_json_key(out, "yourTurn");
    pb_json_bool(out, pb_game_is_turn(g, seat));
    pb_json_key(out, "currentSeat");
    pb_json_int(out, pb_game_current_seat(g));
    pb_json_key(out, "over");
    pb_json_bool(out, pb_game_over(g));
    pb_json_obj_close(out);
}
