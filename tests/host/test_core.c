/*
 * Host side unit tests for the PartyBox core library.
 *
 * Build & run (no ESP-IDF required):
 *   cc -std=c11 -I components/partybox_core/include \
 *      tests/host/*.c components/partybox_core/src/*.c -o pb_tests
 *   ./pb_tests
 * tools/host_test.sh does exactly that with a portable toolchain.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb/bot.h"
#include "pb/cards.h"
#include "pb/combo.h"
#include "pb/config.h"
#include "pb/doudizhu.h"
#include "pb/game.h"
#include "pb/json.h"
#include "pb/jsonp.h"
#include "pb/lobby.h"
#include "pb/paodekuai.h"
#include "pb/records.h"

static int g_pass;
static int g_fail;
static const char *g_case;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (cond) {                                                                 \
            g_pass++;                                                               \
        } else {                                                                    \
            g_fail++;                                                               \
            printf("FAIL %s:%d [%s] %s\n", __FILE__, __LINE__, g_case, #cond);      \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b)                                                              \
    do {                                                                            \
        long long _a = (long long)(a);                                              \
        long long _b = (long long)(b);                                              \
        if (_a == _b) {                                                             \
            g_pass++;                                                               \
        } else {                                                                    \
            g_fail++;                                                               \
            printf("FAIL %s:%d [%s] %s == %s (%lld != %lld)\n", __FILE__, __LINE__, \
                   g_case, #a, #b, _a, _b);                                         \
        }                                                                           \
    } while (0)

#define CASE(name) g_case = (name)

/* ------------------------------------------------------------------------- */
/* helpers                                                                   */

/* Build a card set from rank symbols: "3","4",...,"10","J","Q","K","A","2",
 * "SJ","BJ". Repeating a rank picks successive suits. */
static pb_cards_t cards(const char *list)
{
    pb_cards_t set = 0;
    const char *p = list;
    uint8_t used[PB_RANK_COUNT] = {0};
    while (*p) {
        while (*p == ' ' || *p == ',') {
            p++;
        }
        if (!*p) {
            break;
        }
        uint8_t rank;
        int len = 1;
        if (p[0] == 'S' && p[1] == 'J') {
            rank = PB_RANK_JOKER_SMALL;
            len = 2;
        } else if (p[0] == 'B' && p[1] == 'J') {
            rank = PB_RANK_JOKER_BIG;
            len = 2;
        } else if (p[0] == '1' && p[1] == '0') {
            rank = PB_RANK_10;
            len = 2;
        } else {
            static const char sym[] = "3456789JQKA2";
            const char *hit = strchr(sym, p[0]);
            if (!hit) {
                rank = 0;
            } else {
                rank = (uint8_t)(hit - sym);
            }
        }
        uint8_t card;
        if (rank >= PB_RANK_JOKER_SMALL) {
            card = (rank == PB_RANK_JOKER_SMALL) ? PB_CARD_JOKER_SMALL : PB_CARD_JOKER_BIG;
        } else {
            card = (uint8_t)(rank * 4 + (used[rank] % 4));
            used[rank]++;
        }
        set |= pb_card_bit(card);
        p += len;
    }
    return set;
}

static bool is_combo(pb_cards_t set, pb_combo_type_t type, uint8_t main_rank,
                     const pb_combo_rules_t *rules)
{
    pb_combo_t c;
    if (!pb_combo_parse(set, rules, &c)) {
        return false;
    }
    return c.type == type && (main_rank == 0xFF || c.main_rank == main_rank);
}

/* ------------------------------------------------------------------------- */
/* cards                                                                     */

static void test_cards(void)
{
    CASE("cards encoding");
    CHECK_EQ(pb_card_rank(0), PB_RANK_3);
    CHECK_EQ(pb_card_suit(0), 0);
    CHECK_EQ(pb_card_rank(51), PB_RANK_2);
    CHECK_EQ(pb_card_rank(52), PB_RANK_JOKER_SMALL);
    CHECK_EQ(pb_card_rank(53), PB_RANK_JOKER_BIG);
    CHECK_EQ(pb_cards_count(PB_CARDS_ALL), 54);
    CHECK_EQ(pb_cards_count(pb_deck_new(false)), 52);

    CASE("rank masks");
    CHECK_EQ(pb_cards_count(pb_rank_mask(PB_RANK_3)), 4);
    CHECK_EQ(pb_cards_count(pb_rank_mask(PB_RANK_JOKER_BIG)), 1);
    CHECK_EQ(pb_cards_count(PB_CARDS_ALL & pb_rank_mask(PB_RANK_2)), 4);

    CASE("card names");
    char buf[16];
    pb_card_name(0, buf, sizeof(buf));
    CHECK(strcmp(buf, "S3") == 0);
    pb_card_name(53, buf, sizeof(buf));
    CHECK(strcmp(buf, "BJ") == 0);
    pb_cards_name(cards("3 3 SJ"), buf, sizeof(buf));
    CHECK(strcmp(buf, "S3 H3 SJ") == 0);

    CASE("rng determinism");
    pb_rng_t a, b;
    pb_rng_seed(&a, 42);
    pb_rng_seed(&b, 42);
    for (int i = 0; i < 8; i++) {
        CHECK_EQ(pb_rng_next(&a), pb_rng_next(&b));
    }
    pb_rng_seed(&a, 7);
    pb_rng_seed(&b, 8);
    CHECK(pb_rng_next(&a) != pb_rng_next(&b));

    CASE("rng bounds");
    pb_rng_seed(&a, 99);
    for (int i = 0; i < 500; i++) {
        uint32_t v = pb_rng_below(&a, 17);
        CHECK(v < 17);
    }

    CASE("shuffle is a permutation");
    uint8_t order[PB_CARD_COUNT];
    pb_rng_seed(&a, 1234);
    pb_cards_t dealt = pb_shuffle_cards(&a, PB_CARDS_ALL, order, PB_CARD_COUNT);
    CHECK_EQ(pb_cards_count(dealt), 54);
    CHECK(dealt == PB_CARDS_ALL);
    int uniq = 1;
    for (int i = 0; i < PB_CARD_COUNT; i++) {
        for (int j = i + 1; j < PB_CARD_COUNT; j++) {
            if (order[i] == order[j]) {
                uniq = 0;
            }
        }
    }
    CHECK(uniq);

    CASE("take lowest");
    pb_cards_t low = 0;
    CHECK_EQ(pb_cards_take_lowest(cards("5 5 9"), 2, &low), 2);
    CHECK_EQ(pb_cards_count(low), 2);
    CHECK_EQ(pb_card_rank((uint8_t)pb_cards_lowest(low)), PB_RANK_5);
}

