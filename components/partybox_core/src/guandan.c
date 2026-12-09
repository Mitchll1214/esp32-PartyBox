#include "pb/guandan.h"

#include <string.h>

#define GD_RANKS 13
#define GD_TEAM_OF(seat) ((uint8_t)((seat) & 1u))

void pb_gd_config_default(pb_gd_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->base_score = 10;
    cfg->level_no = 0;
    cfg->turn_seconds = 30;
}

uint8_t pb_gd_level_rank(uint8_t level_no)
{
    if (level_no > 12) {
        level_no = 12;
    }
    /* level 0 -> 2 (rank 12), 1 -> 3 (rank 0), ... 12 -> A (rank 11). */
    return (uint8_t)((12u + level_no) % GD_RANKS);
}

const char *pb_gd_combo_name(pb_gd_combo_type_t type)
{
    switch (type) {
    case PB_GD_SINGLE:
        return "single";
    case PB_GD_PAIR:
        return "pair";
    case PB_GD_TRIPLE:
        return "triple";
    case PB_GD_TRIPLE_PAIR:
        return "triple_pair";
    case PB_GD_STRAIGHT:
        return "straight";
    case PB_GD_PAIR_STRAIGHT:
        return "pair_straight";
    case PB_GD_STEEL_PLATE:
        return "steel_plate";
    case PB_GD_BOMB:
        return "bomb";
    case PB_GD_STRAIGHT_FLUSH:
        return "straight_flush";
    case PB_GD_JOKER_BOMB:
        return "joker_bomb";
    default:
        return "none";
    }
}

uint8_t pb_gd_cards_left(const pb_gd_t *g, uint8_t seat)
{
    if (!g || seat >= g->seats) {
        return 0;
    }
    return g->hand_count[seat];
}

/* --------------------------------------------------------------------------
 * Rank helpers
 * -------------------------------------------------------------------------- */

static uint8_t tile_rank(uint8_t kind)
{
    if (kind >= PB_CARD_JOKER_SMALL) {
        return (kind == PB_CARD_JOKER_SMALL) ? PB_RANK_JOKER_SMALL : PB_RANK_JOKER_BIG;
    }
    return (uint8_t)(kind >> 2);
}

static uint8_t tile_suit(uint8_t kind)
{
    if (kind >= PB_CARD_JOKER_SMALL) {
        return 4; /* jokers have no suit */
    }
    return (uint8_t)(kind & 0x3u);
}

/* Level aware strength: the level card sits just above A, jokers on top. */
static uint8_t power_of(uint8_t rank, uint8_t level_rank)
{
    if (rank == PB_RANK_JOKER_BIG) {
        return 15;
    }
    if (rank == PB_RANK_JOKER_SMALL) {
        return 14;
    }
    if (rank == level_rank) {
        return 13;
    }
    return rank; /* 0..12 = 3..2 */
}

static void rank_counts(const pb_tiles_t *t, uint8_t counts[GD_RANKS], uint8_t jokers[2])
{
    memset(counts, 0, GD_RANKS);
    jokers[0] = 0;
    jokers[1] = 0;
    for (int kind = 0; kind < PB_TILES_KINDS; kind++) {
        uint8_t c = t->count[kind];
        if (c == 0) {
            continue;
        }
        uint8_t r = tile_rank((uint8_t)kind);
        if (r == PB_RANK_JOKER_SMALL) {
            jokers[0] = (uint8_t)(jokers[0] + c);
        } else if (r == PB_RANK_JOKER_BIG) {
            jokers[1] = (uint8_t)(jokers[1] + c);
        } else {
            counts[r] = (uint8_t)(counts[r] + c);
        }
    }
}

/* --------------------------------------------------------------------------
 * Combo recognition
 * -------------------------------------------------------------------------- */

