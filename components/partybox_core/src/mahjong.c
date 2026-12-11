/*
 * PartyBox core - Sichuan Mahjong (血战到底), 4 players.
 *
 * See pb/mahjong.h for the tile model and the documented simplifications.
 */
#include "pb/mahjong.h"

#include <string.h>

#include "pb/cards.h"

/* --------------------------------------------------------------------------
 * Configuration and small helpers
 * -------------------------------------------------------------------------- */

void pb_mj_config_default(pb_mj_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->base_score = 10;
    cfg->turn_seconds = 20;
    /* 欢乐麻将: 抢杠胡 + 查花猪/查大叫 are the default settlement now that the
     * rules live in the existing Mahjong entry instead of a second game id. */
    cfg->joy_rules = true;
}

uint8_t pb_mj_kind_suit(uint8_t kind)
{
    return (uint8_t)(kind / PB_MJ_SUIT_KINDS);
}

uint8_t pb_mj_cards_left(const pb_mj_t *g, uint8_t seat)
{
    if (!g || seat >= g->seats) {
        return 0;
    }
    return g->hand_count[seat];
}

uint8_t pb_mj_wall_left(const pb_mj_t *g)
{
    if (!g || g->wall_pos >= PB_MJ_WALL) {
        return 0;
    }
    return (uint8_t)(PB_MJ_WALL - g->wall_pos);
}

const char *pb_mj_hu_name(pb_mj_hu_type_t type)
{
    switch (type) {
    case PB_MJ_HU_PING:
        return "ping";
    case PB_MJ_HU_DUIDUI:
        return "duidui";
    case PB_MJ_HU_QINGYISE:
        return "qingyise";
    case PB_MJ_HU_QINGDUI:
        return "qingdui";
    case PB_MJ_HU_QIDUI:
        return "qidui";
    case PB_MJ_HU_LONGQIDUI:
        return "longqidui";
    case PB_MJ_HU_JINGOU:
        return "jingou";
    default:
        return "none";
    }
}

const char *pb_mj_meld_name(pb_mj_meld_type_t type)
{
    switch (type) {
    case PB_MJ_MELD_PENG:
        return "peng";
    case PB_MJ_MELD_GANG:
        return "gang";
    default:
        return "none";
    }
}

static bool mj_live(const pb_mj_t *g, uint8_t seat)
{
    return seat < g->seats && !g->hu[seat];
}

static uint8_t mj_live_count(const pb_mj_t *g)
{
    uint8_t n = 0;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (!g->hu[s]) {
            n++;
        }
    }
    return n;
}

/* Fill `out` with the hand of `seat` plus `extra` (0xFF for none). */
static void mj_counts_with(const pb_mj_t *g, uint8_t seat, uint8_t extra, uint8_t out[PB_MJ_KINDS])
{
    memset(out, 0, PB_MJ_KINDS);
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        out[k] = g->hands[seat].count[k];
    }
    if (extra < PB_MJ_KINDS) {
        out[extra] = (uint8_t)(out[extra] + 1);
    }
}

/* --------------------------------------------------------------------------
 * Hu recognition
 * -------------------------------------------------------------------------- */

/* Check that `c` splits into exactly `sets` melds (triplets or runs). */
static bool mj_sets(uint8_t c[PB_MJ_KINDS], int sets)
{
    int i = 0;
    while (i < PB_MJ_KINDS && c[i] == 0) {
        i++;
    }
    if (i == PB_MJ_KINDS) {
        return sets == 0;
    }
    if (sets == 0) {
        return false;
    }
    if (c[i] >= 3) {
        c[i] = (uint8_t)(c[i] - 3);
        bool ok = mj_sets(c, sets - 1);
        c[i] = (uint8_t)(c[i] + 3);
        if (ok) {
            return true;
        }
    }
    int rank = i % PB_MJ_SUIT_KINDS;
    if (rank <= PB_MJ_SUIT_KINDS - 3 && c[i + 1] && c[i + 2]) {
        c[i]--;
        c[i + 1]--;
        c[i + 2]--;
        bool ok = mj_sets(c, sets - 1);
        c[i]++;
        c[i + 1]++;
        c[i + 2]++;
        if (ok) {
            return true;
        }
    }
    return false;
}

/* Standard hand: one pair as the eyes plus `sets` melds. */
static bool mj_standard(uint8_t c[PB_MJ_KINDS], int sets)
{
    for (int i = 0; i < PB_MJ_KINDS; i++) {
        if (c[i] < 2) {
            continue;
        }
        c[i] = (uint8_t)(c[i] - 2);
        bool ok = mj_sets(c, sets);
        c[i] = (uint8_t)(c[i] + 2);
        if (ok) {
            return true;
        }
    }
    return false;
}

/* Same as mj_sets but triplets only (对对胡). */
static bool mj_sets_triplets(uint8_t c[PB_MJ_KINDS], int sets)
{
    for (int i = 0; i < PB_MJ_KINDS; i++) {
        if (c[i] == 0) {
            continue;
        }
        if (sets == 0 || c[i] < 3) {
            return false;
        }
        c[i] = (uint8_t)(c[i] - 3);
        bool ok = mj_sets_triplets(c, sets - 1);
        c[i] = (uint8_t)(c[i] + 3);
        return ok;
    }
    return sets == 0;
}

