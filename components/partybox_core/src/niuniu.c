#include "pb/niuniu.h"

#include <string.h>

/* --------------------------------------------------------------------------
 * Configuration
 * -------------------------------------------------------------------------- */

void pb_nn_config_default(pb_nn_config_t *cfg, uint8_t players)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->players = (players >= 2 && players <= PB_NN_MAX_PLAYERS) ? players : 4;
    cfg->base_score = 1;
    cfg->max_bet_units = 5;
    cfg->turn_seconds = 20;
}

/* Point value of a rank, the only arithmetic Niu Niu cares about. 3..10 keep
 * their face value, J/Q/K count ten, A counts one and 2 counts two. */
static uint8_t nn_point(uint8_t rank)
{
    if (rank <= PB_RANK_10) {
        return (uint8_t)(rank + 3);
    }
    if (rank <= PB_RANK_K) {
        return 10;
    }
    return (rank == PB_RANK_A) ? 1 : 2;
}

/* --------------------------------------------------------------------------
 * Hand evaluation
 * -------------------------------------------------------------------------- */

bool pb_nn_eval(pb_cards_t cards, pb_nn_hand_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (pb_cards_count(cards) != PB_NN_HAND) {
        return false;
    }
    uint8_t ids[PB_NN_HAND];
    pb_cards_to_array(cards, ids, PB_NN_HAND);

    uint8_t ranks[PB_NN_HAND];
    uint8_t points[PB_NN_HAND];
    uint8_t rank_count[PB_RANK_COUNT];
    memset(rank_count, 0, sizeof(rank_count));

    int total = 0;
    int flowers = 0;
    bool all_small = true;
    uint8_t suit = 0; /* 3 spade, 2 heart, 1 club, 0 diamond */

    for (int i = 0; i < PB_NN_HAND; i++) {
        uint8_t r = pb_card_rank(ids[i]);
        if (r >= PB_RANK_JOKER_SMALL) {
            /* Niu Niu uses the 52 card deck; a joker is not a hand. */
            return false;
        }
        ranks[i] = r;
        points[i] = nn_point(r);
        total += points[i];
        rank_count[r]++;
        if (points[i] == 10) {
            flowers++;
        }
        if (points[i] > 4) {
            all_small = false;
        }
        uint8_t s = (uint8_t)(PB_SUIT_COUNT - 1 - pb_card_suit(ids[i]));
        if (s > suit) {
            suit = s;
        }
    }

    out->cards = cards;
    out->suit = suit;
    memcpy(out->points, points, sizeof(points));
    for (int i = 0; i < PB_NN_HAND; i++) {
        if (points[i] > out->max_point) {
            out->max_point = points[i];
        }
        if (ranks[i] > out->max_rank) {
            out->max_rank = ranks[i];
        }
    }

    /* Five small: every card below five and the whole hand at most ten. */
    if (all_small && total <= 10) {
        out->type = PB_NN_FIVE_SMALL;
        return true;
    }

    /* Bomb: four of a kind. Same rank, which is stricter than same points
     * (J/Q/K all count ten but are different cards). */
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (rank_count[r] >= 4) {
            out->type = PB_NN_BOMB;
            return true;
        }
    }

    if (flowers == PB_NN_HAND) {
        out->type = PB_NN_FIVE_FLOWER;
        return true;
    }
    if (flowers == PB_NN_HAND - 1) {
        out->type = PB_NN_FOUR_FLOWER;
        return true;
    }

    /* Bull: some three cards must add up to a multiple of ten. Try every triple
     * and keep the largest remainder, which is the best bull number. */
    bool have_bull = false;
    int best = -1;
    for (int a = 0; a < PB_NN_HAND; a++) {
        for (int b = a + 1; b < PB_NN_HAND; b++) {
            for (int c = b + 1; c < PB_NN_HAND; c++) {
                int sum = points[a] + points[b] + points[c];
                if (sum % 10 != 0) {
                    continue;
                }
                int bull = (total - sum) % 10;
                if (!have_bull || bull > best) {
                    have_bull = true;
                    best = bull;
                }
            }
        }
    }
    if (!have_bull) {
        out->type = PB_NN_NONE;
        return true;
    }
    out->bull = (uint8_t)best;
    out->type = (best == 0) ? PB_NN_BULL_BULL : (pb_nn_type_t)(PB_NN_BULL_1 + best - 1);
    return true;
}