static void combo_set(pb_gd_combo_t *out, pb_gd_combo_type_t type, uint8_t main, uint8_t chain,
                      const pb_tiles_t *tiles)
{
    memset(out, 0, sizeof(*out));
    out->type = type;
    out->main = main;
    out->chain = chain;
    out->count = (uint8_t)pb_tiles_total(tiles);
    out->tiles = *tiles;
}

/* True when `tiles` is a five card straight over the natural ranks. A-2-3-4-5
 * is the lowest straight; aside from that 2 never joins a chain. The level
 * card keeps its natural position inside a chain, so `main` is a plain rank
 * id (0..12) rather than a level aware power. */
static bool as_straight(const pb_tiles_t *tiles, bool allow_flush, pb_gd_combo_t *out)
{
    uint8_t counts[GD_RANKS];
    uint8_t jokers[2];
    rank_counts(tiles, counts, jokers);
    if (jokers[0] || jokers[1] || pb_tiles_total(tiles) != 5) {
        return false;
    }
    int used[5];
    int n = 0;
    for (int r = 0; r < GD_RANKS; r++) {
        if (counts[r] == 0) {
            continue;
        }
        if (counts[r] != 1 || n >= 5) {
            return false;
        }
        used[n++] = r;
    }
    if (n != 5) {
        return false;
    }
    uint8_t main;
    if (used[0] == PB_RANK_3 && used[1] == PB_RANK_4 && used[2] == PB_RANK_5 &&
        used[3] == PB_RANK_A && used[4] == PB_RANK_2) {
        /* A-2-3-4-5: the five is the chain top. */
        main = PB_RANK_5;
    } else {
        for (int i = 1; i < 5; i++) {
            if (used[i] != used[i - 1] + 1) {
                return false;
            }
        }
        if (used[4] >= PB_RANK_2) {
            return false;
        }
        main = (uint8_t)used[4];
    }
    bool flush = true;
    uint8_t suit = 0xFF;
    for (int kind = 0; kind < PB_TILES_KINDS; kind++) {
        if (tiles->count[kind] == 0) {
            continue;
        }
        uint8_t s = tile_suit((uint8_t)kind);
        if (suit == 0xFF) {
            suit = s;
        } else if (suit != s) {
            flush = false;
        }
    }
    if (flush && allow_flush) {
        combo_set(out, PB_GD_STRAIGHT_FLUSH, main, 5, tiles);
        return true;
    }
    combo_set(out, PB_GD_STRAIGHT, main, 5, tiles);
    return true;
}

/* Consecutive groups of `copies` cards each: two copies make a pair straight
 * (exactly three groups), three copies a steel plate (exactly two groups). */
static bool as_repeated_run(const pb_tiles_t *tiles, uint8_t copies, uint8_t chain_len,
                            pb_gd_combo_t *out)
{
    uint8_t counts[GD_RANKS];
    uint8_t jokers[2];
    rank_counts(tiles, counts, jokers);
    if (jokers[0] || jokers[1]) {
        return false;
    }
    int n = 0;
    int low = -1, high = -1;
    for (int r = 0; r < GD_RANKS; r++) {
        if (counts[r] == 0) {
            continue;
        }
        if (counts[r] != copies || r == PB_RANK_2) {
            return false;
        }
        if (low < 0) {
            low = r;
        }
        high = r;
        n++;
    }
    if (n != chain_len || high - low + 1 != n) {
        return false;
    }
    combo_set(out, copies == 2 ? PB_GD_PAIR_STRAIGHT : PB_GD_STEEL_PLATE, (uint8_t)high,
              (uint8_t)n, tiles);
    return true;
}