static bool mj_standard_triplets(uint8_t c[PB_MJ_KINDS], int sets)
{
    for (int i = 0; i < PB_MJ_KINDS; i++) {
        if (c[i] < 2) {
            continue;
        }
        c[i] = (uint8_t)(c[i] - 2);
        bool ok = mj_sets_triplets(c, sets);
        c[i] = (uint8_t)(c[i] + 2);
        if (ok) {
            return true;
        }
    }
    return false;
}

/* Seven pairs, optionally with one four-of-a-kind (龙七对). */
static bool mj_seven_pairs(uint8_t c[PB_MJ_KINDS], bool *dragon)
{
    int pairs = 0;
    bool has_four = false;
    for (int i = 0; i < PB_MJ_KINDS; i++) {
        if (c[i] == 0) {
            continue;
        }
        if (c[i] % 2 != 0) {
            return false;
        }
        if (c[i] == 4) {
            has_four = true;
        }
        pairs += c[i] / 2;
    }
    if (pairs != 7) {
        return false;
    }
    if (dragon) {
        *dragon = has_four;
    }
    return true;
}

/* Every tile in the hand and the melds shares one suit. */
static bool mj_single_suit(const pb_mj_t *g, uint8_t seat, uint8_t extra)
{
    int suit = -1;
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        int n = g->hands[seat].count[k];
        if ((int)k == (int)extra) {
            n++;
        }
        if (n == 0) {
            continue;
        }
        int s = (int)pb_mj_kind_suit((uint8_t)k);
        if (suit < 0) {
            suit = s;
        } else if (suit != s) {
            return false;
        }
    }
    for (uint8_t m = 0; m < g->meld_count[seat]; m++) {
        int s = (int)pb_mj_kind_suit(g->melds[seat][m].kind);
        if (suit < 0) {
            suit = s;
        } else if (suit != s) {
            return false;
        }
    }
    return suit >= 0;
}

/* The seat still holds a tile of its missing suit. */
static bool mj_has_que_tile(const pb_mj_t *g, uint8_t seat, uint8_t extra)
{
    uint8_t que = g->dingque[seat];
    if (que > 2) {
        return false;
    }
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        if (pb_mj_kind_suit((uint8_t)k) != que) {
            continue;
        }
        int n = g->hands[seat].count[k];
        if ((int)k == (int)extra) {
            n++;
        }
        if (n > 0) {
            return true;
        }
    }
    return false;
}

/* Recognise the complete hand `seat` would hold after adding `extra` (0xFF for
 * a self draw). Writes the type and the fan value. */
static bool mj_evaluate(const pb_mj_t *g, uint8_t seat, uint8_t extra, pb_mj_hu_type_t *type,
                        uint8_t *fan)
{
    if (seat >= g->seats || g->hu[seat]) {
        return false;
    }
    uint8_t c[PB_MJ_KINDS];
    mj_counts_with(g, seat, extra, c);
    int total = 0;
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        total += c[k];
    }
    int melds = g->meld_count[seat];
    int sets = 4 - melds;
    if (total != sets * 3 + 2) {
        return false;
    }
    if (mj_has_que_tile(g, seat, extra)) {
        return false;
    }

    bool seven = false, dragon = false;
    if (melds == 0) {
        seven = mj_seven_pairs(c, &dragon);
    }

    uint8_t work[PB_MJ_KINDS];
    memcpy(work, c, sizeof(work));
    bool standard = mj_standard(work, sets);
    bool triplets = false;
    if (standard && melds > 0) {
        memcpy(work, c, sizeof(work));
        triplets = mj_standard_triplets(work, sets);
        for (uint8_t m = 0; m < g->meld_count[seat] && triplets; m++) {
            if (g->melds[seat][m].type != PB_MJ_MELD_PENG &&
                g->melds[seat][m].type != PB_MJ_MELD_GANG) {
                triplets = false;
            }
        }
    } else if (standard) {
        memcpy(work, c, sizeof(work));
        triplets = mj_standard_triplets(work, sets);
    }

    pb_mj_hu_type_t t;
    uint8_t base;
    if (seven) {
        t = dragon ? PB_MJ_HU_LONGQIDUI : PB_MJ_HU_QIDUI;
        base = dragon ? 8 : 4;
    } else if (standard && melds == 4) {
        t = PB_MJ_HU_JINGOU;
        base = 4;
    } else if (standard) {
        t = triplets ? PB_MJ_HU_DUIDUI : PB_MJ_HU_PING;
        base = triplets ? 2 : 1;
    } else {
        return false;
    }

    bool qing = mj_single_suit(g, seat, extra);
    if (qing) {
        if (t == PB_MJ_HU_DUIDUI) {
            t = PB_MJ_HU_QINGDUI;
        } else if (t == PB_MJ_HU_PING) {
            t = PB_MJ_HU_QINGYISE;
        }
        base = (uint8_t)(base + 3);
    }

    if (type) {
        *type = t;
    }
    if (fan) {
        *fan = base;
    }
    return true;
}

bool pb_mj_can_hu(const pb_mj_t *g, uint8_t seat, uint8_t kind)
{
    if (!g || g->phase != PB_MJ_PHASE_PLAYING) {
        return false;
    }
    uint8_t extra = (kind == 0xFF) ? 0xFF : kind;
    return mj_evaluate(g, seat, extra, NULL, NULL);
}

bool pb_mj_can_hu_now(const pb_mj_t *g, uint8_t seat)
{
    if (!g || g->phase != PB_MJ_PHASE_PLAYING || !mj_live(g, seat)) {
        return false;
    }
    if (g->pending != PB_MJ_PEND_NONE) {
        return g->pending_seat == seat && g->pending_kind < PB_MJ_KINDS &&
               pb_mj_can_hu(g, seat, g->pending_kind);
    }
    return g->current == seat && g->drew && !g->must_discard && pb_mj_can_hu(g, seat, 0xFF);
}

