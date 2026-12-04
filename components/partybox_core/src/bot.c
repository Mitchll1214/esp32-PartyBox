#include "pb/bot.h"

#include <string.h>

static int rank_strength(uint8_t rank)
{
    /* Higher is stronger. Jokers outrank everything, 2 above A. */
    return (int)rank;
}

/* Compare two combos for "how much do I want to keep this": bombs and rockets
 * are precious, long combos are good because they shed many cards. */
static int lead_value(const pb_combo_t *c)
{
    if (c->type == PB_COMBO_ROCKET) {
        return -1000;
    }
    if (c->type == PB_COMBO_BOMB) {
        return -500 - (int)c->main_rank;
    }
    int value = c->count * 10;
    if (c->main_rank >= PB_RANK_2) {
        value -= 40;
    }
    if (c->main_rank >= PB_RANK_A) {
        value -= 15;
    }
    return value;
}

bool pb_bot_choose_lead(const pb_combo_t *plays, int count, const pb_bot_view_t *view,
                        pb_combo_t *out)
{
    if (!plays || count <= 0 || !out) {
        return false;
    }
    int best = -1;
    int best_score = -1000000;
    for (int i = 0; i < count; i++) {
        const pb_combo_t *c = &plays[i];
        int score = lead_value(c);
        /* If the hand can be emptied in one go, always do it. */
        if (c->count == view->hand_cards) {
            score += 100000;
        }
        /* Prefer to lead low cards, and avoid handing the next player a win. */
        score -= (int)c->main_rank;
        if (c->main_rank >= PB_RANK_2 && view->hand_cards > c->count) {
            score -= 50;
        }
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    if (best < 0) {
        return false;
    }
    *out = plays[best];
    return true;
}

bool pb_bot_choose_follow(const pb_combo_t *plays, int count, const pb_combo_t *prev,
                          const pb_bot_view_t *view, pb_combo_t *out)
{
    if (!plays || count <= 0 || !out || !prev) {
        return false;
    }
    /* Teammate check: if the current trick is held by a team-mate and they are
     * close to finishing, let them keep it. */
    bool let_teammate_win = false;
    if (prev->type != PB_COMBO_NONE) {
        for (uint8_t s = 0; s < view->seat_count; s++) {
            if (s == view->self_seat || !view->teammate[s]) {
                continue;
            }
            if (view->opponent_cards[s] > 0 && view->opponent_cards[s] <= 2) {
                let_teammate_win = true;
            }
        }
    }

    int best = -1;
    int best_score = -1000000;
    bool best_is_bomb = false;
    for (int i = 0; i < count; i++) {
        const pb_combo_t *c = &plays[i];
        bool bomb = (c->type == PB_COMBO_BOMB || c->type == PB_COMBO_ROCKET);
        int score;
        if (bomb) {
            /* Only bomb when the opponent is about to win, or when this is the
             * last play anyway. */
            score = -300;
            int min_opponent = 255;
            for (uint8_t s = 0; s < view->seat_count; s++) {
                if (s == view->self_seat || view->teammate[s] || view->opponent_cards[s] == 0) {
                    continue;
                }
                if (view->opponent_cards[s] < min_opponent) {
                    min_opponent = view->opponent_cards[s];
                }
            }
            if (min_opponent <= 2) {
                score += 310;
            }
            if (c->count == view->hand_cards) {
                score += 1000;
            }
        } else {
            score = 100 - (int)c->main_rank;
            if (c->count == view->hand_cards) {
                score += 100000;
            }
            if (let_teammate_win) {
                score -= 200;
            }
        }
        if (score > best_score) {
            best_score = score;
            best = i;
            best_is_bomb = bomb;
        }
    }
    if (best < 0) {
        return false;
    }
    if (let_teammate_win && best_is_bomb && best_score < 200) {
        return false;
    }
    if (best_is_bomb && best_score < 0) {
        return false;
    }
    *out = plays[best];
    return true;
}

uint8_t pb_bot_ddz_bid(uint8_t hand_counts[15], uint8_t current_high, uint8_t max_bid)
{
    /* Simple heuristic: value the top cards, then bid the highest value that is
     * still above the current high bid. */
    int strength = 0;
    strength += hand_counts[PB_RANK_JOKER_BIG] * 4;
    strength += hand_counts[PB_RANK_JOKER_SMALL] * 3;
    strength += hand_counts[PB_RANK_2] * 2;
    strength += hand_counts[PB_RANK_A];
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (hand_counts[r] == 4) {
            strength += 6; /* bomb in hand */
        }
    }
    uint8_t want;
    if (strength >= 14) {
        want = 3;
    } else if (strength >= 9) {
        want = 2;
    } else if (strength >= 5) {
        want = 1;
    } else {
        want = 0;
    }
    if (want > max_bid) {
        want = max_bid;
    }
    if (want <= current_high) {
        return 0;
    }
    return want;
}
