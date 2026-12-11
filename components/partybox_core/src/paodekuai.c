#include "pb/paodekuai.h"

#include <string.h>

void pb_pdk_config_default(pb_pdk_config_t *cfg, uint8_t players)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->players = (players == 4) ? 4 : 3;
    cfg->remove_jokers = true;
    cfg->remove_twos = true;
    cfg->first_lead_spade3 = true;
    cfg->must_beat = false;
    cfg->base_score = 1;
    cfg->turn_seconds = 30;
}

static pb_cards_t pdk_deck(const pb_pdk_config_t *cfg)
{
    pb_cards_t deck = pb_deck_new(!cfg->remove_jokers);
    if (cfg->remove_twos) {
        deck &= ~pb_rank_mask(PB_RANK_2);
    }
    return deck;
}

void pb_pdk_start(pb_pdk_t *g, const pb_pdk_config_t *cfg, uint64_t seed)
{
    memset(g, 0, sizeof(*g));
    if (cfg) {
        g->cfg = *cfg;
    } else {
        pb_pdk_config_default(&g->cfg, 3);
    }
    g->seats = (g->cfg.players == 4) ? 4 : 3;
    if (g->cfg.base_score == 0) {
        g->cfg.base_score = 1;
    }

    pb_rng_t rng;
    pb_rng_seed(&rng, seed);
    uint8_t order[PB_CARD_COUNT];
    pb_cards_t deck = pb_shuffle_cards(&rng, pdk_deck(&g->cfg), order, PB_CARD_COUNT);
    const int n = pb_cards_count(deck);

    /* Deal from `order`, the shuffled sequence itself: re-deriving the order
     * from the returned bitmap sorted the cards again, so every hand was the
     * same arithmetic progression. Any remainder (48 % 3 == 0, 48 % 4 == 0,
     * 52 % 4 == 0 …) goes to the first seats, one card each, so no card
     * disappears. */
    for (int i = 0; i < n; i++) {
        g->hands[i % g->seats] |= pb_card_bit(order[i]);
    }
    for (int i = 0; i < g->seats; i++) {
        g->remaining[i] = (uint8_t)pb_cards_count(g->hands[i]);
    }

    g->last_player = 0xFF;
    g->winner = 0xFF;
    g->phase = PB_PDK_PHASE_PLAYING;
    g->current = 0;
    if (g->cfg.first_lead_spade3) {
        /* Spade 3 == card id 0. The holder must lead; fall back to seat 0. */
        for (int i = 0; i < g->seats; i++) {
            if (g->hands[i] & pb_card_bit(0)) {
                g->current = (uint8_t)i;
                break;
            }
        }
    } else {
        g->current = (uint8_t)pb_rng_below(&rng, g->seats);
    }
}

bool pb_pdk_is_turn(const pb_pdk_t *g, uint8_t player)
{
    if (!g || g->finished || g->phase != PB_PDK_PHASE_PLAYING) {
        return false;
    }
    return player < g->seats && g->current == player;
}

int pb_pdk_legal_plays(const pb_pdk_t *g, uint8_t player, pb_combo_t *out, int out_max)
{
    if (!g || g->finished || g->phase != PB_PDK_PHASE_PLAYING || player >= g->seats) {
        return 0;
    }
    const bool free_lead = (g->last_player == 0xFF) || (g->last_player == player);
    const pb_combo_t *prev = free_lead ? NULL : &g->last_combo;
    return pb_combo_find_plays(g->hands[player], prev, pb_combo_rules_paodekuai_default(), out,
                               out_max);
}

void pb_pdk_settle(pb_pdk_t *g)
{
    /* Winner gains the cards left by everybody else; each loser loses the number
     * of cards still in hand. Rank order beyond the winner is recorded in
     * finish_order.
     *
     * The count is scaled by base_score so the table's 底分 actually means
     * something here: without the factor the room stake was a dead setting and
     * every Pao De Kuai table scored the same, no matter what the operator
     * configured. */
    const int32_t unit = g->cfg.base_score ? (int32_t)g->cfg.base_score : 1;
    int32_t gain = 0;
    for (int i = 0; i < g->seats; i++) {
        if (i == g->winner) {
            continue;
        }
        int32_t left = (int32_t)g->remaining[i] * unit;
        g->score_delta[i] = -left;
        gain += left;
    }
    g->score_delta[g->winner] = gain;
}

