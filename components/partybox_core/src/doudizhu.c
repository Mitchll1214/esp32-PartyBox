#include "pb/doudizhu.h"

#include <string.h>

void pb_ddz_config_default(pb_ddz_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->base_score = 1;
    cfg->max_bid = 3;
    cfg->auto_bid = false;
    cfg->bomb_doubles = true;
    cfg->spring_doubles = true;
    /* 欢乐斗地主: 明牌加倍 is part of the table rules now, not a separate
     * game entry, so it is on by default. */
    cfg->show_doubles = true;
    cfg->turn_seconds = 30;
}

static void ddz_clear_round(pb_ddz_t *g)
{
    for (int i = 0; i < PB_DDZ_PLAYERS; i++) {
        g->hands[i] = 0;
        g->bids[i] = 0;
        g->played_cards[i] = 0;
        g->plays[i] = 0;
        g->score_delta[i] = 0;
    }
    g->bottom = 0;
    g->landlord = 0xFF;
    g->current = 0;
    g->last_player = 0xFF;
    memset(&g->last_combo, 0, sizeof(g->last_combo));
    g->passes = 0;
    g->bid_high = 0;
    g->bid_leader = 0xFF;
    g->bid_count = 0;
    g->bid_acted = 0;
    g->bombs = 0;
    g->farmer_played = false;
    g->turns = 0;
    g->finished = false;
    g->winner = 0xFF;
    g->landlord_won = false;
    g->multiplier = 1;
    for (int i = 0; i < PB_DDZ_PLAYERS; i++) {
        g->shown[i] = false;
    }
    g->show_count = 0;
}

/* Deals 17/17/17 + 3 bottom cards using `seed`. Returns the landlord that the
 * automatic bidding path picked (only meaningful for auto_bid). */
static void ddz_deal(pb_ddz_t *g, uint64_t seed)
{
    pb_rng_t rng;
    pb_rng_seed(&rng, seed);
    uint8_t order[PB_CARD_COUNT];
    pb_shuffle_cards(&rng, PB_CARDS_ALL, order, PB_CARD_COUNT);

    /* Deal round-robin like a real game so any seat can be recorded. The dealt
     * order must come from `order` (the shuffled array): re-deriving it from the
     * returned bitmap would sort the cards again and deal every seat a fixed
     * arithmetic progression instead of a random hand. */
    for (int i = 0; i < PB_DDZ_PLAYERS * PB_DDZ_HAND; i++) {
        g->hands[i % PB_DDZ_PLAYERS] |= pb_card_bit(order[i]);
    }
    pb_cards_t bottom = 0;
    for (int i = PB_DDZ_PLAYERS * PB_DDZ_HAND; i < PB_CARD_COUNT; i++) {
        bottom |= pb_card_bit(order[i]);
    }
    g->bottom = bottom;

    /* Random starting bidder, deterministic from the same seed. */
    uint8_t first = (uint8_t)pb_rng_below(&rng, PB_DDZ_PLAYERS);
    g->current = first;
    g->phase = g->cfg.auto_bid ? PB_DDZ_PHASE_PLAYING : PB_DDZ_PHASE_BIDDING;
    if (g->cfg.auto_bid) {
        /* Give the landlord to the first player that holds a rocket, otherwise
         * to the player with the strongest hand (count of 2s and jokers). */
        int best = -1;
        uint8_t best_seat = first;
        for (int i = 0; i < PB_DDZ_PLAYERS; i++) {
            int seat = (first + i) % PB_DDZ_PLAYERS;
            int strength = 0;
            uint8_t counts[PB_RANK_COUNT];
            pb_rank_counts(g->hands[seat], counts);
            strength += counts[PB_RANK_JOKER_BIG] * 3;
            strength += counts[PB_RANK_JOKER_SMALL] * 2;
            strength += counts[PB_RANK_2] * 2;
            strength += counts[PB_RANK_A];
            if (counts[PB_RANK_JOKER_BIG] == 2) {
                strength += 5;
            }
            if (strength > best) {
                best = strength;
                best_seat = (uint8_t)seat;
            }
        }
        g->landlord = best_seat;
        g->bid_high = 1;
        g->bid_leader = best_seat;
        g->hands[best_seat] |= g->bottom;
        g->bottom = 0;
        g->current = best_seat;
    }
}