bool pb_gd_parse(const pb_tiles_t *tiles, uint8_t level_rank, pb_gd_combo_t *out)
{
    if (!tiles || !out) {
        return false;
    }
    int n = pb_tiles_total(tiles);
    if (n <= 0) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    uint8_t counts[GD_RANKS];
    uint8_t jokers[2];
    rank_counts(tiles, counts, jokers);

    if (jokers[0] == 2 && jokers[1] == 2 && n == 4) {
        combo_set(out, PB_GD_JOKER_BOMB, 15, 0, tiles);
        return true;
    }

    /* Single rank sets: single / pair / triple / bomb. */
    int ranks_used = 0;
    int only_rank = -1;
    for (int r = 0; r < GD_RANKS; r++) {
        if (counts[r]) {
            ranks_used++;
            only_rank = r;
        }
    }
    if (jokers[0] && jokers[1]) {
        ranks_used += 2;
    } else if (jokers[0] || jokers[1]) {
        ranks_used += 1;
    }

    if (ranks_used == 1) {
        uint8_t rank = only_rank;
        uint8_t cnt = (uint8_t)n;
        if (only_rank < 0) {
            /* one joker rank only */
            rank = jokers[0] ? PB_RANK_JOKER_SMALL : PB_RANK_JOKER_BIG;
        }
        if (cnt == 1) {
            combo_set(out, PB_GD_SINGLE, power_of(rank, level_rank), 0, tiles);
            return true;
        }
        if (cnt == 2) {
            /* Two jokers of the same size are a legal pair. */
            combo_set(out, PB_GD_PAIR, power_of(rank, level_rank), 0, tiles);
            return true;
        }
        if (cnt == 3 && rank < PB_RANK_JOKER_SMALL) {
            combo_set(out, PB_GD_TRIPLE, power_of(rank, level_rank), 0, tiles);
            return true;
        }
        if (cnt >= 4 && cnt <= 8 && rank < PB_RANK_JOKER_SMALL) {
            combo_set(out, PB_GD_BOMB, power_of(rank, level_rank), 0, tiles);
            return true;
        }
        return false;
    }

    if (n == 5) {
        int triple_rank = -1, pair_rank = -1;
        bool only_three_two = true;
        for (int r = 0; r < GD_RANKS; r++) {
            if (counts[r] == 3) {
                if (triple_rank >= 0) {
                    only_three_two = false;
                }
                triple_rank = r;
            } else if (counts[r] == 2) {
                if (pair_rank >= 0) {
                    only_three_two = false;
                }
                pair_rank = r;
            } else if (counts[r] != 0) {
                only_three_two = false;
            }
        }
        if (only_three_two && !jokers[0] && !jokers[1] && triple_rank >= 0 && pair_rank >= 0) {
            combo_set(out, PB_GD_TRIPLE_PAIR, power_of((uint8_t)triple_rank, level_rank), 0,
                      tiles);
            return true;
        }
        /* Otherwise fall through: five single ranks may be a straight. */
    }

    if (as_straight(tiles, true, out)) {
        return true;
    }
    if (as_repeated_run(tiles, 2, 3, out)) {
        return true;
    }
    if (as_repeated_run(tiles, 3, 2, out)) {
        return true;
    }
    return false;
}

/* Bomb classes, weakest first. Plain bombs of the same size compare by rank;
 * 6, 7 and 8 card bombs each outrank the class below. */
static int bomb_class(const pb_gd_combo_t *c)
{
    switch (c->type) {
    case PB_GD_BOMB:
        if (c->count <= 4) {
            return 0;
        }
        if (c->count == 5) {
            return 1;
        }
        return (int)c->count - 2; /* 6 -> 4, 7 -> 5, 8 -> 6 */
    case PB_GD_STRAIGHT_FLUSH:
        return 2;
    case PB_GD_JOKER_BOMB:
        return 7;
    default:
        return -1;
    }
}

bool pb_gd_beats(const pb_gd_combo_t *candidate, const pb_gd_combo_t *prev)
{
    if (!candidate || candidate->type == PB_GD_NONE) {
        return false;
    }
    if (!prev || prev->type == PB_GD_NONE) {
        return true;
    }
    int cb = bomb_class(candidate);
    int pb = bomb_class(prev);
    if (cb >= 0 && pb >= 0) {
        if (cb != pb) {
            return cb > pb;
        }
        return candidate->main > prev->main;
    }
    if (cb >= 0) {
        return true;
    }
    if (pb >= 0) {
        return false;
    }
    if (candidate->type != prev->type || candidate->count != prev->count ||
        candidate->chain != prev->chain) {
        return false;
    }
    return candidate->main > prev->main;
}