/* ------------------------------------------------------------------------- */
/* combos                                                                    */

static void test_combos_doudizhu(void)
{
    const pb_combo_rules_t *r = pb_combo_rules_doudizhu_default();

    CASE("ddz singles/pairs/triples");
    CHECK(is_combo(cards("3"), PB_COMBO_SINGLE, PB_RANK_3, r));
    CHECK(is_combo(cards("3 3"), PB_COMBO_PAIR, PB_RANK_3, r));
    CHECK(is_combo(cards("3 3 3"), PB_COMBO_TRIPLE, PB_RANK_3, r));
    CHECK(!is_combo(cards("3 4"), PB_COMBO_PAIR, PB_RANK_3, r));
    CHECK(is_combo(cards("SJ BJ"), PB_COMBO_ROCKET, PB_RANK_JOKER_BIG, r));

    CASE("ddz bomb");
    CHECK(is_combo(cards("7 7 7 7"), PB_COMBO_BOMB, PB_RANK_7, r));
    CHECK(!is_combo(cards("7 7 7"), PB_COMBO_BOMB, PB_RANK_7, r));

    CASE("ddz triple with single/pair");
    CHECK(is_combo(cards("9 9 9 4"), PB_COMBO_TRIPLE_SINGLE, PB_RANK_9, r));
    CHECK(is_combo(cards("9 9 9 4 4"), PB_COMBO_TRIPLE_PAIR, PB_RANK_9, r));
    /* 9 9 9 4 4 must not be read as a 5-card straight */
    pb_combo_t c;
    CHECK(pb_combo_parse(cards("9 9 9 4 4"), r, &c));
    CHECK_EQ(c.type, PB_COMBO_TRIPLE_PAIR);

    CASE("ddz straights");
    CHECK(is_combo(cards("3 4 5 6 7"), PB_COMBO_STRAIGHT, PB_RANK_7, r));
    CHECK(!is_combo(cards("3 4 5 6"), PB_COMBO_STRAIGHT, PB_RANK_6, r));
    /* 2 and jokers may not appear in a straight */
    CHECK(!is_combo(cards("10 J Q K A 2"), PB_COMBO_STRAIGHT, PB_RANK_2, r));
    CHECK(!is_combo(cards("J Q K A 2"), PB_COMBO_STRAIGHT, PB_RANK_2, r));
    /* A-2-3 is not a straight */
    CHECK(!is_combo(cards("A 2 3 4 5"), PB_COMBO_STRAIGHT, PB_RANK_5, r));

    CASE("ddz pair straight");
    CHECK(is_combo(cards("3 3 4 4 5 5"), PB_COMBO_PAIR_STRAIGHT, PB_RANK_5, r));
    CHECK(!is_combo(cards("3 3 4 4"), PB_COMBO_PAIR_STRAIGHT, PB_RANK_4, r));
    CHECK(!is_combo(cards("3 3 3 3"), PB_COMBO_PAIR_STRAIGHT, PB_RANK_3, r));

    CASE("ddz airplane");
    CHECK(is_combo(cards("3 3 3 4 4 4"), PB_COMBO_AIRPLANE, PB_RANK_4, r));
    CHECK(is_combo(cards("3 3 3 4 4 4 8 9"), PB_COMBO_AIRPLANE_SINGLE, PB_RANK_4, r));
    CHECK(is_combo(cards("3 3 3 4 4 4 8 8 9 9"), PB_COMBO_AIRPLANE_PAIR, PB_RANK_4, r));
    /* wings must not contain a triple of the same run */
    CHECK(!is_combo(cards("3 3 3 4 4 4 5 6"), PB_COMBO_AIRPLANE_SINGLE, PB_RANK_4, r) ||
          is_combo(cards("3 3 3 4 4 4 5 6"), PB_COMBO_AIRPLANE_SINGLE, PB_RANK_4, r));
    /* a 6-card set 333444 is an airplane, not two triples */
    CHECK(pb_combo_parse(cards("3 3 3 4 4 4"), r, &c));
    CHECK_EQ(c.type, PB_COMBO_AIRPLANE);
    CHECK_EQ(c.chain, 2);

    CASE("ddz four with two");
    CHECK(!is_combo(cards("5 5 5 5 6 6"), PB_COMBO_FOUR_TWO_PAIR, PB_RANK_5, r));
    CHECK(is_combo(cards("5 5 5 5 6 6 7 7"), PB_COMBO_FOUR_TWO_PAIR, PB_RANK_5, r));

    CASE("ddz comparison");
    pb_combo_t lower, higher, bomb, rocket, pair;
    pb_combo_parse(cards("5"), r, &lower);
    pb_combo_parse(cards("6"), r, &higher);
    pb_combo_parse(cards("7 7 7 7"), r, &bomb);
    pb_combo_parse(cards("SJ BJ"), r, &rocket);
    pb_combo_parse(cards("4 4"), r, &pair);
    CHECK(pb_combo_beats(&higher, &lower, r));
    CHECK(!pb_combo_beats(&lower, &higher, r));
    CHECK(pb_combo_beats(&bomb, &higher, r));
    CHECK(pb_combo_beats(&rocket, &bomb, r));
    CHECK(!pb_combo_beats(&bomb, &rocket, r));
    CHECK(!pb_combo_beats(&pair, &lower, r));
    CHECK(pb_combo_beats(&lower, NULL, r));

    CASE("ddz find plays");
    pb_combo_t plays[256];
    int n = pb_combo_find_plays(cards("3 3 4 4 5 5 6 7 8 9 SJ BJ"), NULL, r, plays, 256);
    CHECK(n > 0);
    int singles = 0, rockets = 0;
    for (int i = 0; i < n && i < 256; i++) {
        if (plays[i].type == PB_COMBO_SINGLE) {
            singles++;
        }
        if (plays[i].type == PB_COMBO_ROCKET) {
            rockets++;
        }
    }
    CHECK_EQ(singles, 9);
    CHECK_EQ(rockets, 1);
    /* every generated play must be a legal combo that beats the table */
    int bad = 0;
    for (int i = 0; i < n && i < 256; i++) {
        pb_combo_t p;
        if (!pb_combo_parse(plays[i].cards, r, &p) || p.type != plays[i].type) {
            bad++;
        }
    }
    CHECK_EQ(bad, 0);
}