/* --------------------------------------------------------------------------
 * Dealing
 * -------------------------------------------------------------------------- */

static void mj_shuffle_wall(pb_mj_t *g, uint64_t seed)
{
    uint8_t deck[PB_MJ_WALL];
    int n = 0;
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        for (int c = 0; c < 4; c++) {
            deck[n++] = (uint8_t)k;
        }
    }
    pb_rng_t rng;
    pb_rng_seed(&rng, seed);
    for (int i = PB_MJ_WALL - 1; i > 0; i--) {
        int j = (int)pb_rng_below(&rng, (uint32_t)(i + 1));
        uint8_t tmp = deck[i];
        deck[i] = deck[j];
        deck[j] = tmp;
    }
    memcpy(g->wall, deck, sizeof(deck));
}

void pb_mj_start(pb_mj_t *g, const pb_mj_config_t *cfg, uint64_t seed)
{
    memset(g, 0, sizeof(*g));
    if (cfg) {
        g->cfg = *cfg;
    } else {
        pb_mj_config_default(&g->cfg);
    }
    if (g->cfg.base_score == 0) {
        g->cfg.base_score = 10;
    }
    g->seats = PB_MJ_MAX_PLAYERS;
    g->phase = PB_MJ_PHASE_DINGQUE;
    g->winner = 0xFF;
    for (uint8_t s = 0; s < g->seats; s++) {
        g->dingque[s] = 0xFF;
    }

    mj_shuffle_wall(g, seed);
    /* The dealer is drawn from the same seed. A fixed seat would give the same
     * player the dealer's extra tile, the first discard and the dealer-only
     * scoring edge on every hand. */
    pb_rng_t dealer_rng;
    pb_rng_seed(&dealer_rng, seed ^ 0x9E3779B97F4A7C15ULL);
    g->dealer = (uint8_t)pb_rng_below(&dealer_rng, g->seats);
    g->current = g->dealer;
    /* 13 tiles each, then one extra for the dealer. */
    for (uint8_t s = 0; s < g->seats; s++) {
        for (int i = 0; i < PB_MJ_HAND; i++) {
            uint8_t kind = g->wall[g->wall_pos++];
            pb_tiles_add(&g->hands[s], kind, 1);
            g->hand_count[s]++;
        }
    }
    uint8_t extra = g->wall[g->wall_pos++];
    pb_tiles_add(&g->hands[g->dealer], extra, 1);
    g->hand_count[g->dealer]++;
    g->last_draw = extra;
    g->drew = true;
}

/* --------------------------------------------------------------------------
 * Round flow
 * -------------------------------------------------------------------------- */

/* 查花猪 / 查大叫, applied when the wall runs out. Defined with the scoring
 * helpers further down; mj_end() is the only caller. */
static void mj_settle_draw(pb_mj_t *g);

static void mj_end(pb_mj_t *g)
{
    if (g->finished) {
        return;
    }
    g->phase = PB_MJ_PHASE_OVER;
    g->finished = true;
    g->pending = PB_MJ_PEND_NONE;
}

/* 流局: the wall is empty and nobody can draw any more. 欢乐麻将 settles
 * 查花猪 / 查大叫 on exactly this ending; a round that stops because three
 * seats already hu'd (血战到底) is not a draw and keeps the old settlement. */
static void mj_end_draw(pb_mj_t *g)
{
    if (g->finished) {
        return;
    }
    if (g->cfg.joy_rules) {
        mj_settle_draw(g);
    }
    mj_end(g);
}

/* Move to the next seat that still plays. */
static bool mj_next_live(const pb_mj_t *g, uint8_t from, uint8_t *out)
{
    for (uint8_t i = 1; i <= g->seats; i++) {
        uint8_t s = (uint8_t)((from + i) % g->seats);
        if (mj_live(g, s)) {
            *out = s;
            return true;
        }
    }
    return false;
}

static void mj_draw(pb_mj_t *g, uint8_t seat)
{
    if (g->wall_pos >= PB_MJ_WALL) {
        mj_end_draw(g);
        return;
    }
    uint8_t kind = g->wall[g->wall_pos++];
    pb_tiles_add(&g->hands[seat], kind, 1);
    g->hand_count[seat]++;
    g->current = seat;
    g->last_draw = kind;
    g->drew = true;
    g->gang_draw = false;
    g->must_discard = false;
}

static void mj_draw_replacement(pb_mj_t *g, uint8_t seat)
{
    mj_draw(g, seat);
    /* A flat draw clears the flags, so the replacement tile marks 杠上花. */
    g->gang_draw = true;
}

/* Give the turn back to `from`'s next live seat and draw for it. */
static void mj_pass_turn(pb_mj_t *g, uint8_t from)
{
    uint8_t next;
    if (!mj_next_live(g, from, &next)) {
        mj_end(g);
        return;
    }
    g->pending = PB_MJ_PEND_NONE;
    g->pending_mask = 0;
    g->must_discard = false;
    g->drew = false;
    mj_draw(g, next);
}

/* --------------------------------------------------------------------------
 * Scoring
 * -------------------------------------------------------------------------- */