static void pdk_finish(pb_pdk_t *g, uint8_t winner)
{
    g->finished = true;
    g->phase = PB_PDK_PHASE_OVER;
    g->winner = winner;
    /* Players that still hold cards are ranked by card count, fewest first. */
    uint8_t order[PB_PDK_MAX_PLAYERS];
    int k = 0;
    order[k++] = winner;
    for (int i = 0; i < g->seats; i++) {
        if (i == winner) {
            continue;
        }
        order[k++] = (uint8_t)i;
    }
    for (int i = 1; i < k; i++) {
        for (int j = i; j > 1; j--) {
            if (g->remaining[order[j]] < g->remaining[order[j - 1]]) {
                uint8_t t = order[j];
                order[j] = order[j - 1];
                order[j - 1] = t;
            }
        }
    }
    for (int i = 0; i < k; i++) {
        g->finish_order[i] = order[i];
    }
    g->finished_count = (uint8_t)k;
    pb_pdk_settle(g);
}

bool pb_pdk_action(pb_pdk_t *g, uint8_t player, const pb_pdk_action_t *action,
                   const char **reason)
{
    if (reason) {
        *reason = NULL;
    }
    if (!g || !action || player >= g->seats) {
        if (reason) {
            *reason = "bad request";
        }
        return false;
    }
    if (g->finished || g->phase != PB_PDK_PHASE_PLAYING) {
        if (reason) {
            *reason = "round over";
        }
        return false;
    }
    if (g->current != player) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    if (g->turns++ > PB_PDK_MAX_TURNS) {
        if (reason) {
            *reason = "turn limit";
        }
        return false;
    }

    const bool free_lead = (g->last_player == 0xFF) || (g->last_player == player);

    if (action->type == PB_PDK_ACTION_PASS) {
        if (free_lead && g->cfg.must_beat) {
            if (reason) {
                *reason = "must play when leading";
            }
            return false;
        }
        if (free_lead) {
            /* Passing on a free lead hands the lead to the next seat (it is not
             * kept), which avoids deadlocks with the spade-3 rule. */
            g->current = (uint8_t)((g->current + 1) % g->seats);
            g->last_player = 0xFF;
            memset(&g->last_combo, 0, sizeof(g->last_combo));
            g->passes = 0;
            return true;
        }
        g->passes++;
        g->current = (uint8_t)((g->current + 1) % g->seats);
        if (g->passes >= g->seats - 1) {
            g->current = g->last_player;
            g->last_player = 0xFF;
            g->passes = 0;
            memset(&g->last_combo, 0, sizeof(g->last_combo));
        }
        return true;
    }

    if (action->type != PB_PDK_ACTION_PLAY) {
        if (reason) {
            *reason = "unsupported action";
        }
        return false;
    }
    if (action->cards == 0 || !pb_cards_has(g->hands[player], action->cards)) {
        if (reason) {
            *reason = "cards not in hand";
        }
        return false;
    }
    pb_combo_t combo;
    const pb_combo_rules_t *rules = pb_combo_rules_paodekuai_default();
    if (!pb_combo_parse(action->cards, rules, &combo)) {
        if (reason) {
            *reason = "illegal combo";
        }
        return false;
    }
    if (!free_lead && !pb_combo_beats(&combo, &g->last_combo, rules)) {
        if (reason) {
            *reason = "does not beat the table";
        }
        return false;
    }

    g->hands[player] &= ~action->cards;
    g->remaining[player] = (uint8_t)pb_cards_count(g->hands[player]);
    g->last_player = player;
    g->last_combo = combo;
    g->passes = 0;

    if (g->hands[player] == 0) {
        pdk_finish(g, player);
        return true;
    }
    g->current = (uint8_t)((g->current + 1) % g->seats);
    return true;
}