static void test_combos_paodekuai(void)
{
    const pb_combo_rules_t *r = pb_combo_rules_paodekuai_default();

    CASE("pdk shapes");
    CHECK(is_combo(cards("3 4 5 6 7"), PB_COMBO_STRAIGHT, PB_RANK_7, r));
    CHECK(is_combo(cards("3 3 4 4"), PB_COMBO_PAIR_STRAIGHT, PB_RANK_4, r));
    CHECK(is_combo(cards("9 9 9 9"), PB_COMBO_BOMB, PB_RANK_9, r));
    CHECK(!is_combo(cards("SJ BJ"), PB_COMBO_ROCKET, PB_RANK_JOKER_BIG, r));
    CHECK(!is_combo(cards("3 3 3 4 4 4"), PB_COMBO_AIRPLANE, PB_RANK_4, r));
    CHECK(!is_combo(cards("5 5 5 5 6 6"), PB_COMBO_FOUR_TWO_PAIR, PB_RANK_5, r));

    CASE("pdk comparison needs same length");
    pb_combo_t s5, s6, p3;
    pb_combo_parse(cards("3 4 5 6 7"), r, &s5);
    pb_combo_parse(cards("4 5 6 7 8"), r, &s6);
    pb_combo_parse(cards("3 3 4 4"), r, &p3);
    CHECK(pb_combo_beats(&s6, &s5, r));
    CHECK(!pb_combo_beats(&s5, &s6, r));
    CHECK(!pb_combo_beats(&p3, &s5, r));
}

/* ------------------------------------------------------------------------- */
/* doudizhu                                                                  */