/* --------------------------------------------------------------------------
 * Round flow
 * -------------------------------------------------------------------------- */

static void gd_deal(pb_gd_t *g, uint64_t seed)
{
    pb_rng_t rng;
    pb_rng_seed(&rng, seed);
    /* Two decks: every poker card id appears twice. Shuffle once over the 54
     * ids, then deal two passes so the copies do not follow each other. */
    uint8_t first[PB_CARD_COUNT];
    uint8_t second[PB_CARD_COUNT];
    pb_shuffle_cards(&rng, pb_deck_new(true), first, PB_CARD_COUNT);
    pb_shuffle_cards(&rng, pb_deck_new(true), second, PB_CARD_COUNT);
    int k = 0;
    for (int i = 0; i < PB_CARD_COUNT; i++) {
        uint8_t seat = (uint8_t)(k++ % g->seats);
        pb_tiles_add(&g->hands[seat], first[i], 1);
    }
    for (int i = 0; i < PB_CARD_COUNT; i++) {
        uint8_t seat = (uint8_t)(k++ % g->seats);
        pb_tiles_add(&g->hands[seat], second[i], 1);
    }
    for (uint8_t s = 0; s < g->seats; s++) {
        g->hand_count[s] = (uint8_t)pb_tiles_total(&g->hands[s]);
    }
}

void pb_gd_start(pb_gd_t *g, const pb_gd_config_t *cfg, uint64_t seed)
{
    memset(g, 0, sizeof(*g));
    if (cfg) {
        g->cfg = *cfg;
    } else {
        pb_gd_config_default(&g->cfg);
    }
    if (g->cfg.base_score == 0) {
        g->cfg.base_score = 10;
    }
    g->seats = PB_GD_MAX_PLAYERS;
    g->level_no = g->cfg.level_no > 12 ? 12 : g->cfg.level_no;
    g->level_rank = pb_gd_level_rank(g->level_no);
    g->last_player = 0xFF;
    g->winner = 0xFF;
    g->winning_team = 0xFF;

    gd_deal(g, seed);
    g->phase = PB_GD_PHASE_PLAYING;
    /* The opening lead is drawn from the same seed. A fixed seat would always
     * hand the first move (and the 接风 advantage) to the same player. */
    pb_rng_t lead_rng;
    pb_rng_seed(&lead_rng, seed ^ 0x9E3779B97F4A7C15ULL);
    g->current = (uint8_t)pb_rng_below(&lead_rng, g->seats);
}

bool pb_gd_is_turn(const pb_gd_t *g, uint8_t seat)
{
    if (!g || g->phase != PB_GD_PHASE_PLAYING || g->finished) {
        return false;
    }
    return seat < g->seats && g->current == seat;
}

/* Is `seat` still holding tiles? */
static bool gd_active(const pb_gd_t *g, uint8_t seat)
{
    return seat < g->seats && g->hand_count[seat] > 0;
}

static uint8_t gd_next_active(const pb_gd_t *g, uint8_t from)
{
    for (uint8_t i = 1; i <= g->seats; i++) {
        uint8_t s = (uint8_t)((from + i) % g->seats);
        if (gd_active(g, s)) {
            return s;
        }
    }
    return 0xFF;
}

/* The round ends when one team has both players out, or when only one seat
 * still holds tiles (the 4th place is decided). The team of the first player
 * out (头游) always wins, so 1+2, 1+3 and 1+4 are the three ways a round can
 * close. */