int pb_nn_compare(const pb_nn_hand_t *a, const pb_nn_hand_t *b)
{
    if (!a || !b) {
        return 0;
    }
    if (a->type != b->type) {
        return (int)a->type - (int)b->type;
    }
    if (a->max_point != b->max_point) {
        return (int)a->max_point - (int)b->max_point;
    }
    if (a->max_rank != b->max_rank) {
        return (int)a->max_rank - (int)b->max_rank;
    }
    return (int)a->suit - (int)b->suit;
}

uint8_t pb_nn_multiplier(pb_nn_type_t type)
{
    switch (type) {
    case PB_NN_NONE:
    case PB_NN_BULL_1:
    case PB_NN_BULL_2:
    case PB_NN_BULL_3:
    case PB_NN_BULL_4:
    case PB_NN_BULL_5:
    case PB_NN_BULL_6:
        return 1;
    case PB_NN_BULL_7:
    case PB_NN_BULL_8:
    case PB_NN_BULL_9:
        return 2;
    case PB_NN_BULL_BULL:
        return 3;
    case PB_NN_FOUR_FLOWER:
        return 4;
    case PB_NN_FIVE_FLOWER:
        return 5;
    case PB_NN_BOMB:
        return 6;
    case PB_NN_FIVE_SMALL:
        return 8;
    default:
        return 1;
    }
}

const char *pb_nn_type_name(pb_nn_type_t type)
{
    switch (type) {
    case PB_NN_NONE:
        return "无牛";
    case PB_NN_BULL_1:
        return "牛一";
    case PB_NN_BULL_2:
        return "牛二";
    case PB_NN_BULL_3:
        return "牛三";
    case PB_NN_BULL_4:
        return "牛四";
    case PB_NN_BULL_5:
        return "牛五";
    case PB_NN_BULL_6:
        return "牛六";
    case PB_NN_BULL_7:
        return "牛七";
    case PB_NN_BULL_8:
        return "牛八";
    case PB_NN_BULL_9:
        return "牛九";
    case PB_NN_BULL_BULL:
        return "牛牛";
    case PB_NN_FOUR_FLOWER:
        return "四花牛";
    case PB_NN_FIVE_FLOWER:
        return "五花牛";
    case PB_NN_BOMB:
        return "炸弹";
    case PB_NN_FIVE_SMALL:
        return "五小牛";
    default:
        return "未知";
    }
}

/* --------------------------------------------------------------------------
 * Round flow
 * -------------------------------------------------------------------------- */

static void nn_settle(pb_nn_t *g)
{
    const int32_t base = g->cfg.base_score ? (int32_t)g->cfg.base_score : 1;
    g->finished = true;
    g->phase = PB_NN_PHASE_OVER;
    g->current = 0xFF;
    for (uint8_t s = 0; s < g->seats; s++) {
        g->score_delta[s] = 0;
    }

    const uint8_t banker = g->banker;
    g->last_winner = 0xFF;
    g->last_loser = 0xFF;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (s == banker) {
            continue;
        }
        const pb_nn_hand_t *mine = &g->eval[s];
        const pb_nn_hand_t *bank = &g->eval[banker];
        const int cmp = pb_nn_compare(mine, bank);
        /* Ties go to the dealer, the usual house rule. The winner's own hand
         * supplies the multiplier: a big dealer hand punishes every 闲家, a big
         * player hand pays every 闲家. */
        const bool player_wins = cmp > 0;
        const uint8_t mult = pb_nn_multiplier(player_wins ? mine->type : bank->type);
        const uint8_t units = g->bet[s] ? g->bet[s] : 1;
        const int32_t amount = base * (int32_t)units * (int32_t)mult;
        if (player_wins) {
            g->score_delta[s] += amount;
            g->score_delta[banker] -= amount;
        } else {
            g->score_delta[s] -= amount;
            g->score_delta[banker] += amount;
        }
    }

    /* Winner shown on the table: the seat with the best net result, which is
     * the dealer on a good round and a 闲家 when the table beat it. */
    uint8_t best = 0xFF;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (g->score_delta[s] > 0 && (best == 0xFF || g->score_delta[s] > g->score_delta[best])) {
            best = s;
        }
    }
    g->winner = best;
    if (best != 0xFF) {
        g->last_winner = best;
        g->last_loser = (best == banker) ? 0xFF : banker;
    }
}