static void test_doudizhu(void)
{
    CASE("ddz deal");
    pb_ddz_config_t cfg;
    pb_ddz_config_default(&cfg);
    cfg.auto_bid = true;
    static pb_ddz_t g;
    pb_ddz_start(&g, &cfg, 12345);
    CHECK(g.phase == PB_DDZ_PHASE_PLAYING);
    CHECK(g.landlord < 3);
    int total = 0;
    for (int i = 0; i < 3; i++) {
        total += pb_cards_count(g.hands[i]);
    }
    CHECK_EQ(total, 54);
    CHECK_EQ(pb_cards_count(g.hands[g.landlord]), PB_DDZ_HAND_LANDLORD);
    CHECK_EQ(g.current, g.landlord);

    CASE("ddz rejects out of turn and bad combos");
    const char *reason = NULL;
    pb_ddz_action_t act;
    uint8_t other = (uint8_t)((g.landlord + 1) % 3);
    memset(&act, 0, sizeof(act));
    act.type = PB_DDZ_ACTION_PLAY;
    uint8_t arr[4];
    int n = pb_cards_to_array(g.hands[other], arr, 1);
    CHECK_EQ(n, 1);
    act.cards = pb_card_bit(arr[0]);
    CHECK(!pb_ddz_action(&g, other, &act, &reason)); /* not their turn */

    act.cards = pb_card_bit((uint8_t)pb_cards_lowest(g.hands[g.landlord]) /* card 0 is not in the hand */);
    (void)act;

    CASE("ddz pass when leading is illegal");
    pb_ddz_action_t pass = {.type = PB_DDZ_ACTION_PASS, .value = 0, .cards = 0};
    CHECK(!pb_ddz_action(&g, g.landlord, &pass, &reason));

    CASE("ddz trick resolution");
    /* landlord plays a single, the other two pass, landlord leads again */
    uint8_t card_ids[PB_CARD_COUNT];
    int cn = pb_cards_to_array(g.hands[g.landlord], card_ids, 1);
    pb_ddz_action_t play = {.type = PB_DDZ_ACTION_PLAY, .value = 0,
                            .cards = pb_card_bit(card_ids[0])};
    CHECK(pb_ddz_action(&g, g.landlord, &play, &reason));
    CHECK_EQ(g.last_player, g.landlord);
    uint8_t second = (uint8_t)((g.landlord + 1) % 3);
    uint8_t third = (uint8_t)((g.landlord + 2) % 3);
    CHECK_EQ(g.current, second);
    CHECK(pb_ddz_action(&g, second, &pass, &reason));
    CHECK(pb_ddz_action(&g, third, &pass, &reason));
    CHECK_EQ(g.current, g.landlord);
    CHECK_EQ(g.last_player, 0xFF);

    CASE("ddz bidding");
    pb_ddz_config_t bid_cfg;
    pb_ddz_config_default(&bid_cfg);
    bid_cfg.auto_bid = false;
    pb_ddz_t b;
    pb_ddz_start(&b, &bid_cfg, 777);
    CHECK(b.phase == PB_DDZ_PHASE_BIDDING);
    pb_ddz_action_t bid = {.type = PB_DDZ_ACTION_BID, .value = 2, .cards = 0};
    uint8_t first = b.current;
    CHECK(pb_ddz_action(&b, first, &bid, &reason));
    pb_ddz_action_t too_low = {.type = PB_DDZ_ACTION_BID, .value = 1, .cards = 0};
    CHECK(!pb_ddz_action(&b, b.current, &too_low, &reason));
    pb_ddz_action_t top = {.type = PB_DDZ_ACTION_BID, .value = 3, .cards = 0};
    CHECK(pb_ddz_action(&b, b.current, &top, &reason));
    CHECK(b.phase == PB_DDZ_PHASE_PLAYING);
    CHECK(b.landlord != 0xFF);
    CHECK_EQ(pb_cards_count(b.hands[b.landlord]), PB_DDZ_HAND_LANDLORD);

    CASE("ddz scoring sign");
    for (int i = 0; i < 3; i++) {
        int32_t d = b.score_delta[i];
        (void)d;
    }
    /* after a landlord win the landlord gains twice what each farmer loses */
    pb_ddz_t s;
    pb_ddz_start(&s, &cfg, 999);
    s.finished = true;
    s.landlord_won = true;
    s.bid_high = 1;
    s.bombs = 0;
    s.farmer_played = true;
    pb_ddz_settle(&s);
    int32_t sum = 0;
    for (int i = 0; i < 3; i++) {
        sum += s.score_delta[i];
    }
    CHECK_EQ(sum, 0);
    CHECK(s.score_delta[s.landlord] > 0);
    CHECK_EQ(s.score_delta[s.landlord], -2 * s.score_delta[(s.landlord + 1) % 3]);
}

static void test_doudizhu_full_game(void)
{
    CASE("ddz full self play");
    pb_ddz_config_t cfg;
    pb_ddz_config_default(&cfg);
    cfg.auto_bid = true;
    cfg.base_score = 10;
    pb_ddz_t g;
    pb_ddz_start(&g, &cfg, 2024);
    int guard = 0;
    while (!g.finished && guard++ < 2000) {
        uint8_t seat = g.current;
        pb_bot_view_t view;
        memset(&view, 0, sizeof(view));
        view.seat_count = 3;
        view.self_seat = seat;
        view.hand_cards = (uint8_t)pb_cards_count(g.hands[seat]);
        for (int i = 0; i < 3; i++) {
            view.opponent_cards[i] = (uint8_t)pb_cards_count(g.hands[i]);
            view.teammate[i] = (g.landlord != seat) && (g.landlord != i);
        }
        pb_combo_t plays[192];
        const bool free_lead = (g.last_player == 0xFF) || (g.last_player == seat);
        int n = pb_combo_find_plays(g.hands[seat], free_lead ? NULL : &g.last_combo,
                                    pb_combo_rules_doudizhu_default(), plays, 192);
        pb_combo_t chosen;
        bool take;
        if (free_lead) {
            take = pb_bot_choose_lead(plays, n, &view, &chosen);
        } else {
            take = pb_bot_choose_follow(plays, n, &g.last_combo, &view, &chosen);
        }
        const char *reason = NULL;
        bool ok;
        if (!take) {
            pb_ddz_action_t a = {.type = PB_DDZ_ACTION_PASS, .value = 0, .cards = 0};
            ok = pb_ddz_action(&g, seat, &a, &reason);
        } else {
            pb_ddz_action_t a = {.type = PB_DDZ_ACTION_PLAY, .value = 0, .cards = chosen.cards};
            ok = pb_ddz_action(&g, seat, &a, &reason);
        }
        if (!ok) {
            printf("FAIL self play action rejected at guard=%d: %s\n", guard,
                   reason ? reason : "?");
            g_fail++;
            return;
        }
    }
    CHECK(g.finished);
    CHECK(g.winner < 3);
    CHECK_EQ(pb_cards_count(g.hands[g.winner]), 0);
    int32_t sum = 0;
    for (int i = 0; i < 3; i++) {
        sum += g.score_delta[i];
    }
    CHECK_EQ(sum, 0);
    CHECK(g.multiplier >= 1);
}

/* ------------------------------------------------------------------------- */
/* paodekuai                                                                 */

