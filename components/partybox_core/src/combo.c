#include "pb/combo.h"

#include <string.h>

void pb_combo_rules_doudizhu(pb_combo_rules_t *rules)
{
    memset(rules, 0, sizeof(*rules));
    rules->allow_rocket = true;
    rules->allow_bomb = true;
    rules->allow_four_two = true;
    rules->allow_airplane = true;
    rules->allow_triple_pair = true;
    rules->allow_triple_single = true;
    rules->bomb_min_count = 4;
    rules->min_straight = 5;
    rules->min_pair_straight = 3;
    rules->min_airplane = 2;
    rules->rocket_beats_bomb = true;
}

void pb_combo_rules_paodekuai(pb_combo_rules_t *rules)
{
    memset(rules, 0, sizeof(*rules));
    /* Pao De Kuai (16 / 15 card variants) is a straight trick game: only combos
     * of the same shape and length can follow each other. Four of a kind is the
     * bomb; there is no rocket. */
    rules->allow_rocket = false;
    rules->allow_bomb = true;
    rules->allow_four_two = false;
    rules->allow_airplane = false;
    rules->allow_triple_pair = true;
    rules->allow_triple_single = true;
    rules->bomb_min_count = 4;
    rules->min_straight = 5;
    rules->min_pair_straight = 2;
    rules->min_airplane = 2;
    rules->rocket_beats_bomb = true;
}

const pb_combo_rules_t *pb_combo_rules_doudizhu_default(void)
{
    static pb_combo_rules_t rules;
    static bool ready;
    if (!ready) {
        pb_combo_rules_doudizhu(&rules);
        ready = true;
    }
    return &rules;
}

const pb_combo_rules_t *pb_combo_rules_paodekuai_default(void)
{
    static pb_combo_rules_t rules;
    static bool ready;
    if (!ready) {
        pb_combo_rules_paodekuai(&rules);
        ready = true;
    }
    return &rules;
}

const char *pb_combo_type_name(pb_combo_type_t type)
{
    switch (type) {
    case PB_COMBO_SINGLE:
        return "single";
    case PB_COMBO_PAIR:
        return "pair";
    case PB_COMBO_TRIPLE:
        return "triple";
    case PB_COMBO_TRIPLE_SINGLE:
        return "triple_single";
    case PB_COMBO_TRIPLE_PAIR:
        return "triple_pair";
    case PB_COMBO_STRAIGHT:
        return "straight";
    case PB_COMBO_PAIR_STRAIGHT:
        return "pair_straight";
    case PB_COMBO_AIRPLANE:
        return "airplane";
    case PB_COMBO_AIRPLANE_SINGLE:
        return "airplane_single";
    case PB_COMBO_AIRPLANE_PAIR:
        return "airplane_pair";
    case PB_COMBO_FOUR_TWO_SINGLE:
        return "four_two_single";
    case PB_COMBO_FOUR_TWO_PAIR:
        return "four_two_pair";
    case PB_COMBO_BOMB:
        return "bomb";
    case PB_COMBO_ROCKET:
        return "rocket";
    default:
        return "none";
    }
}

/* -------------------------------------------------------------------------- */

static void combo_set(pb_combo_t *out, pb_combo_type_t type, uint8_t main_rank,
                      uint8_t chain, pb_cards_t cards)
{
    out->type = type;
    out->main_rank = main_rank;
    out->chain = chain;
    out->count = (uint8_t)pb_cards_count(cards);
    out->cards = cards;
}

/* Consecutive ranks are those 0..PB_MAX_CHAIN_RANK that are present exactly
 * `want` times. Everything not in a consecutive run must be explained by the
 * wings, so we return the mask of the run and let callers validate the rest. */
