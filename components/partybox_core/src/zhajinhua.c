#include "pb/zhajinhua.h"

#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------------------
 * Configuration
 * -------------------------------------------------------------------------- */

void pb_zjh_config_default(pb_zjh_config_t *cfg, uint8_t players)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->players = (players >= 2 && players <= PB_ZJH_MAX_PLAYERS) ? players : 4;
    cfg->ante = 10;
    cfg->blind_multiplier = 2;
    cfg->max_raise_units = 8;
    cfg->max_rounds = 6;
    cfg->turn_seconds = 20;
}

/* --------------------------------------------------------------------------
 * Hand evaluation
 * -------------------------------------------------------------------------- */

static int rank_cmp_desc(const void *a, const void *b)
{
    uint8_t ra = *(const uint8_t *)a;
    uint8_t rb = *(const uint8_t *)b;
    if (ra == rb) {
        return 0;
    }
    return ra < rb ? 1 : -1;
}

bool pb_zjh_eval(pb_cards_t cards, pb_zjh_hand_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (pb_cards_count(cards) != PB_ZJH_HAND) {
        return false;
    }
    uint8_t ids[PB_ZJH_HAND];
    pb_cards_to_array(cards, ids, PB_ZJH_HAND);

    uint8_t ranks[PB_ZJH_HAND];
    uint8_t suit = 0; /* 3 spade, 2 heart, 1 club, 0 diamond */
    bool flush = true;
    for (int i = 0; i < PB_ZJH_HAND; i++) {
        uint8_t r = pb_card_rank(ids[i]);
        if (r >= PB_RANK_JOKER_SMALL) {
            /* Zhajinhua uses the 52 card deck; a joker is not a hand. */
            return false;
        }
        ranks[i] = r;
        uint8_t s = pb_card_suit(ids[i]);
        uint8_t sval = (uint8_t)(PB_SUIT_COUNT - 1 - s);
        if (sval > suit) {
            suit = sval;
        }
        if (i > 0 && pb_card_suit(ids[i]) != pb_card_suit(ids[0])) {
            flush = false;
        }
    }
    qsort(ranks, PB_ZJH_HAND, sizeof(ranks[0]), rank_cmp_desc);

    out->cards = cards;
    out->suit = suit;
    memcpy(out->ranks, ranks, sizeof(ranks));

    bool trips = (ranks[0] == ranks[1] && ranks[1] == ranks[2]);
    if (trips) {
        out->type = PB_ZJH_TRIPS;
        out->high = ranks[0];
        return true;
    }

    bool straight = false;
    uint8_t high = 0;
    if (ranks[0] == ranks[1] + 1 && ranks[1] == ranks[2] + 1) {
        straight = true;
        high = ranks[0];
    } else if (ranks[0] == PB_RANK_2 && ranks[1] == PB_RANK_A && ranks[2] == PB_RANK_3) {
        /* A-2-3 is the lowest straight. */
        straight = true;
        high = PB_RANK_3;
    }

    if (straight && flush) {
        out->type = PB_ZJH_STRAIGHT_FLUSH;
        out->high = high;
        return true;
    }
    if (flush) {
        out->type = PB_ZJH_FLUSH;
        out->high = ranks[0];
        return true;
    }
    if (straight) {
        out->type = PB_ZJH_STRAIGHT;
        out->high = high;
        return true;
    }
    if (ranks[0] == ranks[1] || ranks[1] == ranks[2]) {
        out->type = PB_ZJH_PAIR;
        out->high = (ranks[0] == ranks[1]) ? ranks[0] : ranks[1];
        return true;
    }
    out->type = PB_ZJH_HIGH;
    out->high = ranks[0];
    return true;
}

int pb_zjh_compare(const pb_zjh_hand_t *a, const pb_zjh_hand_t *b)
{
    if (!a || !b) {
        return 0;
    }
    if (a->type != b->type) {
        return (int)a->type - (int)b->type;
    }
    if (a->high != b->high) {
        return (int)a->high - (int)b->high;
    }
    for (int i = 0; i < PB_ZJH_HAND; i++) {
        if (a->ranks[i] != b->ranks[i]) {
            return (int)a->ranks[i] - (int)b->ranks[i];
        }
    }
    if (a->suit != b->suit) {
        return (int)a->suit - (int)b->suit;
    }
    return 0;
}

const char *pb_zjh_hand_type_name(pb_zjh_hand_type_t type)
{
    switch (type) {
    case PB_ZJH_HIGH:
        return "散牌";
    case PB_ZJH_PAIR:
        return "对子";
    case PB_ZJH_STRAIGHT:
        return "顺子";
    case PB_ZJH_FLUSH:
        return "同花";
    case PB_ZJH_STRAIGHT_FLUSH:
        return "同花顺";
    case PB_ZJH_TRIPS:
        return "豹子";
    default:
        return "未知";
    }
}