static void mj_add_win(pb_mj_t *g, uint8_t seat, uint8_t kind, uint8_t from, bool zimo)
{
    pb_mj_hu_type_t type = PB_MJ_HU_PING;
    uint8_t fan = 1;
    if (!mj_evaluate(g, seat, zimo ? 0xFF : kind, &type, &fan)) {
        return;
    }
    if (zimo) {
        fan = (uint8_t)(fan + 1);
    }
    /* 杠上花 only pays on a self draw; a claimed tile can never be one. */
    if (zimo && g->gang_draw) {
        fan = (uint8_t)(fan + 1);
    }
    if (g->win_count < g->seats) {
        pb_mj_win_t *w = &g->wins[g->win_count++];
        w->seat = seat;
        w->kind = kind;
        w->from = from;
        w->type = type;
        w->fan = fan;
        w->zimo = zimo;
    }
    g->hu[seat] = true;
    g->hu_count++;
    if (g->winner == 0xFF) {
        g->winner = seat;
    }

    const int32_t unit = (int32_t)g->cfg.base_score * (int32_t)fan;
    if (zimo) {
        /* 血战到底: a seat that already hu'd stops drawing and discarding but
         * stays at the table, so it still pays the self draw. Filtering on
         * mj_live() here made the winner collect from fewer seats than the
         * table holds and left the totals short. */
        int32_t total = 0;
        for (uint8_t s = 0; s < g->seats; s++) {
            if (s == seat) {
                continue;
            }
            g->score_delta[s] -= unit;
            total += unit;
        }
        g->score_delta[seat] += total;
    } else {
        g->score_delta[seat] += unit;
        if (from < g->seats && from != seat) {
            g->score_delta[from] -= unit;
        }
    }
}

/* Ends the round when one seat is left (血战到底). */
static void mj_check_last(pb_mj_t *g)
{
    if (mj_live_count(g) <= 1) {
        mj_end(g);
    }
}

/* 听牌: the seat holds 3n+1 tiles and some tile would complete its hand.
 * `best_fan` reports the best fan it could win on (used by 查大叫). */
static bool mj_ting(const pb_mj_t *g, uint8_t seat, uint8_t *best_fan)
{
    if (!g || seat >= g->seats || g->hu[seat]) {
        return false;
    }
    int total = 0;
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        total += g->hands[seat].count[k];
    }
    /* Only a waiting shape (3n+1) can be 听; a 3n+2 hand would already have
     * hu'd, and anything else is a broken count. */
    if (total % 3 != 1) {
        return false;
    }
    bool any = false;
    uint8_t best = 0;
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        uint8_t fan = 0;
        if (mj_evaluate(g, seat, (uint8_t)k, NULL, &fan)) {
            any = true;
            if (fan > best) {
                best = fan;
            }
        }
    }
    if (best_fan) {
        *best_fan = best;
    }
    return any;
}

/* 查花猪 / 查大叫.
 *
 * 花猪: a seat that never got rid of its 定缺 suit at the end of the round.
 * 大叫: a seat that is not 听 (cannot hu any tile) while others are. Both are
 * part of the 欢乐麻将 settlement and only pay out on a drawn round, so this
 * runs from mj_end_draw() with the table still in its final state. Amounts are
 * a documented simplification (see pb/mahjong.h). */
static void mj_settle_draw(pb_mj_t *g)
{
    if (!g || g->seats == 0 || g->seats > PB_MJ_MAX_PLAYERS) {
        return;
    }
    uint8_t best_fan[PB_MJ_MAX_PLAYERS];
    bool ting[PB_MJ_MAX_PLAYERS];
    g->flower_pig_count = 0;
    for (uint8_t s = 0; s < g->seats; s++) {
        best_fan[s] = 0;
        ting[s] = false;
        g->flower_pig[s] = !g->hu[s] && mj_has_que_tile(g, s, 0xFF);
        g->ready[s] = false;
        if (g->flower_pig[s]) {
            g->flower_pig_count++;
            continue;
        }
        if (g->hu[s]) {
            continue;
        }
        ting[s] = mj_ting(g, s, &best_fan[s]);
        g->ready[s] = ting[s];
    }

    const int32_t unit = (int32_t)g->cfg.base_score;
    /* 查花猪: every pig pays every clean seat four fan units. */
    for (uint8_t s = 0; s < g->seats; s++) {
        if (!g->flower_pig[s]) {
            continue;
        }
        for (uint8_t o = 0; o < g->seats; o++) {
            if (o == s || g->flower_pig[o]) {
                continue;
            }
            g->score_delta[s] -= 4 * unit;
            g->score_delta[o] += 4 * unit;
        }
    }
    /* 查大叫: a seat that is neither hu'd, pig nor 听 pays every 听 seat the
     * best fan that seat could have won on. */
    for (uint8_t s = 0; s < g->seats; s++) {
        if (g->hu[s] || g->flower_pig[s] || ting[s]) {
            continue;
        }
        for (uint8_t o = 0; o < g->seats; o++) {
            if (o == s || !ting[o]) {
                continue;
            }
            int32_t pay = (int32_t)best_fan[o] * unit;
            g->score_delta[s] -= pay;
            g->score_delta[o] += pay;
        }
    }
}

/* --------------------------------------------------------------------------
 * Response windows (hu / peng / gang after a discard)
 * -------------------------------------------------------------------------- */

static void mj_open_pending(pb_mj_t *g, uint8_t kind, uint8_t from);

/* Advance to the next candidate inside the current stage. Returns false when
 * the whole window is done and normal play resumes. */