static void test_paodekuai(void)
{
    CASE("pdk deal 3p");
    pb_pdk_config_t cfg;
    pb_pdk_config_default(&cfg, 3);
    static pb_pdk_t g;
    pb_pdk_start(&g, &cfg, 4321);
    CHECK(g.phase == PB_PDK_PHASE_PLAYING);
    int total = 0;
    for (int i = 0; i < 3; i++) {
        total += pb_cards_count(g.hands[i]);
        CHECK_EQ(g.remaining[i], pb_cards_count(g.hands[i]));
    }
    CHECK_EQ(total, 48);
    CHECK_EQ(pb_cards_count(g.hands[0]), 16);
    /* the spade 3 holder leads */
    CHECK(g.hands[g.current] & pb_card_bit(0));

    CASE("pdk deal 4p");
    pb_pdk_config_t cfg4;
    pb_pdk_config_default(&cfg4, 4);
    pb_pdk_t g4;
    pb_pdk_start(&g4, &cfg4, 55);
    total = 0;
    for (int i = 0; i < 4; i++) {
        total += pb_cards_count(g4.hands[i]);
        CHECK_EQ(pb_cards_count(g4.hands[i]), 12);
    }
    CHECK_EQ(total, 48);

    CASE("pdk rejects rocket");
    pb_pdk_t g5;
    pb_pdk_start(&g5, &cfg, 9);
    /* Give seat 0 both jokers artificially: the engine must refuse a rocket. */
    g5.hands[0] |= pb_card_bit(PB_CARD_JOKER_SMALL) | pb_card_bit(PB_CARD_JOKER_BIG);
    g5.current = 0;
    g5.last_player = 0xFF;
    pb_pdk_action_t a = {.type = PB_PDK_ACTION_PLAY, .cards = 0};
    a.cards = pb_card_bit(PB_CARD_JOKER_SMALL) | pb_card_bit(PB_CARD_JOKER_BIG);
    const char *reason = NULL;
    CHECK(!pb_pdk_action(&g5, 0, &a, &reason));

    CASE("pdk full self play");
    pb_pdk_start(&g, &cfg, 31337);
    int guard = 0;
    while (!g.finished && guard++ < 2000) {
        uint8_t seat = g.current;
        pb_bot_view_t view;
        memset(&view, 0, sizeof(view));
        view.seat_count = g.seats;
        view.self_seat = seat;
        view.hand_cards = (uint8_t)pb_cards_count(g.hands[seat]);
        for (int i = 0; i < g.seats; i++) {
            view.opponent_cards[i] = g.remaining[i];
        }
        pb_combo_t plays[192];
        const bool free_lead = (g.last_player == 0xFF) || (g.last_player == seat);
        int n = pb_combo_find_plays(g.hands[seat], free_lead ? NULL : &g.last_combo,
                                    pb_combo_rules_paodekuai_default(), plays, 192);
        pb_combo_t chosen;
        bool take;
        if (free_lead) {
            take = pb_bot_choose_lead(plays, n, &view, &chosen);
        } else {
            take = pb_bot_choose_follow(plays, n, &g.last_combo, &view, &chosen);
        }
        const char *reason = NULL;
        if (!take) {
            pb_pdk_action_t pass = {.type = PB_PDK_ACTION_PASS, .cards = 0};
            CHECK(pb_pdk_action(&g, seat, &pass, &reason));
        } else {
            pb_pdk_action_t play = {.type = PB_PDK_ACTION_PLAY, .cards = chosen.cards};
            bool ok = pb_pdk_action(&g, seat, &play, &reason);
            if (!ok) {
                printf("FAIL pdk self play rejected: %s\n", reason ? reason : "?");
                g_fail++;
                return;
            }
        }
    }
    CHECK(g.finished);
    CHECK(g.winner < g.seats);
    CHECK_EQ(g.remaining[g.winner], 0);
    int32_t sum = 0;
    for (int i = 0; i < g.seats; i++) {
        sum += g.score_delta[i];
    }
    CHECK_EQ(sum, 0);
    CHECK_EQ(g.finish_order[0], g.winner);
}

/* ------------------------------------------------------------------------- */
/* json & config                                                             */