/* Move to the next 闲家 that still has to bet, settling once everybody has. */
static void nn_advance(pb_nn_t *g)
{
    for (uint8_t i = 1; i <= g->seats; i++) {
        uint8_t s = (uint8_t)((g->banker + i) % g->seats);
        if (s != g->banker && g->bet[s] == 0) {
            g->current = s;
            return;
        }
    }
    nn_settle(g);
}

void pb_nn_start(pb_nn_t *g, const pb_nn_config_t *cfg, uint64_t seed)
{
    memset(g, 0, sizeof(*g));
    if (cfg) {
        g->cfg = *cfg;
    } else {
        pb_nn_config_default(&g->cfg, 4);
    }
    if (g->cfg.players < 2) {
        g->cfg.players = 2;
    }
    if (g->cfg.players > PB_NN_MAX_PLAYERS) {
        g->cfg.players = PB_NN_MAX_PLAYERS;
    }
    if (g->cfg.base_score == 0) {
        g->cfg.base_score = 1;
    }
    if (g->cfg.max_bet_units < 1) {
        g->cfg.max_bet_units = 5;
    }
    g->seats = g->cfg.players;
    g->winner = 0xFF;
    g->last_winner = 0xFF;
    g->last_loser = 0xFF;

    pb_rng_t rng;
    pb_rng_seed(&rng, seed);
    uint8_t order[PB_CARD_COUNT];
    pb_shuffle_cards(&rng, pb_deck_new(false), order, PB_CARD_COUNT);

    /* Five cards each, dealt one at a time so nobody can infer an order. */
    int k = 0;
    for (int card = 0; card < PB_NN_HAND; card++) {
        for (uint8_t s = 0; s < g->seats; s++) {
            g->hands[s] |= pb_card_bit(order[k++]);
        }
    }
    for (uint8_t s = 0; s < g->seats; s++) {
        pb_nn_eval(g->hands[s], &g->eval[s]);
        g->bet[s] = 0;
    }

    /* The dealer rotates with the seed; the dealer never bets, it posts the
     * table's 底分 as the unit everybody else's bet is compared against. */
    g->banker = (uint8_t)pb_rng_below(&rng, g->seats);
    g->bet[g->banker] = 1;
    g->current = g->banker;
    g->phase = PB_NN_PHASE_BETTING;
    nn_advance(g);
}

bool pb_nn_is_turn(const pb_nn_t *g, uint8_t player)
{
    if (!g || g->finished || g->phase != PB_NN_PHASE_BETTING) {
        return false;
    }
    return player < g->seats && g->current == player;
}

uint8_t pb_nn_cards_left(const pb_nn_t *g, uint8_t player)
{
    if (!g || player >= g->seats) {
        return 0;
    }
    return PB_NN_HAND;
}

bool pb_nn_action(pb_nn_t *g, uint8_t player, const pb_nn_action_t *action,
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
    if (g->finished || g->phase != PB_NN_PHASE_BETTING) {
        if (reason) {
            *reason = "round over";
        }
        return false;
    }
    if (player >= g->seats) {
        if (reason) {
            *reason = "bad seat";
        }
        return false;
    }
    if (g->current != player) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    if (g->turns++ > PB_NN_MAX_TURNS) {
        if (reason) {
            *reason = "turn limit";
        }
        return false;
    }

    switch (action->type) {
    case PB_NN_ACTION_BET:
        if (player == g->banker) {
            if (reason) {
                *reason = "the dealer does not bet";
            }
            return false;
        }
        if (g->bet[player] != 0) {
            if (reason) {
                *reason = "already bet";
            }
            return false;
        }
        if (action->value < 1 || action->value > g->cfg.max_bet_units) {
            if (reason) {
                *reason = "bet out of range";
            }
            return false;
        }
        g->bet[player] = action->value;
        nn_advance(g);
        return true;

    case PB_NN_ACTION_SHOW:
        /* The reveal is collective: it happens as soon as the last bet is in,
         * so there is nothing for a single seat to do here. */
        if (reason) {
            *reason = "cards are revealed together";
        }
        return false;

    default:
        if (reason) {
            *reason = "unsupported action";
        }
        return false;
    }
}