static pb_cards_t consecutive_run(const uint8_t *counts, uint8_t want, uint8_t min_len,
                                 uint8_t *out_len, uint8_t *out_high)
{
    uint8_t best_len = 0;
    uint8_t best_high = 0;
    uint8_t run = 0;
    for (int r = 0; r <= PB_MAX_CHAIN_RANK; r++) {
        if (counts[r] == want) {
            run++;
            if (run > best_len) {
                best_len = run;
                best_high = (uint8_t)r;
            }
        } else {
            run = 0;
        }
    }
    if (best_len < min_len) {
        *out_len = 0;
        *out_high = 0;
        return 0;
    }
    *out_len = best_len;
    *out_high = best_high;
    pb_cards_t mask = 0;
    for (uint8_t i = 0; i < best_len; i++) {
        mask |= pb_rank_mask((uint8_t)(best_high - i));
    }
    return mask;
}

static uint8_t highest_rank(pb_cards_t cards)
{
    for (int r = PB_RANK_COUNT - 1; r >= 0; r--) {
        if ((cards & pb_rank_mask((uint8_t)r)) != 0) {
            return (uint8_t)r;
        }
    }
    return 0;
}

/* Does `wings` consist of exactly `groups` ranks whose group sizes match
 * `shapes` (0 = any single card, otherwise a group of that many equal ranks)? */
static bool wings_match(pb_cards_t wings, const uint8_t *shapes, int groups)
{
    if (wings == 0) {
        return groups == 0;
    }
    uint8_t local[PB_RANK_COUNT];
    pb_rank_counts(wings, local);

    int used_groups = 0;
    uint8_t used_shapes[8];
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (local[r] == 0) {
            continue;
        }
        if (local[r] > 4 || used_groups >= 8) {
            return false;
        }
        used_shapes[used_groups++] = local[r];
    }
    if (used_groups != groups) {
        return false;
    }
    /* Match shapes as a multiset. */
    for (int g = 0; g < groups; g++) {
        bool matched = false;
        for (int u = 0; u < used_groups; u++) {
            if (used_shapes[u] == 0xFF) {
                continue;
            }
            if (shapes[g] == 0 ? (used_shapes[u] <= 2) : (used_shapes[u] == shapes[g])) {
                used_shapes[u] = 0xFF;
                matched = true;
                break;
            }
        }
        if (!matched) {
            return false;
        }
    }
    return true;
}