static void gd_settle(pb_gd_t *g, uint8_t team)
{
    g->finished = true;
    g->phase = PB_GD_PHASE_OVER;
    g->winning_team = team;
    /* 头游所在队获胜, so the winner is always the first player out. */
    g->winner = g->finish_order[0];

    /* Places of the winning pair decide the promotion: 1+2 -> 3, 1+3 -> 2,
     * anything else -> 1. */
    int place_a = -1, place_b = -1;
    for (uint8_t i = 0; i < g->finished_count; i++) {
        if (GD_TEAM_OF(g->finish_order[i]) != team) {
            continue;
        }
        if (place_a < 0) {
            place_a = i + 1;
        } else {
            place_b = i + 1;
        }
    }
    uint8_t promoted = 1;
    if (place_a == 1 && place_b == 2) {
        promoted = 3;
    } else if (place_a == 1 && place_b == 3) {
        promoted = 2;
    }
    g->promoted = promoted;

    uint8_t next_level = (uint8_t)(g->level_no + promoted);
    g->match_over = next_level > 12;
    g->level_no = next_level > 12 ? 12 : next_level;

    int32_t unit = (int32_t)g->cfg.base_score * promoted;
    for (uint8_t s = 0; s < g->seats; s++) {
        g->score_delta[s] = (GD_TEAM_OF(s) == team) ? unit : -unit;
    }
}

/* Decide whether the round is over after a seat ran out of tiles. The team of
 * the first player out (头游) wins; 1+2 and 1+3 close immediately, 1+4 needs
 * the third place to be decided. */
static bool gd_try_settle(pb_gd_t *g)
{
    if (g->finished_count >= 3) {
        gd_settle(g, GD_TEAM_OF(g->finish_order[0]));
        return true;
    }
    if (g->finished_count == 2 &&
        GD_TEAM_OF(g->finish_order[0]) == GD_TEAM_OF(g->finish_order[1])) {
        gd_settle(g, GD_TEAM_OF(g->finish_order[0]));
        return true;
    }
    return false;
}

/* Apply the end of a trick: everybody else passed. When the last player has
 * already emptied their hand the lead passes to their partner ("接风"); when
 * the partner is out too, the next active seat leads. */
static void gd_end_trick(pb_gd_t *g)
{
    uint8_t lead = g->last_player;
    if (lead != 0xFF && !gd_active(g, lead)) {
        uint8_t partner = (uint8_t)((lead + 2u) % g->seats);
        lead = gd_active(g, partner) ? partner : gd_next_active(g, lead);
    }
    if (lead == 0xFF || !gd_active(g, lead)) {
        lead = gd_next_active(g, g->current);
    }
    g->current = lead;
    g->last_player = 0xFF;
    g->passes = 0;
    memset(&g->last_combo, 0, sizeof(g->last_combo));
}

/* Active seats that still owe an answer to the seat on the table. The player
 * who played the current trick does not answer their own play, so the count
 * shrinks as seats finish. */
static uint8_t gd_responders(const pb_gd_t *g)
{
    uint8_t n = 0;
    for (uint8_t s = 0; s < g->seats; s++) {
        if (gd_active(g, s) && s != g->last_player) {
            n++;
        }
    }
    return n;
}