/* --------------------------------------------------------------------------
 * Round flow
 * -------------------------------------------------------------------------- */

void pb_zjh_start(pb_zjh_t *g, const pb_zjh_config_t *cfg, uint64_t seed)
{
    memset(g, 0, sizeof(*g));
    if (cfg) {
        g->cfg = *cfg;
    } else {
        pb_zjh_config_default(&g->cfg, 4);
    }
    if (g->cfg.players < 2) {
        g->cfg.players = 2;
    }
    if (g->cfg.players > PB_ZJH_MAX_PLAYERS) {
        g->cfg.players = PB_ZJH_MAX_PLAYERS;
    }
    if (g->cfg.ante == 0) {
        g->cfg.ante = 10;
    }
    if (g->cfg.blind_multiplier < 1) {
        g->cfg.blind_multiplier = 2;
    }
    if (g->cfg.max_raise_units < 2) {
        g->cfg.max_raise_units = 8;
    }
    if (g->cfg.max_rounds < 2) {
        g->cfg.max_rounds = 6;
    }
    g->seats = g->cfg.players;

    pb_rng_t rng;
    pb_rng_seed(&rng, seed);
    uint8_t order[PB_CARD_COUNT];
    pb_shuffle_cards(&rng, pb_deck_new(false), order, PB_CARD_COUNT);
    int k = 0;
    for (int card = 0; card < PB_ZJH_HAND; card++) {
        for (uint8_t s = 0; s < g->seats; s++) {
            g->hands[s] |= pb_card_bit(order[k++]);
        }
    }

    uint32_t ante_unit = g->cfg.ante;
    g->pot = ante_unit * g->seats;
    g->stake = ante_unit;
    g->active_count = g->seats;
    g->current = (uint8_t)pb_rng_below(&rng, g->seats);
    g->winner = 0xFF;
    g->last_compare_winner = 0xFF;
    g->last_compare_loser = 0xFF;
    g->phase = PB_ZJH_PHASE_BETTING;
    for (uint8_t s = 0; s < g->seats; s++) {
        g->total_bet[s] = ante_unit;
    }
}

bool pb_zjh_is_turn(const pb_zjh_t *g, uint8_t player)
{
    if (!g || g->phase != PB_ZJH_PHASE_BETTING || g->finished) {
        return false;
    }
    return player < g->seats && g->current == player;
}

uint8_t pb_zjh_cards_left(const pb_zjh_t *g, uint8_t player)
{
    if (!g || player >= g->seats || g->folded[player]) {
        return 0;
    }
    return PB_ZJH_HAND;
}

uint32_t pb_zjh_call_cost(const pb_zjh_t *g, uint8_t player)
{
    if (!g || player >= g->seats) {
        return 0;
    }
    uint32_t cost = g->stake;
    if (g->looked[player]) {
        cost *= g->cfg.blind_multiplier;
    }
    return cost;
}

static void zjh_settle(pb_zjh_t *g, uint8_t winner)
{
    g->finished = true;
    g->phase = PB_ZJH_PHASE_OVER;
    g->winner = winner;
    int32_t pot = (int32_t)g->pot;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (s == winner) {
            g->score_delta[s] = pot - (int32_t)g->total_bet[s];
        } else {
            g->score_delta[s] = -(int32_t)g->total_bet[s];
        }
    }
}

/* Highest hand among the players that are still in. */
static uint8_t zjh_strongest(const pb_zjh_t *g)
{
    uint8_t best = 0xFF;
    pb_zjh_hand_t best_hand;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (g->folded[s]) {
            continue;
        }
        pb_zjh_hand_t hand;
        if (!pb_zjh_eval(g->hands[s], &hand)) {
            continue;
        }
        if (best == 0xFF || pb_zjh_compare(&hand, &best_hand) > 0) {
            best = s;
            best_hand = hand;
        }
    }
    return best;
}

/* Move to the next seat that still has to act, closing the round (and forcing a
 * showdown at the round limit) when everybody has acted. */