bool pb_combo_parse(pb_cards_t cards, const pb_combo_rules_t *rules, pb_combo_t *out)
{
    pb_combo_t tmp;
    if (!out) {
        out = &tmp;
    }
    memset(out, 0, sizeof(*out));
    if (cards == 0 || (cards & ~PB_CARDS_ALL) != 0) {
        return false;
    }
    const int n = pb_cards_count(cards);
    uint8_t counts[PB_RANK_COUNT];
    pb_rank_counts(cards, counts);

    /* Rocket: both jokers. */
    if (n == 2 && cards == (pb_card_bit(PB_CARD_JOKER_SMALL) | pb_card_bit(PB_CARD_JOKER_BIG))) {
        if (!rules->allow_rocket) {
            return false;
        }
        combo_set(out, PB_COMBO_ROCKET, PB_RANK_JOKER_BIG, 1, cards);
        return true;
    }

    /* Find the biggest "same rank" group. */
    int max_count = 0;
    uint8_t max_rank = 0;
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (counts[r] > max_count) {
            max_count = counts[r];
            max_rank = (uint8_t)r;
        }
    }

    if (max_count >= rules->bomb_min_count && rules->allow_bomb) {
        /* A pure group of identical cards is the bomb (n cards of one rank). */
        if (n == max_count && max_count >= rules->bomb_min_count &&
            max_rank <= PB_RANK_2) {
            combo_set(out, PB_COMBO_BOMB, max_rank, 1, cards);
            return true;
        }
    }

    switch (n) {
    case 1:
        combo_set(out, PB_COMBO_SINGLE, pb_card_rank((uint8_t)pb_cards_lowest(cards)), 1, cards);
        return true;
    case 2:
        if (max_count == 2) {
            combo_set(out, PB_COMBO_PAIR, max_rank, 1, cards);
            return true;
        }
        return false;
    case 3:
        if (max_count == 3) {
            combo_set(out, PB_COMBO_TRIPLE, max_rank, 1, cards);
            return true;
        }
        return false;
    case 4:
        if (max_count == 4 && rules->allow_bomb && rules->bomb_min_count <= 4) {
            combo_set(out, PB_COMBO_BOMB, max_rank, 1, cards);
            return true;
        }
        if (max_count == 3 && rules->allow_triple_single) {
            combo_set(out, PB_COMBO_TRIPLE_SINGLE, max_rank, 1, cards);
            return true;
        }
        /* Two pairs may still be a pair straight, keep looking. */
        break;
    case 5:
        if (rules->allow_triple_pair) {
            /* Exactly a triple plus a pair (333 + 44). The old test only looked
             * at the largest group, so a triple with two different kickers
             * (333 + 4 + 5) was accepted as a triple pair and could then beat
             * a real 333 + 44. */
            int groups = 0;
            int triple = -1;
            int pair = -1;
            for (int r = 0; r < PB_RANK_COUNT; r++) {
                if (counts[r] == 0) {
                    continue;
                }
                groups++;
                if (counts[r] == 3) {
                    triple = r;
                } else if (counts[r] == 2) {
                    pair = r;
                }
            }
            if (groups == 2 && triple >= 0 && pair >= 0) {
                combo_set(out, PB_COMBO_TRIPLE_PAIR, (uint8_t)triple, 1, cards);
                return true;
            }
        }
        break;
    default:
        break;
    }

    /* Four with two: 6 cards = 4 + 1 + 1, 8 cards = 4 + 2 + 2. */
    if (rules->allow_four_two && max_count == 4 && max_rank <= PB_RANK_2) {
        pb_cards_t rest = cards & ~pb_rank_mask(max_rank);
        uint8_t rest_counts[PB_RANK_COUNT];
        pb_rank_counts(rest, rest_counts);
        if (n == 6) {
            int ranks = 0;
            bool ok = true;
            for (int r = 0; r < PB_RANK_COUNT; r++) {
                if (rest_counts[r] == 0) {
                    continue;
                }
                if (rest_counts[r] != 1) {
                    ok = false;
                    break;
                }
                ranks++;
            }
            if (ok && ranks == 2) {
                combo_set(out, PB_COMBO_FOUR_TWO_SINGLE, max_rank, 1, cards);
                return true;
            }
        } else if (n == 8) {
            int pairs = 0;
            bool ok = true;
            for (int r = 0; r < PB_RANK_COUNT; r++) {
                if (rest_counts[r] == 0) {
                    continue;
                }
                if (rest_counts[r] != 2) {
                    ok = false;
                    break;
                }
                pairs++;
            }
            if (ok && pairs == 2) {
                combo_set(out, PB_COMBO_FOUR_TWO_PAIR, max_rank, 1, cards);
                return true;
            }
        }
    }

    /* Straights: every card a single rank, consecutive, at least min_straight. */
    if (n >= rules->min_straight) {
        bool all_single = true;
        for (int r = 0; r < PB_RANK_COUNT; r++) {
            if (counts[r] > 1) {
                all_single = false;
                break;
            }
        }
        if (all_single) {
            uint8_t len = 0, high = 0;
            pb_cards_t run = consecutive_run(counts, 1, rules->min_straight, &len, &high);
            /* `run` is a rank mask (four bits per rank), so the test is "every
             * card lies inside the run", not equality with the bitmap. */
            if (run != 0 && (cards & ~run) == 0 && pb_cards_count(cards) == len) {
                combo_set(out, PB_COMBO_STRAIGHT, high, len, cards);
                return true;
            }
        }
    }

    /* Pair straights: every rank exactly twice, `min_pair_straight` ranks. The
     * card count can be below `min_straight` (two pairs in Pao De Kuai). */
    if (n >= rules->min_pair_straight * 2 && n % 2 == 0) {
        bool all_pair = true;
        for (int r = 0; r < PB_RANK_COUNT; r++) {
            if (counts[r] != 0 && counts[r] != 2) {
                all_pair = false;
                break;
            }
        }
        if (all_pair) {
            uint8_t len = 0, high = 0;
            pb_cards_t run = consecutive_run(counts, 2, rules->min_pair_straight, &len, &high);
            if (run != 0 && (cards & ~run) == 0 && n == len * 2) {
                combo_set(out, PB_COMBO_PAIR_STRAIGHT, high, len, cards);
                return true;
            }
        }
    }

    /* Airplanes: runs of triples, optionally with wings. */
    if (rules->allow_airplane) {
        uint8_t len = 0, high = 0;
        pb_cards_t run = consecutive_run(counts, 3, rules->min_airplane, &len, &high);
        if (run != 0) {
            pb_cards_t wings = cards & ~run;
            int wing_cards = pb_cards_count(wings);
            if (wing_cards == 0) {
                combo_set(out, PB_COMBO_AIRPLANE, high, len, cards);
                return true;
            }
            uint8_t shapes[8];
            if (wing_cards == len) {
                for (int i = 0; i < len; i++) {
                    shapes[i] = 0; /* any singles, but no pair may stand alone */
                }
                uint8_t wing_counts[PB_RANK_COUNT];
                pb_rank_counts(wings, wing_counts);
                int groups = 0;
                bool ok = true;
                for (int r = 0; r < PB_RANK_COUNT; r++) {
                    if (wing_counts[r] == 0) {
                        continue;
                    }
                    if (wing_counts[r] > 2) {
                        ok = false;
                        break;
                    }
                    groups++;
                }
                if (ok && groups == len && wings_match(wings, shapes, len)) {
                    combo_set(out, PB_COMBO_AIRPLANE_SINGLE, high, len, cards);
                    return true;
                }
            } else if (wing_cards == len * 2) {
                for (int i = 0; i < len; i++) {
                    shapes[i] = 2;
                }
                if (wings_match(wings, shapes, len)) {
                    combo_set(out, PB_COMBO_AIRPLANE_PAIR, high, len, cards);
                    return true;
                }
            }
        }
    }

    return false;
}