static bool mj_advance_pending(pb_mj_t *g)
{
    while (g->pending_mask) {
        for (uint8_t s = 0; s < g->seats; s++) {
            uint8_t bit = (uint8_t)(1u << s);
            if (g->pending_mask & bit) {
                g->pending_mask = (uint8_t)(g->pending_mask & ~bit);
                bool can = false;
                if (g->pending_stage == 0) {
                    can = pb_mj_can_hu(g, s, g->pending_kind);
                } else {
                    can = (s != g->pending_from) && mj_live(g, s) &&
                          g->hands[s].count[g->pending_kind] >= 2 &&
                          g->dingque[s] != pb_mj_kind_suit(g->pending_kind);
                }
                if (can) {
                    g->pending_seat = s;
                    /* A 抢杠 window only ever asks for hu; keep its type so
                     * mj_hu() knows the kong is still suspended. */
                    if (g->pending != PB_MJ_PEND_QIANGGANG) {
                        g->pending = g->pending_stage == 0 ? PB_MJ_PEND_HU : PB_MJ_PEND_PENG;
                    }
                    return true;
                }
            }
        }
        /* No candidate left in this stage: fall through to the next stage. */
    }
    if (g->pending == PB_MJ_PEND_QIANGGANG) {
        /* Nobody can rob the kong. The caller completes it. */
        g->pending = PB_MJ_PEND_NONE;
        g->pending_seat = 0xFF;
        return false;
    }
    if (g->pending_stage == 0) {
        g->pending_stage = 1;
        g->pending_mask = 0;
        for (uint8_t s = 0; s < g->seats; s++) {
            if (s != g->pending_from && mj_live(g, s) &&
                g->hands[s].count[g->pending_kind] >= 2 &&
                g->dingque[s] != pb_mj_kind_suit(g->pending_kind)) {
                g->pending_mask |= (uint8_t)(1u << s);
            }
        }
        if (g->pending_mask) {
            return mj_advance_pending(g);
        }
    }
    g->pending = PB_MJ_PEND_NONE;
    g->pending_seat = 0xFF;
    return false;
}

static void mj_open_pending(pb_mj_t *g, uint8_t kind, uint8_t from)
{
    g->pending = PB_MJ_PEND_HU;
    g->pending_kind = kind;
    g->pending_from = from;
    g->pending_seat = 0xFF;
    g->pending_stage = 0;
    g->pending_mask = 0;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (s != from && mj_live(g, s)) {
            g->pending_mask |= (uint8_t)(1u << s);
        }
    }
    if (!mj_advance_pending(g)) {
        /* Nobody wanted the tile: the next seat draws. */
        mj_pass_turn(g, from);
    }
}

/* --------------------------------------------------------------------------
 * Actions
 * -------------------------------------------------------------------------- */

static uint8_t mj_tile_kind(const pb_tiles_t *tiles)
{
    if (!tiles || pb_tiles_total(tiles) != 1) {
        return 0xFF;
    }
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        if (tiles->count[k] == 1) {
            return (uint8_t)k;
        }
    }
    return 0xFF;
}

static bool mj_dingque(pb_mj_t *g, uint8_t seat, uint8_t value, const char **reason)
{
    if (g->phase != PB_MJ_PHASE_DINGQUE) {
        if (reason) {
            *reason = "not picking a suit";
        }
        return false;
    }
    if (seat != g->current) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    if (value > 2) {
        if (reason) {
            *reason = "bad suit";
        }
        return false;
    }
    if (g->dingque[seat] != 0xFF) {
        if (reason) {
            *reason = "already picked a suit";
        }
        return false;
    }
    g->dingque[seat] = value;
    /* Ask the next seat clockwise from the one that just picked, so the order
     * follows the (seed drawn) dealer instead of always starting at seat 0. */
    bool done = true;
    for (uint8_t i = 1; i <= g->seats; i++) {
        uint8_t s = (uint8_t)((seat + i) % g->seats);
        if (g->dingque[s] == 0xFF) {
            g->current = s;
            done = false;
            break;
        }
    }
    if (done) {
        g->phase = PB_MJ_PHASE_PLAYING;
        g->current = g->dealer;
        g->drew = true;
        g->must_discard = false;
    }
    return true;
}

static bool mj_discard(pb_mj_t *g, uint8_t seat, const pb_tiles_t *tiles, const char **reason)
{
    if (g->current != seat || !g->drew) {
        if (reason) {
            *reason = "not your turn to discard";
        }
        return false;
    }
    uint8_t kind = mj_tile_kind(tiles);
    if (kind == 0xFF || g->hands[seat].count[kind] == 0) {
        if (reason) {
            *reason = "discard exactly one tile in hand";
        }
        return false;
    }
    /* Dingque is compulsory: while the hand still holds tiles of the missing
     * suit, only those may go out. Without this a seat could keep its missing
     * suit for the whole round and the dingque would mean nothing. */
    uint8_t que = g->dingque[seat];
    if (que <= 2 && pb_mj_kind_suit(kind) != que && mj_has_que_tile(g, seat, 0xFF)) {
        if (reason) {
            *reason = "must discard the missing suit first";
        }
        return false;
    }
    pb_tiles_remove(&g->hands[seat], kind, 1);
    g->hand_count[seat]--;
    g->drew = false;
    g->gang_draw = false;
    g->must_discard = false;
    if (g->discard_count < PB_MJ_MAX_DISCARDS) {
        g->discards[g->discard_count] = kind;
        g->discard_from[g->discard_count] = seat;
        g->discard_count++;
    }
    mj_open_pending(g, kind, seat);
    return true;
}