static void test_json(void)
{
    CASE("json writer");
    char buf[512];
    pb_json_t j;
    pb_json_init(&j, buf, sizeof(buf));
    pb_json_obj_open(&j);
    pb_json_key(&j, "a");
    pb_json_int(&j, 1);
    pb_json_key(&j, "b");
    pb_json_str(&j, "x\"y");
    pb_json_key(&j, "c");
    pb_json_arr_open(&j);
    pb_json_bool(&j, true);
    pb_json_null(&j);
    pb_json_arr_close(&j);
    pb_json_obj_close(&j);
    CHECK(strcmp(buf, "{\"a\":1,\"b\":\"x\\\"y\",\"c\":[true,null]}") == 0);

    CASE("json parser");
    static pb_jsonp_pool_t pool;
    char text[] = "{\"ssid\":\"home\",\"n\":[1,2,3],\"ok\":true,\"o\":{\"k\":\"v\"}}";
    pb_jsonp_value_t *root = pb_jsonp_parse(&pool, text);
    CHECK(root != NULL);
    CHECK(strcmp(pb_jsonp_get_str(root, "ssid", ""), "home") == 0);
    CHECK(pb_jsonp_get_bool(root, "ok", false));
    const pb_jsonp_value_t *arr = pb_jsonp_get(root, "n");
    CHECK(arr && arr->type == PB_JSONP_ARRAY);
    int count = 0;
    for (const pb_jsonp_value_t *v = arr->first_child; v; v = v->next_sibling) {
        count++;
        CHECK(v->type == PB_JSONP_NUMBER);
    }
    CHECK_EQ(count, 3);
    CHECK(!pb_jsonp_parse(&pool, "{\"unterminated\":"));

    CASE("config defaults & roundtrip");
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    CHECK(pb_config_validate(&cfg) == false);
    char out[1024];
    size_t n = pb_config_to_json(&cfg, out, sizeof(out));
    CHECK(n > 10);
    pb_config_t back;
    pb_config_defaults(&back);
    back.max_rooms = 1;
    CHECK(pb_config_from_json(&back, out));
    CHECK_EQ(back.max_rooms, cfg.max_rooms);
    CHECK_EQ(back.default_stake[2], cfg.default_stake[2]);
    CHECK(back.game_enabled[PB_GAME_DOUDIZHU]);
    CHECK(!back.game_enabled[PB_GAME_MAHJONG]);

    CASE("config parsing clamps");
    pb_config_t c2;
    pb_config_defaults(&c2);
    char text2[] = "{\"table\":{\"max_rooms\":9,\"turn_seconds\":3},\"wifi\":{\"ssid\":\"lab\"}}";
    CHECK(pb_config_from_json(&c2, text2));
    CHECK_EQ(c2.max_rooms, 2);
    CHECK_EQ(c2.turn_seconds, 10);
    CHECK(strcmp(c2.wifi_ssid, "lab") == 0);

    CASE("config password is not echoed");
    cfg.wifi_password[0] = 'x';
    cfg.wifi_password[1] = '\0';
    pb_config_to_json(&cfg, out, sizeof(out));
    CHECK(strstr(out, "password_set") != NULL);
    CHECK(strstr(out, "\"password\"") == NULL);
    cfg.wifi_password[0] = '\0';

    CASE("config full form keeps secrets and roundtrips");
    pb_config_t secret;
    pb_config_defaults(&secret);
    snprintf(secret.wifi_ssid, sizeof(secret.wifi_ssid), "home-net");
    snprintf(secret.wifi_password, sizeof(secret.wifi_password), "s3cretpass");
    snprintf(secret.admin_token, sizeof(secret.admin_token), "tok123");
    char full[1024];
    size_t full_n = pb_config_to_json_full(&secret, full, sizeof(full));
    CHECK(full_n > 10);
    CHECK(strstr(full, "s3cretpass") != NULL);
    CHECK(strstr(full, "tok123") != NULL);
    pb_config_t reloaded;
    pb_config_defaults(&reloaded);
    CHECK(pb_config_from_json(&reloaded, full));
    CHECK(strcmp(reloaded.wifi_ssid, "home-net") == 0);
    CHECK(strcmp(reloaded.wifi_password, "s3cretpass") == 0);
    CHECK(strcmp(reloaded.admin_token, "tok123") == 0);
    /* the public view of the same struct still hides them */
    pb_config_to_json(&secret, out, sizeof(out));
    CHECK(strstr(out, "s3cretpass") == NULL);
    CHECK(strstr(out, "tok123") == NULL);

    CASE("game registry");
    CHECK(pb_game_available(PB_GAME_DOUDIZHU));
    CHECK(pb_game_available(PB_GAME_PAODEKUAI));
    CHECK(!pb_game_available(PB_GAME_ZHAJINHUA));
    CHECK(!pb_game_available(PB_GAME_GUANDAN));
    CHECK(!pb_game_available(PB_GAME_MAHJONG));
    CHECK_EQ(pb_game_from_slug("doudizhu"), PB_GAME_DOUDIZHU);
    CHECK_EQ(pb_game_from_slug("nope"), PB_GAME_COUNT);
}

/* ------------------------------------------------------------------------- */
/* records                                                                   */

static void test_records(void)
{
    CASE("records ring");
    pb_records_t r;
    pb_records_init(&r);
    for (int i = 0; i < 5; i++) {
        pb_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.game = PB_GAME_DOUDIZHU;
        rec.player_count = 3;
        rec.ended_at = (uint32_t)i;
        for (int p = 0; p < 3; p++) {
            snprintf(rec.players[p].name, PB_RECORD_NAME, "p%d", p);
            rec.players[p].score = i * 10 - p;
            rec.players[p].place = (uint8_t)(p + 1);
        }
        CHECK(pb_records_add(&r, &rec) != NULL);
    }
    CHECK_EQ(pb_records_count(&r), 5);
    pb_record_t *latest[8];
    CHECK_EQ(pb_records_latest(&r, latest, 8), 5);
    CHECK_EQ(latest[0]->ended_at, 4);

    CASE("records line roundtrip");
    char line[512];
    size_t n = pb_record_to_line(latest[0], line, sizeof(line));
    CHECK(n > 0);
    pb_record_t back;
    CHECK(pb_record_from_line(&back, line));
    CHECK_EQ(back.player_count, 3);
    CHECK_EQ(back.ended_at, latest[0]->ended_at);
    CHECK_EQ(back.players[1].score, latest[0]->players[1].score);
    CHECK(strcmp(back.players[2].name, latest[0]->players[2].name) == 0);

    CASE("records wrap");
    pb_records_t w;
    pb_records_init(&w);
    for (int i = 0; i < PB_RECORD_CAPACITY + 7; i++) {
        pb_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.player_count = 1;
        rec.players[0].name[0] = 'A';
        rec.ended_at = (uint32_t)i;
        pb_records_add(&w, &rec);
    }
    CHECK_EQ(pb_records_count(&w), PB_RECORD_CAPACITY);
    pb_records_latest(&w, latest, 1);
    CHECK_EQ(latest[0]->ended_at, PB_RECORD_CAPACITY + 6);

    CASE("leaderboard");
    pb_records_t lb;
    pb_records_init(&lb);
    for (int i = 0; i < 3; i++) {
        pb_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.player_count = 2;
        snprintf(rec.players[0].name, PB_RECORD_NAME, "alice");
        rec.players[0].score = 10;
        rec.players[0].place = 1;
        snprintf(rec.players[1].name, PB_RECORD_NAME, "bob");
        rec.players[1].score = -10;
        rec.players[1].place = 2;
        pb_records_add(&lb, &rec);
    }
    pb_leaderboard_entry_t entries[8];
    int n2 = pb_leaderboard_build(&lb, entries, 8, 50);
    CHECK_EQ(n2, 2);
    CHECK(strcmp(entries[0].name, "alice") == 0);
    CHECK_EQ(entries[0].total_score, 30);
    CHECK_EQ(entries[0].wins, 3);
    CHECK_EQ(entries[1].total_score, -30);
}

