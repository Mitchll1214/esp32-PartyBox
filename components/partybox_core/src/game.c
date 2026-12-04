#include "pb/game.h"

#include <string.h>

#include "pb/bot.h"
#include "pb/combo.h"

bool pb_game_available(pb_game_id_t id)
{
    switch (id) {
    case PB_GAME_DOUDIZHU:
    case PB_GAME_PAODEKUAI:
        return true;
    default:
        /* Zhajinhua / Guandan / Mahjong are not implemented in this build. */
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
    } else {
        view->hand_cards = (uint8_t)pb_cards_count(g->u.pdk.hands[seat]);
        for (uint8_t s = 0; s < g->seats; s++) {
            view->opponent_cards[s] = g->u.pdk.remaining[s];
        }
    }
}

bool pb_game_bot_action(pb_game_t *g, uint8_t seat, const char **reason)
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
                    uint8_t value, const char **reason)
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
    return 0xFF;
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
    return 0;
}

int pb_game_hint(const pb_game_t *g, uint8_t seat, pb_combo_t *out, int max)
{
    if (!g || !g->started || g->over) {
        return 0;
    }
    if (g->kind == PB_GAME_DOUDIZHU) {
        return pb_ddz_legal_plays(&g->u.ddz, seat, out, max);
    }
    if (g->kind == PB_GAME_PAODEKUAI) {
        return pb_pdk_legal_plays(&g->u.pdk, seat, out, max);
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
        pb_json_key(out, "bombs");
        pb_json_int(out, d->bombs);
        pb_json_key(out, "multiplier");
        pb_json_int(out, d->multiplier);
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
        uint8_t ids[PB_DDZ_BOTTOM];
        int n = pb_cards_to_array(d->bottom, ids, PB_DDZ_BOTTOM);
        for (int i = 0; i < n; i++) {
            pb_json_int(out, ids[i]);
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