static bool mj_hu(pb_mj_t *g, uint8_t seat, const char **reason)
{
    if (g->pending != PB_MJ_PEND_NONE) {
        if (g->pending_seat != seat || g->pending_stage != 0) {
            if (reason) {
                *reason = "not being asked";
            }
            return false;
        }
        uint8_t kind = g->pending_kind;
        uint8_t from = g->pending_from;
        if (!pb_mj_can_hu(g, seat, kind)) {
            if (reason) {
                *reason = "hand cannot hu";
            }
            return false;
        }
        mj_add_win(g, seat, kind, from, false);
        if (g->pending == PB_MJ_PEND_QIANGGANG) {
            /* 抢杠胡: the 补杠 never happens. The tile leaves the kong seat's
             * hand (it is the tile the winner just took), the 碰 stays a 碰 and
             * the kong seat pays as the discarder. Play resumes at the kong
             * seat's next live seat, exactly like a discard win. */
            if (from < g->seats) {
                pb_tiles_remove(&g->hands[from], kind, 1);
                if (g->hand_count[from] > 0) {
                    g->hand_count[from]--;
                }
            }
            g->qiang_gang = false;
            g->qg_seat = 0xFF;
            g->qg_kind = 0xFF;
            g->qg_meld = 0;
            g->pending = PB_MJ_PEND_NONE;
            g->pending_mask = 0;
            g->pending_seat = 0xFF;
            mj_check_last(g);
            if (!g->finished) {
                mj_pass_turn(g, from);
            }
            return true;
        }
        mj_check_last(g);
        if (g->finished) {
            return true;
        }
        /* Continue the hu round with the remaining seats. */
        g->pending = PB_MJ_PEND_HU;
        if (mj_advance_pending(g)) {
            return true;
        }
        mj_pass_turn(g, from);
        return true;
    }

    if (g->current != seat || !g->drew || g->must_discard) {
        if (reason) {
            *reason = "cannot hu now";
        }
        return false;
    }
    /* The drawn tile is already part of the hand, so the pattern is checked
     * against the hand as it stands. `last_draw` names it in the win record;
     * after a peng the hand is one short and cannot hu in the first place. */
    uint8_t kind = g->last_draw < PB_MJ_KINDS ? g->last_draw : 0xFF;
    if (!pb_mj_can_hu(g, seat, 0xFF)) {
        if (reason) {
            *reason = "hand cannot hu";
        }
        return false;
    }
    mj_add_win(g, seat, kind, 0xFF, true);
    mj_check_last(g);
    if (!g->finished) {
        mj_pass_turn(g, seat);
    }
    return true;
}

/* Apply a peng or gang to the pending discard. */
static bool mj_claim(pb_mj_t *g, uint8_t seat, bool gang, const char **reason)
{
    if (g->pending_seat != seat || g->pending_stage != 1) {
        if (reason) {
            *reason = "not being asked";
        }
        return false;
    }
    uint8_t kind = g->pending_kind;
    uint8_t from = g->pending_from;
    uint8_t need = gang ? 3 : 2;
    if (g->hands[seat].count[kind] < need || g->meld_count[seat] >= PB_MJ_MAX_MELDS) {
        if (reason) {
            *reason = "not enough tiles";
        }
        return false;
    }
    if (g->dingque[seat] == pb_mj_kind_suit(kind)) {
        if (reason) {
            *reason = "missing suit cannot be claimed";
        }
        return false;
    }
    pb_tiles_remove(&g->hands[seat], kind, need);
    g->hand_count[seat] = (uint8_t)(g->hand_count[seat] - need);
    pb_mj_meld_t *m = &g->melds[seat][g->meld_count[seat]++];
    m->type = gang ? PB_MJ_MELD_GANG : PB_MJ_MELD_PENG;
    m->kind = kind;
    m->from = from;

    g->pending = PB_MJ_PEND_NONE;
    g->pending_mask = 0;
    g->pending_seat = 0xFF;
    g->current = seat;
    g->last_draw = 0xFF; /* the claimed tile is not a draw */
    g->drew = true;
    g->must_discard = true;
    if (gang) {
        mj_draw_replacement(g, seat);
    }
    return true;
}

/* Finish a 补杠 that opened a 抢杠胡 window nobody claimed. The tile was left
 * in the hand and the meld stayed a 碰 while the table was asked. */
static void mj_complete_gang(pb_mj_t *g)
{
    uint8_t seat = g->qg_seat;
    uint8_t kind = g->qg_kind;
    uint8_t meld = g->qg_meld;
    g->qiang_gang = false;
    g->qg_seat = 0xFF;
    g->qg_kind = 0xFF;
    g->qg_meld = 0;
    if (seat >= g->seats || meld >= g->meld_count[seat] ||
        g->melds[seat][meld].type != PB_MJ_MELD_PENG ||
        g->hands[seat].count[kind] < 1) {
        return;
    }
    pb_tiles_remove(&g->hands[seat], kind, 1);
    g->hand_count[seat] = (uint8_t)(g->hand_count[seat] - 1);
    g->melds[seat][meld].type = PB_MJ_MELD_GANG;
    g->drew = false;
    mj_draw_replacement(g, seat);
}