static bool is_bomb_like(const pb_combo_t *c)
{
    return c->type == PB_COMBO_BOMB || c->type == PB_COMBO_ROCKET;
}

bool pb_combo_beats(const pb_combo_t *candidate, const pb_combo_t *prev,
                    const pb_combo_rules_t *rules)
{
    if (!candidate || candidate->type == PB_COMBO_NONE) {
        return false;
    }
    if (!prev || prev->type == PB_COMBO_NONE) {
        return true;
    }
    if (candidate->type == PB_COMBO_ROCKET) {
        return rules->rocket_beats_bomb || prev->type != PB_COMBO_ROCKET ? true : false;
    }
    if (candidate->type == PB_COMBO_BOMB) {
        if (prev->type == PB_COMBO_ROCKET) {
            return false;
        }
        if (prev->type == PB_COMBO_BOMB) {
            if (candidate->count != prev->count) {
                return candidate->count > prev->count;
            }
            return candidate->main_rank > prev->main_rank;
        }
        return true;
    }
    if (is_bomb_like(prev)) {
        return false;
    }
    if (candidate->type != prev->type || candidate->count != prev->count ||
        candidate->chain != prev->chain) {
        return false;
    }
    if (prev->type == PB_COMBO_SINGLE) {
        /* In Dou Dizhu only the rank matters; Pao De Kuai callers remove the
         * card that has already been played, so a strictly higher rank wins in
         * both games. */
        return candidate->main_rank > prev->main_rank;
    }
    return candidate->main_rank > prev->main_rank;
}

/* ---- enumerating candidate plays ------------------------------------------ */

#define PB_MAX_PLAYS 512

/* Appends one candidate. Only plays that were actually stored are counted, so
 * the return value of pb_combo_find_plays() is always <= out_max and callers
 * can loop over it without running past their array. A NULL `out` only counts. */
static void push(pb_combo_t *out, int out_max, int *n, pb_combo_type_t type,
                 uint8_t main, uint8_t chain, pb_cards_t cards)
{
    if (!out) {
        (*n)++;
        return;
    }
    if (*n >= out_max) {
        return;
    }
    combo_set(&out[*n], type, main, chain, cards);
    (*n)++;
}