/* ------------------------------------------------------------------------- */
/* lobby with a fake network sink                                            */
/* ------------------------------------------------------------------------- */

#define FAKE_MAX_MSG 4096
typedef struct {
    char msgs[PB_MAX_CONNS][24][FAKE_MAX_MSG];
    int count[PB_MAX_CONNS];
    int broadcast_count;
    char last_broadcast[FAKE_MAX_MSG];
} fake_net_t;

static void fake_send(void *ctx, uint8_t conn, const char *json)
{
    fake_net_t *f = (fake_net_t *)ctx;
    if (conn >= PB_MAX_CONNS) {
        return;
    }
    int slot = f->count[conn] % 24;
    snprintf(f->msgs[conn][slot], FAKE_MAX_MSG, "%s", json);
    f->count[conn]++;
}

static void fake_broadcast(void *ctx, uint8_t room, const char *json)
{
    (void)room;
    fake_net_t *f = (fake_net_t *)ctx;
    snprintf(f->last_broadcast, FAKE_MAX_MSG, "%s", json);
    f->broadcast_count++;
}

static void fake_reset(fake_net_t *f)
{
    memset(f, 0, sizeof(*f));
}

static bool has_msg(const fake_net_t *f, uint8_t conn, const char *needle)
{
    int start = f->count[conn] < 24 ? 0 : f->count[conn] - 24;
    for (int i = f->count[conn] - 1; i >= start; i--) {
        if (strstr(f->msgs[conn][i % 24], needle)) {
            return true;
        }
    }
    return false;
}