bool pb_gd_action(pb_gd_t *g, uint8_t seat, const char *type, const pb_tiles_t *tiles,
                  const char **reason)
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
    if (g->phase != PB_GD_PHASE_PLAYING || g->finished) {
        if (reason) {
            *reason = "round over";
        }
        return false;
    }
    if (seat >= g->seats || !gd_active(g, seat)) {
        if (reason) {
            *reason = "not in the hand";
        }
        return false;
    }
    if (g->current != seat) {
        if (reason) {
            *reason = "not your turn";
        }
        return false;
    }
    if (g->turns++ > PB_GD_MAX_TURNS) {
        if (reason) {
            *reason = "turn limit";
        }
        return false;
    }

    if (strcmp(type, "pass") == 0) {
        if (g->last_player == 0xFF || g->last_player == seat) {
            if (reason) {
                *reason = "must play when leading";
            }
            return false;
        }
        g->passes++;
        if (g->passes >= gd_responders(g)) {
            gd_end_trick(g);
        } else {
            g->current = gd_next_active(g, seat);
        }
        return true;
    }
    if (strcmp(type, "play") != 0) {
        if (reason) {
            *reason = "unsupported action";
        }
        return false;
    }
    if (!tiles || pb_tiles_empty(tiles) || !pb_tiles_has(&g->hands[seat], tiles)) {
        if (reason) {
            *reason = "tiles not in hand";
        }
        return false;
    }
    pb_gd_combo_t combo;
    if (!pb_gd_parse(tiles, g->level_rank, &combo)) {
        if (reason) {
            *reason = "illegal combo";
        }
        return false;
    }
    const bool free_lead = (g->last_player == 0xFF) || (g->last_player == seat);
    if (!free_lead && !pb_gd_beats(&combo, &g->last_combo)) {
        if (reason) {
            *reason = "does not beat the table";
        }
        return false;
    }

    pb_tiles_t take = *tiles;
    if (!pb_tiles_take(&g->hands[seat], &take)) {
        if (reason) {
            *reason = "tiles not in hand";
        }
        return false;
    }
    g->hand_count[seat] = (uint8_t)pb_tiles_total(&g->hands[seat]);
    g->last_player = seat;
    g->last_combo = combo;
    g->passes = 0;

    if (g->hand_count[seat] == 0) {
        g->finish_order[g->finished_count++] = seat;
        if (gd_try_settle(g)) {
            return true;
        }
    }
    uint8_t next = gd_next_active(g, seat);
    if (next == 0xFF) {
        /* Only one seat has tiles left: third place is decided, the round ends. */
        gd_try_settle(g);
        return true;
    }
    g->current = next;
    return true;
}

/* --------------------------------------------------------------------------
 * Legal plays (used by the hint button and the robot)
 *
 * The enumeration runs through a callback instead of collecting every combo
 * into an array: a Guandan hand can produce a few hundred legal plays and the
 * device stacks are small. The hint button stops after `max` entries, the robot
 * scores each combo on the fly.
 * -------------------------------------------------------------------------- */

typedef bool (*gd_play_cb)(void *ctx, const pb_gd_combo_t *combo);

/* Parse `tiles` and hand it to `cb` when it beats `prev`. The callback returns
 * false to stop the enumeration. */
static bool offer_play(gd_play_cb cb, void *ctx, const pb_tiles_t *tiles, uint8_t level_rank,
                       const pb_gd_combo_t *prev)
{
    pb_gd_combo_t combo;
    if (!pb_gd_parse(tiles, level_rank, &combo)) {
        return true;
    }
    if (prev && !pb_gd_beats(&combo, prev)) {
        return true;
    }
    return cb(ctx, &combo);
}

/* Add the first `want` tiles of `rank` to `out`, keeping the rest untouched. */
static int add_rank_tiles(pb_tiles_t *out, const pb_tiles_t *hand, int rank, int want)
{
    int added = 0;
    for (int kind = 0; kind < PB_TILES_KINDS && added < want; kind++) {
        if (tile_rank((uint8_t)kind) != rank) {
            continue;
        }
        uint8_t avail = hand->count[kind];
        for (uint8_t c = 0; c < avail && added < want; c++) {
            out->count[kind]++;
            added++;
        }
    }
    return added;
}

/* Enumerate every legal play of `seat`. Returns false when the callback asked
 * to stop, true when the enumeration finished. */