void pb_ddz_start(pb_ddz_t *g, const pb_ddz_config_t *cfg, uint64_t seed)
{
    memset(g, 0, sizeof(*g));
    if (cfg) {
        g->cfg = *cfg;
    } else {
        pb_ddz_config_default(&g->cfg);
    }
    if (g->cfg.base_score == 0) {
        g->cfg.base_score = 1;
    }
    if (g->cfg.max_bid < 1) {
        g->cfg.max_bid = 1;
    }
    if (g->cfg.max_bid > 3) {
        g->cfg.max_bid = 3;
    }
    ddz_clear_round(g);
    ddz_deal(g, seed);
}

void pb_ddz_redeal(pb_ddz_t *g, uint64_t seed)
{
    pb_ddz_config_t cfg = g->cfg;
    pb_ddz_start(g, &cfg, seed);
}

bool pb_ddz_is_turn(const pb_ddz_t *g, uint8_t player)
{
    if (!g || player >= PB_DDZ_PLAYERS || g->finished) {
        return false;
    }
    if (g->phase != PB_DDZ_PHASE_BIDDING && g->phase != PB_DDZ_PHASE_PLAYING) {
        return false;
    }
    return g->current == player;
}

bool pb_ddz_can_show(const pb_ddz_t *g, uint8_t player)
{
    if (!g || player >= PB_DDZ_PLAYERS || g->finished) {
        return false;
    }
    if (!g->cfg.show_doubles) {
        return false;
    }
    /* 明牌 belongs to the 叫分 round: once the landlord holds the bottom cards
     * the hands are being played and a late reveal would just be free
     * information. */
    if (g->phase != PB_DDZ_PHASE_BIDDING) {
        return false;
    }
    /* 明牌 happens on your own bidding turn: the reveal is an alternative to
     * the 叫分 itself, not something any seat can do at any moment. */
    if (g->current != player) {
        return false;
    }
    return !g->shown[player];
}

static void ddz_begin_play(pb_ddz_t *g, uint8_t landlord)
{
    g->landlord = landlord;
    g->hands[landlord] |= g->bottom;
    g->bottom = 0;
    g->phase = PB_DDZ_PHASE_PLAYING;
    g->current = landlord;
    g->last_player = 0xFF;
    g->passes = 0;
    g->multiplier = 1;
    if (g->bid_high == 0) {
        g->bid_high = 1;
    }
}

void pb_ddz_settle(pb_ddz_t *g)
{
    uint16_t mult = 1;
    if (g->cfg.bomb_doubles) {
        for (uint8_t i = 0; i < g->bombs; i++) {
            mult = (uint16_t)(mult > 30000 ? mult : mult * 2);
        }
    }
    /* 欢乐斗地主 明牌: every reveal doubles the round. Recomputed here from
     * show_count rather than kept in `multiplier`, because ddz_begin_play()
     * resets the running multiplier when the landlord takes the bottom cards. */
    if (g->cfg.show_doubles) {
        for (uint8_t i = 0; i < g->show_count; i++) {
            mult = (uint16_t)(mult > 30000 ? mult : mult * 2);
        }
    }
    if (g->cfg.spring_doubles) {
        if (g->landlord_won && !g->farmer_played) {
            mult = (uint16_t)(mult * 2);
        }
        /* Anti spring: the landlord only ever led one trick. Counting cards
         * instead meant a landlord who led a single pair counted as "played one
         * card", so a genuinely beaten landlord sometimes escaped the double. */
        if (!g->landlord_won && g->plays[g->landlord] <= 1) {
            mult = (uint16_t)(mult * 2);
        }
    }
    g->multiplier = mult;

    int32_t base = (int32_t)g->cfg.base_score * (int32_t)g->bid_high * (int32_t)mult;
    for (int i = 0; i < PB_DDZ_PLAYERS; i++) {
        if (i == g->landlord) {
            g->score_delta[i] = g->landlord_won ? 2 * base : -2 * base;
        } else {
            g->score_delta[i] = g->landlord_won ? -base : base;
        }
    }
}

static void ddz_finish(pb_ddz_t *g, uint8_t winner)
{
    g->finished = true;
    g->phase = PB_DDZ_PHASE_OVER;
    g->winner = winner;
    g->landlord_won = (winner == g->landlord);
    pb_ddz_settle(g);
}