static void zjh_advance(pb_zjh_t *g)
{
    if (g->active_count <= 1) {
        uint8_t winner = 0xFF;
        for (uint8_t s = 0; s < g->seats; s++) {
            if (!g->folded[s]) {
                winner = s;
                break;
            }
        }
        zjh_settle(g, winner);
        return;
    }

    bool pending = false;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (!g->folded[s] && !g->acted[s]) {
            pending = true;
            break;
        }
    }
    if (!pending) {
        g->round++;
        if (g->round >= g->cfg.max_rounds) {
            zjh_settle(g, zjh_strongest(g));
            return;
        }
        memset(g->acted, 0, sizeof(g->acted));
    }

    for (uint8_t i = 1; i <= g->seats; i++) {
        uint8_t s = (uint8_t)((g->current + i) % g->seats);
        if (!g->folded[s] && !g->acted[s]) {
            g->current = s;
            return;
        }
    }
    /* Should be unreachable: active_count > 1 means somebody can act. */
    g->round++;
    if (g->round >= g->cfg.max_rounds) {
        zjh_settle(g, zjh_strongest(g));
    }
}

bool pb_zjh_action(pb_zjh_t *g, uint8_t player, const pb_zjh_action_t *action,
                   const char **reason)
{
    if (reason) {
        *reason = NULL;
    }
    if (!g || !action) {
        if (reason) {
            *reason = "bad request";
        }
        return false;
    }
    if (g->phase != PB_ZJH_PHASE_BETTING || g->finished) {
        if (reason) {
            *reason = "round over";
        }
        return false;
    }
    if (player >= g->seats || g->folded[player]) {
        if (reason) {
            *reason = "not in the hand";
        }
        return false;
    }
    if (g->current != player) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    if (g->turns++ > PB_ZJH_MAX_TURNS) {
        if (reason) {
            *reason = "turn limit";
        }
        return false;
    }

    switch (action->type) {
    case PB_ZJH_ACTION_LOOK:
        if (g->looked[player]) {
            if (reason) {
                *reason = "already looked";
            }
            return false;
        }
        g->looked[player] = true;
        /* Looking does not use up the turn: the player still has to bet. */
        return true;

    case PB_ZJH_ACTION_CALL: {
        uint32_t cost = pb_zjh_call_cost(g, player);
        g->total_bet[player] += cost;
        g->pot += cost;
        g->acted[player] = true;
        zjh_advance(g);
        return true;
    }

    case PB_ZJH_ACTION_RAISE: {
        uint32_t want = (uint32_t)action->value * g->cfg.ante;
        if (action->value == 0 || want <= g->stake) {
            if (reason) {
                *reason = "raise too small";
            }
            return false;
        }
        if (want > (uint32_t)g->cfg.max_raise_units * g->cfg.ante) {
            if (reason) {
                *reason = "raise above the limit";
            }
            return false;
        }
        g->stake = want;
        uint32_t pay = want * (g->looked[player] ? g->cfg.blind_multiplier : 1u);
        g->total_bet[player] += pay;
        g->pot += pay;
        /* A raise reopens the action for everybody else. */
        for (uint8_t s = 0; s < g->seats; s++) {
            if (s != player && !g->folded[s]) {
                g->acted[s] = false;
            }
        }
        g->acted[player] = true;
        zjh_advance(g);
        return true;
    }

    case PB_ZJH_ACTION_FOLD:
        g->folded[player] = true;
        g->active_count--;
        if (g->active_count == 0) {
            /* Everybody folded: nobody can win, return the antes. */
            for (uint8_t s = 0; s < g->seats; s++) {
                g->score_delta[s] = 0;
            }
            g->finished = true;
            g->phase = PB_ZJH_PHASE_OVER;
            g->winner = 0xFF;
            return true;
        }
        zjh_advance(g);
        return true;

    case PB_ZJH_ACTION_COMPARE: {
        uint8_t target = action->value;
        if (target >= g->seats || target == player || g->folded[target]) {
            if (reason) {
                *reason = "bad compare target";
            }
            return false;
        }
        if (g->active_count < 2) {
            if (reason) {
                *reason = "nobody to compare with";
            }
            return false;
        }
        uint32_t pay = pb_zjh_call_cost(g, player) * 2u;
        g->total_bet[player] += pay;
        g->pot += pay;
        pb_zjh_hand_t mine, theirs;
        pb_zjh_eval(g->hands[player], &mine);
        pb_zjh_eval(g->hands[target], &theirs);
        uint8_t loser = (pb_zjh_compare(&mine, &theirs) > 0) ? target : player;
        g->folded[loser] = true;
        g->active_count--;
        g->last_compare_winner = (loser == player) ? target : player;
        g->last_compare_loser = loser;
        g->acted[player] = true;
        if (g->active_count == 0) {
            for (uint8_t s = 0; s < g->seats; s++) {
                g->score_delta[s] = 0;
            }
            g->finished = true;
            g->phase = PB_ZJH_PHASE_OVER;
            g->winner = 0xFF;
            return true;
        }
        zjh_advance(g);
        return true;
    }

    default:
        if (reason) {
            *reason = "unsupported action";
        }
        return false;
    }
}