static bool beats_simple(pb_combo_type_t type, uint8_t main, uint8_t chain, uint8_t count,
                         const pb_combo_t *prev, const pb_combo_rules_t *rules)
{
    if (!prev || prev->type == PB_COMBO_NONE) {
        return true;
    }
    if (prev->type == PB_COMBO_ROCKET) {
        return false;
    }
    if (prev->type == PB_COMBO_BOMB) {
        return type == PB_COMBO_BOMB;
    }
    if (type == PB_COMBO_BOMB) {
        return rules->allow_bomb;
    }
    if (type != prev->type || count != prev->count || chain != prev->chain) {
        return false;
    }
    return main > prev->main_rank;
}

int pb_combo_find_plays(pb_cards_t hand, const pb_combo_t *prev,
                        const pb_combo_rules_t *rules, pb_combo_t *out, int out_max)
{
    uint8_t counts[PB_RANK_COUNT];
    pb_rank_counts(hand, counts);
    int n = 0;
    const bool free_lead = (!prev || prev->type == PB_COMBO_NONE);

    /* Singles. */
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (counts[r] == 0) {
            continue;
        }
        if (!prev || prev->type == PB_COMBO_NONE) {
            pb_cards_t one = 0;
            pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 1, &one);
            push(out, out_max, &n, PB_COMBO_SINGLE, (uint8_t)r, 1, one);
        } else if (prev->type == PB_COMBO_SINGLE && !is_bomb_like(prev) &&
                   r > prev->main_rank) {
            pb_cards_t one = 0;
            pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 1, &one);
            push(out, out_max, &n, PB_COMBO_SINGLE, (uint8_t)r, 1, one);
        }
    }

    /* Pairs, triples, bombs. */
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (counts[r] >= 2) {
            pb_cards_t two = 0;
            pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 2, &two);
            if (beats_simple(PB_COMBO_PAIR, (uint8_t)r, 1, 2, prev, rules)) {
                push(out, out_max, &n, PB_COMBO_PAIR, (uint8_t)r, 1, two);
            }
        }
        if (counts[r] >= 3) {
            pb_cards_t three = 0;
            pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 3, &three);
            if (beats_simple(PB_COMBO_TRIPLE, (uint8_t)r, 1, 3, prev, rules)) {
                push(out, out_max, &n, PB_COMBO_TRIPLE, (uint8_t)r, 1, three);
            }
        }
        if (counts[r] >= rules->bomb_min_count && rules->allow_bomb) {
            pb_cards_t bomb = 0;
            pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), rules->bomb_min_count, &bomb);
            /* A bomb beats any non bomb trick, so it belongs in the candidate
             * list of a player who is following too - the old test only offered
             * bombs while leading or answering another bomb, which meant neither
             * the hint button nor the robot ever played one. */
            bool can_beat;
            if (!prev || prev->type == PB_COMBO_NONE) {
                can_beat = true;
            } else if (prev->type == PB_COMBO_ROCKET) {
                can_beat = false; /* nothing beats the rocket, not even a bomb */
            } else if (prev->type == PB_COMBO_BOMB) {
                can_beat = counts[r] > prev->count ||
                           (counts[r] == prev->count && r > prev->main_rank);
            } else {
                can_beat = true;
            }
            if (can_beat) {
                push(out, out_max, &n, PB_COMBO_BOMB, (uint8_t)r, 1, bomb);
            }
        }
    }

    if (rules->allow_rocket && (hand & pb_rank_mask(PB_RANK_JOKER_SMALL)) &&
        (hand & pb_rank_mask(PB_RANK_JOKER_BIG))) {
        if (!prev || prev->type != PB_COMBO_ROCKET) {
            push(out, out_max, &n, PB_COMBO_ROCKET, PB_RANK_JOKER_BIG, 1,
                 hand & (pb_rank_mask(PB_RANK_JOKER_SMALL) | pb_rank_mask(PB_RANK_JOKER_BIG)));
        }
    }

    /* Bomb-like single rank sets are covered above; now the straights. */
    for (int len = rules->min_straight; len <= 12; len++) {
        for (int high = len - 1; high <= PB_MAX_CHAIN_RANK; high++) {
            pb_cards_t run = 0;
            bool ok = true;
            for (int i = 0; i < len; i++) {
                int r = high - i;
                if (r < 0 || counts[r] < 1) {
                    ok = false;
                    break;
                }
                pb_cards_t one = 0;
                pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 1, &one);
                run |= one;
            }
            if (!ok || pb_cards_count(run) != len) {
                continue;
            }
            if (beats_simple(PB_COMBO_STRAIGHT, (uint8_t)high, (uint8_t)len, (uint8_t)len,
                             prev, rules)) {
                push(out, out_max, &n, PB_COMBO_STRAIGHT, (uint8_t)high, (uint8_t)len, run);
            }
        }
    }

    /* Pair straights. */
    for (int len = rules->min_pair_straight; len <= 10; len++) {
        for (int high = len - 1; high <= PB_MAX_CHAIN_RANK; high++) {
            pb_cards_t run = 0;
            bool ok = true;
            for (int i = 0; i < len; i++) {
                int r = high - i;
                if (r < 0 || counts[r] < 2) {
                    ok = false;
                    break;
                }
                pb_cards_t two = 0;
                pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 2, &two);
                run |= two;
            }
            if (!ok || pb_cards_count(run) != len * 2) {
                continue;
            }
            if (beats_simple(PB_COMBO_PAIR_STRAIGHT, (uint8_t)high, (uint8_t)len,
                             (uint8_t)(len * 2), prev, rules)) {
                push(out, out_max, &n, PB_COMBO_PAIR_STRAIGHT, (uint8_t)high, (uint8_t)len,
                     run);
            }
        }
    }

    /* Triple + single / triple + pair. */
    if (rules->allow_triple_single || rules->allow_triple_pair) {
        for (int r = 0; r < PB_RANK_COUNT; r++) {
            if (counts[r] < 3 || r > PB_RANK_2) {
                continue;
            }
            pb_cards_t three = 0;
            pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 3, &three);
            if (rules->allow_triple_single) {
                for (int k = 0; k < PB_RANK_COUNT; k++) {
                    if (k == r || counts[k] < 1) {
                        continue;
                    }
                    pb_cards_t one = 0;
                    pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)k), 1, &one);
                    if (beats_simple(PB_COMBO_TRIPLE_SINGLE, (uint8_t)r, 1, 4, prev, rules)) {
                        push(out, out_max, &n, PB_COMBO_TRIPLE_SINGLE, (uint8_t)r, 1,
                             three | one);
                    }
                    break; /* one representative wing is enough for the robot */
                }
            }
            if (rules->allow_triple_pair) {
                for (int k = 0; k < PB_RANK_COUNT; k++) {
                    if (k == r || counts[k] < 2) {
                        continue;
                    }
                    pb_cards_t two = 0;
                    pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)k), 2, &two);
                    if (beats_simple(PB_COMBO_TRIPLE_PAIR, (uint8_t)r, 1, 5, prev, rules)) {
                        push(out, out_max, &n, PB_COMBO_TRIPLE_PAIR, (uint8_t)r, 1,
                             three | two);
                    }
                    break;
                }
            }
        }
    }

    /* Four with two, only as a free lead or when following the same shape. */
    if (rules->allow_four_two && rules->bomb_min_count == 4) {
        for (int r = 0; r < PB_RANK_COUNT; r++) {
            if (counts[r] < 4 || r > PB_RANK_2) {
                continue;
            }
            pb_cards_t four = 0;
            pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 4, &four);
            pb_cards_t rest = hand & ~four;
            /* 4 + 1 + 1 */
            pb_cards_t singles = 0;
            int found = 0;
            for (int k = 0; k < PB_RANK_COUNT && found < 2; k++) {
                if (k == r || counts[k] < 1) {
                    continue;
                }
                pb_cards_t one = 0;
                pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)k), 1, &one);
                singles |= one;
                found++;
            }
            if (found == 2 && beats_simple(PB_COMBO_FOUR_TWO_SINGLE, (uint8_t)r, 1, 6, prev,
                                           rules)) {
                push(out, out_max, &n, PB_COMBO_FOUR_TWO_SINGLE, (uint8_t)r, 1, four | singles);
            }
            /* 4 + 2 + 2 */
            uint8_t rc[PB_RANK_COUNT];
            pb_rank_counts(rest, rc);
            pb_cards_t pairs = 0;
            found = 0;
            for (int k = 0; k < PB_RANK_COUNT && found < 2; k++) {
                if (rc[k] < 2) {
                    continue;
                }
                pb_cards_t two = 0;
                pb_cards_take_lowest(rest & pb_rank_mask((uint8_t)k), 2, &two);
                pairs |= two;
                found++;
            }
            if (found == 2 && beats_simple(PB_COMBO_FOUR_TWO_PAIR, (uint8_t)r, 1, 8, prev,
                                           rules)) {
                push(out, out_max, &n, PB_COMBO_FOUR_TWO_PAIR, (uint8_t)r, 1, four | pairs);
            }
        }
    }

    /* Airplanes (pure and winged). */
    if (rules->allow_airplane && rules->bomb_min_count == 4) {
        for (int len = rules->min_airplane; len <= 6; len++) {
            for (int high = len - 1; high <= PB_MAX_CHAIN_RANK; high++) {
                pb_cards_t run = 0;
                bool ok = true;
                for (int i = 0; i < len; i++) {
                    int r = high - i;
                    if (r < 0 || counts[r] < 3) {
                        ok = false;
                        break;
                    }
                    pb_cards_t three = 0;
                    pb_cards_take_lowest(hand & pb_rank_mask((uint8_t)r), 3, &three);
                    run |= three;
                }
                if (!ok) {
                    continue;
                }
                if (beats_simple(PB_COMBO_AIRPLANE, (uint8_t)high, (uint8_t)len,
                                 (uint8_t)(len * 3), prev, rules)) {
                    push(out, out_max, &n, PB_COMBO_AIRPLANE, (uint8_t)high, (uint8_t)len,
                         run);
                }
                pb_cards_t rest = hand & ~run;
                uint8_t rc[PB_RANK_COUNT];
                pb_rank_counts(rest, rc);
                /* Wings must come from ranks outside the body. A run of two
                 * triples taken from four-of-a-kind ranks leaves a spare card
                 * behind on the same rank, and using it as a wing produced a
                 * combo that pb_combo_parse() rejects: the player then saw a
                 * hint that the server refused. */
                const int body_low = high - len + 1;
                /* Winged with singles. */
                pb_cards_t wings = 0;
                int groups = 0;
                for (int k = 0; k < PB_RANK_COUNT && groups < len; k++) {
                    if (k >= body_low && k <= high) {
                        continue;
                    }
                    if (rc[k] < 1) {
                        continue;
                    }
                    pb_cards_t one = 0;
                    pb_cards_take_lowest(rest & pb_rank_mask((uint8_t)k), 1, &one);
                    wings |= one;
                    groups++;
                }
                if (groups == len &&
                    beats_simple(PB_COMBO_AIRPLANE_SINGLE, (uint8_t)high, (uint8_t)len,
                                 (uint8_t)(len * 4), prev, rules)) {
                    push(out, out_max, &n, PB_COMBO_AIRPLANE_SINGLE, (uint8_t)high,
                         (uint8_t)len, run | wings);
                }
                /* Winged with pairs. */
                wings = 0;
                groups = 0;
                for (int k = 0; k < PB_RANK_COUNT && groups < len; k++) {
                    if (k >= body_low && k <= high) {
                        continue;
                    }
                    if (rc[k] < 2) {
                        continue;
                    }
                    pb_cards_t two = 0;
                    pb_cards_take_lowest(rest & pb_rank_mask((uint8_t)k), 2, &two);
                    wings |= two;
                    groups++;
                }
                if (groups == len &&
                    beats_simple(PB_COMBO_AIRPLANE_PAIR, (uint8_t)high, (uint8_t)len,
                                 (uint8_t)(len * 5), prev, rules)) {
                    push(out, out_max, &n, PB_COMBO_AIRPLANE_PAIR, (uint8_t)high,
                         (uint8_t)len, run | wings);
                }
            }
        }
    }

    return n;
}