static bool mj_pass_window(pb_mj_t *g, uint8_t seat, const char **reason)
{
    if (g->pending == PB_MJ_PEND_NONE || g->pending_seat != seat) {
        if (reason) {
            *reason = "nothing to pass";
        }
        return false;
    }
    if (g->pending == PB_MJ_PEND_QIANGGANG) {
        /* Declining the rob keeps the kong alive; once the last seat passes the
         * 补杠 actually happens. */
        if (mj_advance_pending(g)) {
            return true;
        }
        mj_complete_gang(g);
        return true;
    }
    uint8_t from = g->pending_from;
    if (mj_advance_pending(g)) {
        return true;
    }
    mj_pass_turn(g, from);
    return true;
}

/* Concealed gang / added gang on the seat's own turn. */
static bool mj_self_gang(pb_mj_t *g, uint8_t seat, uint8_t kind, const char **reason)
{
    if (g->current != seat || !g->drew || g->must_discard) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    if (kind >= PB_MJ_KINDS) {
        if (reason) {
            *reason = "bad tile";
        }
        return false;
    }
    if (g->meld_count[seat] >= PB_MJ_MAX_MELDS) {
        if (reason) {
            *reason = "no room for another meld";
        }
        return false;
    }
    if (g->hands[seat].count[kind] == 4) {
        /* Concealed gang. */
        pb_tiles_remove(&g->hands[seat], kind, 4);
        g->hand_count[seat] = (uint8_t)(g->hand_count[seat] - 4);
        pb_mj_meld_t *m = &g->melds[seat][g->meld_count[seat]++];
        m->type = PB_MJ_MELD_GANG;
        m->kind = kind;
        m->from = 0xFF;
        g->drew = false;
        mj_draw_replacement(g, seat);
        return true;
    }
    /* Added gang: the seat already penged this kind. */
    for (uint8_t i = 0; i < g->meld_count[seat]; i++) {
        if (g->melds[seat][i].kind == kind && g->melds[seat][i].type == PB_MJ_MELD_PENG &&
            g->hands[seat].count[kind] >= 1) {
            /* 欢乐麻将 抢杠胡: before the 补杠 stands, every other live seat gets
             * a chance to hu on that tile. The tile stays in the hand and the
             * meld stays a 碰 until the window closes (mj_complete_gang). */
            if (g->cfg.joy_rules && !g->qiang_gang && mj_live_count(g) > 1) {
                g->qiang_gang = true;
                g->qg_seat = seat;
                g->qg_kind = kind;
                g->qg_meld = i;
                g->pending = PB_MJ_PEND_QIANGGANG;
                g->pending_kind = kind;
                g->pending_from = seat;
                g->pending_seat = 0xFF;
                g->pending_stage = 0;
                g->pending_mask = 0;
                /* The kong is suspended: the seat may not discard while the
                 * table answers, so drop its draw flag. */
                g->drew = false;
                for (uint8_t s = 0; s < g->seats; s++) {
                    if (s != seat && mj_live(g, s)) {
                        g->pending_mask |= (uint8_t)(1u << s);
                    }
                }
                if (mj_advance_pending(g)) {
                    return true;
                }
                /* Nobody can rob it: the kong goes through. */
                mj_complete_gang(g);
                return true;
            }
            pb_tiles_remove(&g->hands[seat], kind, 1);
            g->hand_count[seat] = (uint8_t)(g->hand_count[seat] - 1);
            g->melds[seat][i].type = PB_MJ_MELD_GANG;
            g->drew = false;
            mj_draw_replacement(g, seat);
            return true;
        }
    }
    if (reason) {
        *reason = "cannot gang that tile";
    }
    return false;
}

bool pb_mj_action(pb_mj_t *g, uint8_t seat, const char *type, const pb_tiles_t *tiles,
                  uint8_t value, const char **reason)
{
    if (reason) {
        *reason = NULL;
    }
    if (!g || !type) {
        if (reason) {
            *reason = "bad request";
        }
        return false;
    }
    if (g->phase == PB_MJ_PHASE_OVER) {
        if (reason) {
            *reason = "round over";
        }
        return false;
    }
    if (seat >= g->seats) {
        if (reason) {
            *reason = "bad seat";
        }
        return false;
    }
    if (g->turns++ > PB_MJ_MAX_TURNS) {
        if (reason) {
            *reason = "turn limit";
        }
        return false;
    }

    if (strcmp(type, "dingque") == 0) {
        return mj_dingque(g, seat, value, reason);
    }
    if (g->phase == PB_MJ_PHASE_DINGQUE) {
        if (reason) {
            *reason = "still picking a suit";
        }
        return false;
    }

    if (strcmp(type, "discard") == 0) {
        return mj_discard(g, seat, tiles, reason);
    }
    if (strcmp(type, "hu") == 0) {
        return mj_hu(g, seat, reason);
    }
    if (strcmp(type, "peng") == 0 || strcmp(type, "gang") == 0) {
        bool gang = (strcmp(type, "gang") == 0);
        if (g->pending != PB_MJ_PEND_NONE) {
            if (g->pending_seat != seat) {
                if (reason) {
                    *reason = "not being asked";
                }
                return false;
            }
            return mj_claim(g, seat, gang, reason);
        }
        if (!gang) {
            if (reason) {
                *reason = "nothing to peng";
            }
            return false;
        }
        uint8_t kind = value < PB_MJ_KINDS ? value : mj_tile_kind(tiles);
        return mj_self_gang(g, seat, kind, reason);
    }
    if (strcmp(type, "pass") == 0) {
        return mj_pass_window(g, seat, reason);
    }
    if (reason) {
        *reason = "unsupported action";
    }
    return false;
}

/* --------------------------------------------------------------------------
 * Robot
 * -------------------------------------------------------------------------- */