static bool gd_enum_plays(const pb_gd_t *g, uint8_t seat, gd_play_cb cb, void *ctx)
{
    if (!g || !cb || seat >= g->seats || g->finished || g->phase != PB_GD_PHASE_PLAYING ||
        !gd_active(g, seat)) {
        return true;
    }
    const pb_tiles_t *hand = &g->hands[seat];
    uint8_t counts[GD_RANKS];
    uint8_t jokers[2];
    rank_counts(hand, counts, jokers);

    const bool free_lead = (g->last_player == 0xFF) || (g->last_player == seat);
    const pb_gd_combo_t *prev = free_lead ? NULL : &g->last_combo;
    pb_tiles_t t;

#define OFFER()                                                                           \
    do {                                                                                  \
        if (!offer_play(cb, ctx, &t, g->level_rank, prev)) {                              \
            return false;                                                                 \
        }                                                                                 \
    } while (0)

    /* Singles, pairs, triples and bombs for each rank. */
    for (int r = 0; r < GD_RANKS; r++) {
        for (int want = 1; want <= counts[r] && want <= 8; want++) {
            pb_tiles_clear(&t);
            if (add_rank_tiles(&t, hand, r, want) != want) {
                continue;
            }
            OFFER();
        }
    }
    /* Jokers: singles, pairs and the four joker bomb. */
    for (int r = PB_RANK_JOKER_SMALL; r <= PB_RANK_JOKER_BIG; r++) {
        for (int want = 1; want <= jokers[r - PB_RANK_JOKER_SMALL] && want <= 2; want++) {
            pb_tiles_clear(&t);
            if (add_rank_tiles(&t, hand, r, want) != want) {
                continue;
            }
            OFFER();
        }
    }
    if (jokers[0] >= 2 && jokers[1] >= 2) {
        pb_tiles_clear(&t);
        add_rank_tiles(&t, hand, PB_RANK_JOKER_SMALL, 2);
        add_rank_tiles(&t, hand, PB_RANK_JOKER_BIG, 2);
        OFFER();
    }

    /* Triple + pair. */
    for (int r = 0; r < GD_RANKS; r++) {
        if (counts[r] < 3) {
            continue;
        }
        for (int p = 0; p < GD_RANKS; p++) {
            if (p == r || counts[p] < 2) {
                continue;
            }
            pb_tiles_clear(&t);
            add_rank_tiles(&t, hand, r, 3);
            add_rank_tiles(&t, hand, p, 2);
            OFFER();
        }
    }

    /* Five card straights; 2 never joins, except for the A-2-3-4-5 wheel. */
    for (int start = 0; start + 5 <= PB_RANK_2; start++) {
        bool ok = true;
        pb_tiles_clear(&t);
        for (int r = start; r < start + 5 && ok; r++) {
            if (counts[r] < 1) {
                ok = false;
            } else {
                add_rank_tiles(&t, hand, r, 1);
            }
        }
        if (ok) {
            OFFER();
        }
    }
    {
        static const int wheel[5] = {PB_RANK_A, PB_RANK_2, PB_RANK_3, PB_RANK_4, PB_RANK_5};
        bool ok = true;
        pb_tiles_clear(&t);
        for (int i = 0; i < 5 && ok; i++) {
            if (counts[wheel[i]] < 1) {
                ok = false;
            } else {
                add_rank_tiles(&t, hand, wheel[i], 1);
            }
        }
        if (ok) {
            OFFER();
        }
    }
    /* Same suit straights, one attempt per suit. */
    for (int suit = 0; suit < PB_SUIT_COUNT; suit++) {
        for (int start = 0; start + 5 <= PB_RANK_2; start++) {
            pb_tiles_clear(&t);
            bool ok = true;
            for (int r = start; r < start + 5 && ok; r++) {
                int kind = r * 4 + suit;
                if (hand->count[kind] < 1) {
                    ok = false;
                } else {
                    t.count[kind]++;
                }
            }
            if (ok) {
                OFFER();
            }
        }
    }

    /* Pair straights: exactly three consecutive pairs. */
    for (int start = 0; start + 3 <= PB_RANK_2; start++) {
        bool ok = true;
        pb_tiles_clear(&t);
        for (int r = start; r < start + 3 && ok; r++) {
            if (counts[r] < 2) {
                ok = false;
            } else {
                add_rank_tiles(&t, hand, r, 2);
            }
        }
        if (ok) {
            OFFER();
        }
    }

    /* Steel plates: exactly two consecutive triples. */
    for (int start = 0; start + 2 <= PB_RANK_2; start++) {
        bool ok = true;
        pb_tiles_clear(&t);
        for (int r = start; r < start + 2 && ok; r++) {
            if (counts[r] < 3) {
                ok = false;
            } else {
                add_rank_tiles(&t, hand, r, 3);
            }
        }
        if (ok) {
            OFFER();
        }
    }
#undef OFFER
    return true;
}