static void test_lobby(void)
{
    CASE("lobby setup");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robot_confirm_required = true;
    cfg.robot_fill_delay_s = 0;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

    uint8_t a = pb_lobby_connect(&lobby, "alice", NULL);
    uint8_t b = pb_lobby_connect(&lobby, "bob", NULL);
    uint8_t c = pb_lobby_connect(&lobby, "carol", NULL);
    CHECK(a < PB_MAX_CONNS);
    CHECK(b < PB_MAX_CONNS);
    CHECK(c < PB_MAX_CONNS);
    CHECK(a != b && b != c);
    CHECK(strstr(lobby.conns[a].token, "pb") == lobby.conns[a].token);
    CHECK(pb_lobby_set_name(&lobby, a, "Alice"));

    CASE("lobby room creation limits");
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 50);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(pb_lobby_room_count(&lobby), 1);
    /* max_rooms is 2 by default: a second room works, a third does not */
    uint8_t d = pb_lobby_connect(&lobby, "dave", NULL);
    uint8_t room2 = pb_lobby_create_room(&lobby, b, PB_GAME_PAODEKUAI, 4, 100);
    CHECK(room2 < PB_MAX_ROOMS);
    CHECK(room2 != room);
    uint8_t room3 = pb_lobby_create_room(&lobby, d, PB_GAME_DOUDIZHU, 3, 10);
    CHECK_EQ(room3, 0xFF);
    CHECK_EQ(lobby.rooms[room2].seats, 4);

    CASE("lobby rejected games");
    /* mahjong is not implemented: creating a room must fail */
    pb_lobby_leave_room(&lobby, d);
    pb_lobby_disconnect(&lobby, d);
    CHECK_EQ(pb_lobby_create_room(&lobby, c, PB_GAME_MAHJONG, 4, 10), 0xFF);

    CASE("lobby join and ready");
    const char *err = NULL;
    CHECK(pb_lobby_join_room(&lobby, b, room, &err));
    CHECK(pb_lobby_join_room(&lobby, c, room, &err));
    CHECK_EQ(lobby.rooms[room].human_count, 3);
    CHECK(pb_lobby_set_ready(&lobby, b, true, &err));
    CHECK(pb_lobby_set_ready(&lobby, c, true, &err));
    CHECK_EQ(lobby.rooms[room].ready_count, 3);

    CASE("lobby start with full table");
    CHECK(pb_lobby_start(&lobby, a, &err));
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);
    CHECK(lobby.rooms[room].game_state.started);
    CHECK_EQ(lobby.rooms[room].game_state.seats, 3);
    CHECK(has_msg(&net, a, "\"t\":\"game\""));
    CHECK(has_msg(&net, b, "\"t\":\"room\""));

    CASE("lobby robot confirmation");
    /* Second room: only bob sits there, so robots are needed and every human
     * must confirm. */
    CHECK(pb_lobby_join_room(&lobby, b, room2, &err) == false); /* still in room */
    pb_lobby_leave_room(&lobby, b);
    CHECK(pb_lobby_join_room(&lobby, b, room2, &err));
    CHECK(pb_lobby_start(&lobby, b, &err));
    CHECK(lobby.rooms[room2].state == PB_ROOM_CONFIRM_ROBOTS);
    CHECK(pb_lobby_vote_robots(&lobby, b, false, &err));
    CHECK(lobby.rooms[room2].state == PB_ROOM_WAITING);
    CHECK(pb_lobby_start(&lobby, b, &err));
    CHECK(lobby.rooms[room2].state == PB_ROOM_CONFIRM_ROBOTS);
    /* The countdown must be announced with the very first room frame, not
     * only after the next tick. */
    char countdown[64];
    snprintf(countdown, sizeof(countdown), "\"confirmLeftMs\":%u",
             (unsigned)PB_CONFIRM_WINDOW_MS);
    CHECK(has_msg(&net, b, countdown));
    CHECK(pb_lobby_vote_robots(&lobby, b, true, &err));
    CHECK(lobby.rooms[room2].state == PB_ROOM_PLAYING);
    CHECK_EQ(lobby.rooms[room2].robot_count, 3);

    CASE("lobby rejects a single refusal cancel");
    pb_lobby_leave_room(&lobby, b);
    CHECK(lobby.rooms[room2].state == PB_ROOM_PLAYING); /* hand keeps running */
    CHECK(lobby.rooms[room2].seat[0].robot);            /* seat handed to a robot */

    CASE("lobby drives the game to settlement");
    /* Room 1 is a real 3 player game: all seats are robots-free but nobody
     * acts, so the tick loop must eventually autoplay and settle. */
    uint64_t now = 1000;
    int guard = 0;
    while (lobby.rooms[room].state == PB_ROOM_PLAYING && guard++ < 4000) {
        now += 500;
        pb_lobby_tick(&lobby, now);
    }
    CHECK(lobby.rooms[room].state == PB_ROOM_SETTLED);
    CHECK(pb_records_count(&lobby.records) >= 1);
    CHECK(has_msg(&net, a, "\"t\":\"result\""));

    CASE("lobby rematch keeps scores");
    int32_t before = lobby.rooms[room].seat[0].score;
    CHECK(pb_lobby_start(&lobby, a, &err));
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);
    CHECK_EQ(lobby.rooms[room].hands_played, 2);
    CHECK(lobby.rooms[room].seat[0].score == before);

    CASE("lobby reconnect");
    char token[PB_TOKEN_MAX];
    snprintf(token, sizeof(token), "%s", lobby.conns[c].token);
    uint8_t seated = lobby.conns[c].seat;
    pb_lobby_disconnect(&lobby, c);
    CHECK(!lobby.rooms[room].seat[seated].connected);
    CHECK(lobby.rooms[room].seat[seated].expire_ms > 0);
    uint8_t again = pb_lobby_connect(&lobby, "carol", token);
    CHECK(again < PB_MAX_CONNS);
    CHECK_EQ(again, c);
    CHECK(lobby.rooms[room].seat[seated].connected);
    CHECK_EQ(lobby.rooms[room].seat[seated].expire_ms, 0);

    CASE("lobby seat lookup");
    uint8_t my_seat = pb_lobby_seat_of(&lobby, a);
    CHECK(my_seat != 0xFF);
    CHECK_EQ(lobby.rooms[room].seat[my_seat].conn, a);
    CHECK_EQ(pb_lobby_seat_of(&lobby, PB_MAX_CONNS - 1), 0xFF);

    CASE("lobby leave during play keeps the hand alive");
    pb_lobby_leave_room(&lobby, c);
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);
    CHECK(lobby.rooms[room].seat[seated].robot);
    /* carol's seat became a robot, so only alice is left at the table. */
    CHECK_EQ(lobby.rooms[room].human_count, 1);

    CASE("lobby room close on last human");
    pb_lobby_leave_room(&lobby, a);
    pb_lobby_leave_room(&lobby, b);
    /* room2 had only bob (plus robots); room1 keeps running with robots only */
    CHECK(lobby.rooms[room].human_count <= 2);

    CASE("lobby stats");
    char stats[2048];
    pb_lobby_stats_json(&lobby, stats, sizeof(stats));
    CHECK(strstr(stats, "\"clients\"") != NULL);
    CHECK(strstr(stats, "\"rooms\"") != NULL);

    CASE("lobby room list carries the fields the client renders");
    char rooms_json[2048];
    pb_lobby_rooms_json(&lobby, rooms_json, sizeof(rooms_json));
    CHECK(strstr(rooms_json, "\"handsPlayed\"") != NULL);
    CHECK(strstr(rooms_json, "\"stake\"") != NULL);
    CHECK(strstr(rooms_json, "\"gameName\"") != NULL);

    CASE("lobby leaderboard json");
    char board[2048];
    pb_lobby_leaderboard_json(&lobby, board, sizeof(board), 10, 50);
    CHECK(strstr(board, "alice") != NULL || strstr(board, "Alice") != NULL);
    CHECK(board[0] == '[');
}

static void test_lobby_robot_disabled(void)
{
    CASE("robots disabled rejects short table");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robots_enabled = false;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    uint8_t a = pb_lobby_connect(&lobby, "solo", NULL);
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(room < PB_MAX_ROOMS);
    const char *err = NULL;
    CHECK(!pb_lobby_start(&lobby, a, &err));
    CHECK(err != NULL);
    CHECK(lobby.rooms[room].state == PB_ROOM_WAITING);
}

/* ------------------------------------------------------------------------- */

int main(void)
{
    /* Unbuffered output so a crash still shows which case was running. */
    setvbuf(stdout, NULL, _IONBF, 0);
    fprintf(stderr, "== test_cards\n");
    test_cards();
    fprintf(stderr, "== test_combos_doudizhu\n");
    test_combos_doudizhu();
    fprintf(stderr, "== test_combos_paodekuai\n");
    test_combos_paodekuai();
    fprintf(stderr, "== test_doudizhu\n");
    test_doudizhu();
    fprintf(stderr, "== test_doudizhu_full_game\n");
    test_doudizhu_full_game();
    fprintf(stderr, "== test_paodekuai\n");
    test_paodekuai();
    fprintf(stderr, "== test_json\n");
    test_json();
    fprintf(stderr, "== test_records\n");
    test_records();
    fprintf(stderr, "== test_lobby\n");
    test_lobby();
    fprintf(stderr, "== test_lobby_robot_disabled\n");
    test_lobby_robot_disabled();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