bool pb_ddz_action(pb_ddz_t *g, uint8_t player, const pb_ddz_action_t *action,
                   const char **reason)
{
    if (reason) {
        *reason = NULL;
    }
    if (!g || !action || player >= PB_DDZ_PLAYERS) {
        if (reason) {
            *reason = "bad request";
        }
        return false;
    }
    if (g->finished || g->phase == PB_DDZ_PHASE_OVER) {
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
    if (g->turns++ > PB_DDZ_MAX_TURNS) {
        if (reason) {
            *reason = "turn limit";
        }
        return false;
    }

    if (g->phase == PB_DDZ_PHASE_BIDDING && action->type == PB_DDZ_ACTION_SHOW) {
        /* 欢乐斗地主 明牌: reveal on your own bidding turn and keep the turn.
         * The reveal itself doubles the round, so the seat still has to bid or
         * pass afterwards. */
        if (!pb_ddz_can_show(g, player)) {
            if (reason) {
                *reason = "cannot show now";
            }
            return false;
        }
        g->shown[player] = true;
        if (g->show_count < 0xFF) {
            g->show_count++;
        }
        return true;
    }

    if (g->phase == PB_DDZ_PHASE_BIDDING) {
        if (action->type != PB_DDZ_ACTION_BID) {
            if (reason) {
                *reason = "bid expected";
            }
            return false;
        }
        if (action->value > g->cfg.max_bid) {
            if (reason) {
                *reason = "bid out of range";
            }
            return false;
        }
        if (action->value != 0 && action->value <= g->bid_high) {
            if (reason) {
                *reason = "bid too low";
            }
            return false;
        }
        g->bids[player] = action->value;
        g->bid_acted |= (uint8_t)(1u << player);
        g->bid_count++;
        if (action->value > g->bid_high) {
            g->bid_high = action->value;
            g->bid_leader = player;
        }
        if (g->bid_high == g->cfg.max_bid || g->bid_count >= PB_DDZ_PLAYERS) {
            if (g->bid_high == 0) {
                /* Everybody passed: the round is redealt with a fresh seed. */
                uint64_t seed = (uint64_t)g->turns * 0x9E3779B97F4A7C15ULL + 12345u;
                for (int i = 0; i < PB_DDZ_PLAYERS; i++) {
                    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
                    seed ^= g->hands[i];
                }
                uint8_t first = (uint8_t)((g->current + 1) % PB_DDZ_PLAYERS);
                pb_ddz_redeal(g, seed);
                g->current = first;
                return true;
            }
            ddz_begin_play(g, g->bid_leader);
            return true;
        }
        g->current = (uint8_t)((g->current + 1) % PB_DDZ_PLAYERS);
        return true;
    }

    /* Playing phase. */
    const bool free_lead = (g->last_player == 0xFF) || (g->last_player == player);
    if (action->type == PB_DDZ_ACTION_PASS) {
        if (free_lead) {
            if (reason) {
                *reason = "must play when leading";
            }
            return false;
        }
        g->passes++;
        g->current = (uint8_t)((g->current + 1) % PB_DDZ_PLAYERS);
        if (g->passes >= PB_DDZ_PLAYERS - 1) {
            g->passes = 0;
            g->current = g->last_player;
            g->last_player = 0xFF;
            memset(&g->last_combo, 0, sizeof(g->last_combo));
        }
        return true;
    }
    if (action->type != PB_DDZ_ACTION_PLAY) {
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
    if (!pb_combo_parse(action->cards, pb_combo_rules_doudizhu_default(), &combo)) {
        if (reason) {
            *reason = "illegal combo";
        }
        return false;
    }
    if (!free_lead) {
        if (!pb_combo_beats(&combo, &g->last_combo, pb_combo_rules_doudizhu_default())) {
            if (reason) {
                *reason = "does not beat the table";
            }
            return false;
        }
    }

    g->hands[player] &= ~action->cards;
    g->played_cards[player] = (uint8_t)(g->played_cards[player] + combo.count);
    if (g->plays[player] < 0xFF) {
        g->plays[player]++;
    }
    if (player != g->landlord) {
        g->farmer_played = true;
    }
    if (combo.type == PB_COMBO_BOMB || combo.type == PB_COMBO_ROCKET) {
        g->bombs++;
    }
    g->passes = 0;
    g->last_player = player;
    g->last_combo = combo;

    if (g->hands[player] == 0) {
        ddz_finish(g, player);
        return true;
    }
    g->current = (uint8_t)((g->current + 1) % PB_DDZ_PLAYERS);
    return true;
}

int pb_ddz_legal_plays(const pb_ddz_t *g, uint8_t player, pb_combo_t *out, int out_max)
{
    if (!g || player >= PB_DDZ_PLAYERS || g->phase != PB_DDZ_PHASE_PLAYING) {
        return 0;
    }
    const bool free_lead = (g->last_player == 0xFF) || (g->last_player == player);
    const pb_combo_t *prev = free_lead ? NULL : &g->last_combo;
    return pb_combo_find_plays(g->hands[player], prev, pb_combo_rules_doudizhu_default(), out, out_max);
}