/* How useless a tile is: tiles of the missing suit go first, then isolated
 * tiles, then the highest rank inside a weak group. */
static int mj_discard_score(const pb_mj_t *g, uint8_t seat, uint8_t kind)
{
    uint8_t que = g->dingque[seat];
    if (que <= 2 && pb_mj_kind_suit(kind) == que) {
        return -1000 + (int)kind;
    }
    const uint8_t *c = g->hands[seat].count;
    int score = -(int)c[kind] * 10;
    int rank = kind % PB_MJ_SUIT_KINDS;
    if (rank > 0) {
        score -= (int)c[kind - 1] * 4;
    }
    if (rank + 1 < PB_MJ_SUIT_KINDS) {
        score -= (int)c[kind + 1] * 4;
    }
    if (rank > 1) {
        score -= (int)c[kind - 2];
    }
    if (rank + 2 < PB_MJ_SUIT_KINDS) {
        score -= (int)c[kind + 2];
    }
    score += (int)kind; /* deterministic tie break, higher tile first */
    return score;
}

static uint8_t mj_pick_discard(const pb_mj_t *g, uint8_t seat)
{
    uint8_t best = 0xFF;
    int best_score = 0;
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        if (g->hands[seat].count[k] == 0) {
            continue;
        }
        int score = mj_discard_score(g, seat, (uint8_t)k);
        if (best == 0xFF || score < best_score) {
            best = (uint8_t)k;
            best_score = score;
        }
    }
    return best;
}

static uint8_t mj_pick_dingque(const pb_mj_t *g, uint8_t seat)
{
    int counts[3] = {0, 0, 0};
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        counts[k / PB_MJ_SUIT_KINDS] += g->hands[seat].count[k];
    }
    int best = 0;
    for (int s = 1; s < 3; s++) {
        if (counts[s] < counts[best]) {
            best = s;
        }
    }
    return (uint8_t)best;
}

bool pb_mj_bot_action(pb_mj_t *g, uint8_t seat, const char **reason)
{
    if (!g || seat >= g->seats || g->phase == PB_MJ_PHASE_OVER) {
        return false;
    }
    if (g->phase == PB_MJ_PHASE_DINGQUE) {
        if (g->current != seat) {
            if (reason) {
                *reason = "not your turn";
            }
            return false;
        }
        return pb_mj_action(g, seat, "dingque", NULL, mj_pick_dingque(g, seat), reason);
    }

    if (g->pending != PB_MJ_PEND_NONE) {
        if (g->pending_seat != seat) {
            if (reason) {
                *reason = "not being asked";
            }
            return false;
        }
        if (g->pending == PB_MJ_PEND_QIANGGANG) {
            /* 抢杠胡: the only answers are hu or pass. Peng / gang would be
             * rejected because the kong itself is what is being questioned. */
            if (pb_mj_can_hu(g, seat, g->pending_kind)) {
                return pb_mj_action(g, seat, "hu", NULL, 0, reason);
            }
            return pb_mj_action(g, seat, "pass", NULL, 0, reason);
        }
        if (pb_mj_can_hu(g, seat, g->pending_kind)) {
            return pb_mj_action(g, seat, "hu", NULL, 0, reason);
        }
        if (g->hands[seat].count[g->pending_kind] >= 3 && g->meld_count[seat] < PB_MJ_MAX_MELDS) {
            return pb_mj_action(g, seat, "gang", NULL, g->pending_kind, reason);
        }
        if (g->hands[seat].count[g->pending_kind] >= 2 && g->meld_count[seat] < PB_MJ_MAX_MELDS) {
            return pb_mj_action(g, seat, "peng", NULL, g->pending_kind, reason);
        }
        return pb_mj_action(g, seat, "pass", NULL, 0, reason);
    }

    if (g->current != seat || !g->drew) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    /* After a peng the hand is one tile short and the seat may only discard:
     * it can neither hu nor gang, so the tile must go straight out. */
    if (g->must_discard) {
        uint8_t kind = mj_pick_discard(g, seat);
        if (kind == 0xFF) {
            if (reason) {
                *reason = "no tile to discard";
            }
            return false;
        }
        pb_tiles_t one;
        pb_tiles_clear(&one);
        pb_tiles_add(&one, kind, 1);
        return pb_mj_action(g, seat, "discard", &one, 0, reason);
    }
    if (pb_mj_can_hu(g, seat, 0xFF)) {
        return pb_mj_action(g, seat, "hu", NULL, 0, reason);
    }
    /* A concealed gang is always taken: it draws a replacement tile. */
    for (int k = 0; k < PB_MJ_KINDS; k++) {
        if (g->hands[seat].count[k] == 4 && g->meld_count[seat] < PB_MJ_MAX_MELDS) {
            return pb_mj_action(g, seat, "gang", NULL, (uint8_t)k, reason);
        }
    }
    uint8_t kind = mj_pick_discard(g, seat);
    if (kind == 0xFF) {
        if (reason) {
            *reason = "no tile to discard";
        }
        return false;
    }
    pb_tiles_t one;
    pb_tiles_clear(&one);
    pb_tiles_add(&one, kind, 1);
    return pb_mj_action(g, seat, "discard", &one, 0, reason);
}

bool pb_mj_is_turn(const pb_mj_t *g, uint8_t seat)
{
    if (!g || g->phase == PB_MJ_PHASE_OVER || seat >= g->seats) {
        return false;
    }
    if (g->pending != PB_MJ_PEND_NONE) {
        return g->pending_seat == seat;
    }
    return g->current == seat;
}