/* Hint collector: stop as soon as the caller's array is full. */
typedef struct {
    pb_gd_combo_t *out;
    int max;
    int n;
} gd_collect_t;

static bool gd_collect_cb(void *ctx, const pb_gd_combo_t *combo)
{
    gd_collect_t *c = (gd_collect_t *)ctx;
    c->out[c->n++] = *combo;
    return c->n < c->max;
}

int pb_gd_legal_plays(const pb_gd_t *g, uint8_t seat, pb_gd_combo_t *out, int out_max)
{
    if (!out || out_max <= 0) {
        return 0;
    }
    gd_collect_t c = {.out = out, .max = out_max, .n = 0};
    gd_enum_plays(g, seat, gd_collect_cb, &c);
    return c.n;
}

/* --------------------------------------------------------------------------
 * Robot
 * -------------------------------------------------------------------------- */

/* Score a candidate. Higher is better. Bombs are held back unless the robot is
 * about to go out or an opponent is close to finishing; long combos are good
 * because they shed tiles. */
typedef struct {
    const pb_gd_t *g;
    uint8_t seat;
    const pb_gd_combo_t *prev;
    int best_score;
    bool have_best;
    pb_gd_combo_t best;
    bool stop;
} gd_bot_ctx_t;

static bool gd_bot_cb(void *ctx, const pb_gd_combo_t *combo)
{
    gd_bot_ctx_t *b = (gd_bot_ctx_t *)ctx;
    const pb_gd_t *g = b->g;
    const uint8_t seat = b->seat;
    const int hand = g->hand_count[seat];
    const int team = (seat & 1) != 0;

    int score;
    if (bomb_class(combo) >= 0) {
        /* A bomb: only spend it when it finishes the hand, when the partner is
         * not the one holding the table, or when an opponent is nearly out. */
        score = -300;
        if (combo->count == hand) {
            score += 1000;
        }
        for (uint8_t s = 0; s < g->seats; s++) {
            if (s == seat || ((s & 1) != 0) == team) {
                continue;
            }
            if (g->hand_count[s] <= 5) {
                score += 320;
            }
        }
        if (score < 0) {
            return true; /* keep the bomb */
        }
    } else {
        score = 100 - (int)combo->main;
        score += combo->count * 6;
        if (combo->count == hand) {
            score += 100000; /* go out */
        }
        /* Do not beat the partner's play while the partner is nearly out. */
        if (g->last_player != 0xFF && g->last_player != seat &&
            ((g->last_player & 1) != 0) == team && g->hand_count[g->last_player] <= 3) {
            score -= 400;
        }
    }
    if (!b->have_best || score > b->best_score) {
        b->best_score = score;
        b->best = *combo;
        b->have_best = true;
    }
    return true;
}

bool pb_gd_bot_choose(const pb_gd_t *g, uint8_t seat, pb_gd_combo_t *out)
{
    if (!g || !out || !pb_gd_is_turn(g, seat)) {
        return false;
    }
    gd_bot_ctx_t b;
    memset(&b, 0, sizeof(b));
    b.g = g;
    b.seat = seat;
    b.prev = (g->last_player == 0xFF) ? NULL : &g->last_combo;
    gd_enum_plays(g, seat, gd_bot_cb, &b);
    if (!b.have_best) {
        return false;
    }
    /* Following a lead: a play the robot only makes to avoid passing is still
     * better than passing when it holds tiles. */
    *out = b.best;
    return true;
}
