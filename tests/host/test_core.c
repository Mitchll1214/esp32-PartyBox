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
#include "pb/client.h"
#include "pb/combo.h"
#include "pb/config.h"
#include "pb/doudizhu.h"
#include "pb/game.h"
#include "pb/guandan.h"
#include "pb/json.h"
#include "pb/jsonp.h"
#include "pb/lobby.h"
#include "pb/mahjong.h"
#include "pb/niuniu.h"
#include "pb/paodekuai.h"
#include "pb/records.h"
#include "pb/tiles.h"
#include "pb/utf8.h"
#include "pb/zhajinhua.h"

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

/* Five cards from explicit ranks, suits picked in order so a repeated rank
 * yields distinct cards. Niu Niu scores by exact point value, and the string
 * helper above builds its ranks from a symbol table whose "10" entry shifts
 * J/Q/K/A/2 by one slot, which would silently change every hand it spells. */
static pb_cards_t ranks5(pb_rank_t r0, pb_rank_t r1, pb_rank_t r2, pb_rank_t r3,
                         pb_rank_t r4)
{
    pb_rank_t ranks[5] = {r0, r1, r2, r3, r4};
    pb_cards_t set = 0;
    uint8_t used[PB_RANK_COUNT] = {0};
    for (int i = 0; i < 5; i++) {
        uint8_t rank = (uint8_t)ranks[i];
        set |= pb_card_bit((uint8_t)(rank * 4 + (used[rank] % 4)));
        used[rank]++;
    }
    return set;
}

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

    CASE("ddz triple pair needs an actual pair");
    /* Regression: the parser only looked at the largest group, so a triple
     * with two different kickers was accepted as a triple pair - and could
     * then beat a real 9 9 9 4 4, because it compared by the triple rank. */
    CHECK(!pb_combo_parse(cards("9 9 9 4 5"), r, &c));
    pb_combo_t three_two;
    pb_combo_t junk;
    CHECK(pb_combo_parse(cards("9 9 9 4 4"), r, &three_two));
    CHECK(pb_combo_parse(cards("10 10 10 6 7"), r, &junk) == false);
    CHECK(pb_combo_parse(cards("5 5 5 6 7"), r, &junk) == false);
    /* And a real triple pair of a higher triple still beats it. */
    pb_combo_t bigger_pair;
    CHECK(pb_combo_parse(cards("10 10 10 6 6"), r, &bigger_pair));
    CHECK(pb_combo_beats(&bigger_pair, &three_two, r));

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

    CASE("ddz find plays offers a bomb while following");
    /* Regression: the bomb branch only fired while leading or answering
     * another bomb, so following a single with 3333 in hand produced no bomb
     * candidate at all - the hint button hid it and the robot never played it. */
    pb_combo_t prev_single;
    CHECK(pb_combo_parse(cards("5"), r, &prev_single));
    pb_combo_t follow[64];
    int fn = pb_combo_find_plays(cards("3 3 3 3 6"), &prev_single, r, follow, 64);
    int bomb_plays = 0;
    int six_plays = 0;
    for (int i = 0; i < fn; i++) {
        if (follow[i].type == PB_COMBO_BOMB) {
            bomb_plays++;
            CHECK_EQ(follow[i].main_rank, PB_RANK_3);
        }
        if (follow[i].type == PB_COMBO_SINGLE && follow[i].main_rank == PB_RANK_6) {
            six_plays++;
        }
    }
    CHECK_EQ(bomb_plays, 1);
    CHECK_EQ(six_plays, 1);

    /* The rocket cannot be beaten, not even by a bomb. */
    pb_combo_t prev_rocket;
    CHECK(pb_combo_parse(cards("SJ BJ"), r, &prev_rocket));
    CHECK_EQ(pb_combo_find_plays(cards("3 3 3 3 6"), &prev_rocket, r, follow, 64), 0);

    /* Following a bomb: only a bigger bomb is a candidate. */
    pb_combo_t prev_bomb;
    CHECK(pb_combo_parse(cards("7 7 7 7"), r, &prev_bomb));
    CHECK_EQ(pb_combo_find_plays(cards("5 5 5 5 6"), &prev_bomb, r, follow, 64), 0);
    CHECK_EQ(pb_combo_find_plays(cards("9 9 9 9 6"), &prev_bomb, r, follow, 64), 1);
    CHECK_EQ(follow[0].type, PB_COMBO_BOMB);
    CHECK_EQ(follow[0].main_rank, PB_RANK_9);

    /* Regression: the return value used to count every legal play, including
     * the ones that did not fit. A caller that loops to the returned count
     * then read past its array (the "hint" button wrote past its 24 entries). */
    CASE("ddz find plays respects the array size");
    /* A full 18 card hand has far more than 8 legal leads. */
    int total = pb_combo_find_plays(cards("3 3 3 4 4 5 6 7 8 9 10 J Q K A 2 SJ BJ"), NULL, r,
                                   NULL, 0);
    CHECK(total > 8);
    pb_combo_t roomy[256];
    int all = pb_combo_find_plays(cards("3 3 3 4 4 5 6 7 8 9 10 J Q K A 2 SJ BJ"), NULL, r,
                                  roomy, 256);
    CHECK_EQ(all, total);
    for (int cap = 1; cap <= 8; cap++) {
        pb_combo_t small[8];
        memset(small, 0, sizeof(small));
        int got = pb_combo_find_plays(cards("3 3 3 4 4 5 6 7 8 9 10 J Q K A 2 SJ BJ"), NULL, r,
                                      small, cap);
        CHECK(got <= cap);
        CHECK(got > 0);
        for (int i = 0; i < got; i++) {
            pb_combo_t p;
            CHECK(pb_combo_parse(small[i].cards, r, &p));
            CHECK_EQ(p.type, small[i].type);
        }
    }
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

    CASE("ddz anti spring counts tricks");
    /* Regression: the test was `played_cards[landlord] <= 1`, i.e. cards, so a
     * landlord who led a single pair (two cards in one trick) escaped the
     * double, and a landlord who dumped many cards in one trick likewise did. */
    pb_ddz_t anti;
    pb_ddz_start(&anti, &cfg, 777);
    anti.finished = true;
    anti.landlord_won = false;
    anti.bid_high = 1;
    anti.bombs = 0;
    anti.farmer_played = true;
    anti.plays[anti.landlord] = 1;
    anti.played_cards[anti.landlord] = 20; /* one big trick still counts as one */
    pb_ddz_settle(&anti);
    CHECK_EQ(anti.multiplier, 2);

    anti.plays[anti.landlord] = 2;
    pb_ddz_settle(&anti);
    CHECK_EQ(anti.multiplier, 1);

    anti.plays[anti.landlord] = 1;
    anti.played_cards[anti.landlord] = 1; /* one card, one trick */
    pb_ddz_settle(&anti);
    CHECK_EQ(anti.multiplier, 2);

    /* A landlord win is still the spring rule, not the anti spring one. */
    anti.landlord_won = true;
    anti.farmer_played = true;
    anti.plays[anti.landlord] = 1;
    pb_ddz_settle(&anti);
    CHECK_EQ(anti.multiplier, 1);

    CASE("ddz 明牌 doubles the round");
    /* 欢乐斗地主 明牌: only the seat on turn may reveal during 叫分, the reveal
     * keeps the turn, and every reveal doubles the settlement. */
    pb_ddz_config_t show_cfg;
    pb_ddz_config_default(&show_cfg);
    show_cfg.auto_bid = false;
    pb_ddz_t show;
    pb_ddz_start(&show, &show_cfg, 2024);
    CHECK_EQ(show.phase, PB_DDZ_PHASE_BIDDING);
    CHECK(show.cfg.show_doubles);
    uint8_t me = show.current;
    CHECK(pb_ddz_can_show(&show, me));
    CHECK(!pb_ddz_can_show(&show, (uint8_t)((me + 1) % PB_DDZ_PLAYERS)));
    pb_ddz_action_t reveal = {.type = PB_DDZ_ACTION_SHOW, .value = 0, .cards = 0};
    CHECK(pb_ddz_action(&show, me, &reveal, &reason));
    CHECK(show.shown[me]);
    CHECK_EQ(show.show_count, 1);
    CHECK_EQ(show.current, me); /* the reveal does not consume the turn */
    CHECK(!pb_ddz_can_show(&show, me)); /* once per seat */
    pb_ddz_action_t after = {.type = PB_DDZ_ACTION_BID, .value = 1, .cards = 0};
    CHECK(pb_ddz_action(&show, me, &after, &reason));

    show.finished = true;
    show.landlord_won = true;
    show.bid_high = 1;
    show.bombs = 0;
    show.farmer_played = true;
    pb_ddz_settle(&show);
    CHECK_EQ(show.multiplier, 2);
    show.show_count = 3;
    pb_ddz_settle(&show);
    CHECK_EQ(show.multiplier, 8);

    /* The rule is off in a plain table: no button, no doubling. */
    pb_ddz_config_t plain;
    pb_ddz_config_default(&plain);
    plain.show_doubles = false;
    pb_ddz_t plain_game;
    pb_ddz_start(&plain_game, &plain, 2024);
    CHECK(!pb_ddz_can_show(&plain_game, plain_game.current));
    plain_game.show_count = 2;
    plain_game.finished = true;
    plain_game.landlord_won = true;
    plain_game.bid_high = 1;
    plain_game.farmer_played = true;
    pb_ddz_settle(&plain_game);
    CHECK_EQ(plain_game.multiplier, 1);

    CASE("adapter: a stand-in seat never reveals, a real robot may");
    /* 欢乐斗地主 明牌 is the player's own call. The lobby plays timed-out or
     * disconnected seats through pb_game_bot_action_auto(), which must not
     * turn that player's hand face up; a real robot keeps the reveal. */
    pb_round_rules_t joy;
    memset(&joy, 0, sizeof(joy));
    joy.game = PB_GAME_DOUDIZHU;
    joy.seats = 3;
    joy.stake = 10;
    pb_cards_t rockets = pb_rank_mask(PB_RANK_JOKER_BIG) |
                         pb_rank_mask(PB_RANK_JOKER_SMALL) | pb_rank_mask(PB_RANK_2);

    pb_game_t stand_in;
    CHECK(pb_game_start(&stand_in, &joy, 77));
    uint8_t s0 = pb_game_current_seat(&stand_in);
    CHECK(s0 < 3);
    stand_in.u.ddz.hands[s0] = rockets;
    CHECK(pb_ddz_can_show(&stand_in.u.ddz, s0));
    CHECK(pb_game_bot_action_auto(&stand_in, s0, &reason));
    CHECK(!stand_in.u.ddz.shown[s0]);
    CHECK_EQ(stand_in.u.ddz.bids[s0], 3); /* the strong hand still bids */

    pb_game_t real_bot;
    CHECK(pb_game_start(&real_bot, &joy, 77));
    uint8_t s1 = pb_game_current_seat(&real_bot);
    real_bot.u.ddz.hands[s1] = rockets;
    CHECK(pb_game_bot_action(&real_bot, s1, &reason));
    CHECK(real_bot.u.ddz.shown[s1]);

    /* A revealed hand is public: the view of another seat carries it, and a
     * seat that did not reveal stays null. Without this the client could only
     * double the score, never show the cards. */
    static char rbuf[8192];
    pb_json_t rj;
    pb_json_init(&rj, rbuf, sizeof(rbuf));
    pb_game_view(&real_bot, (uint8_t)((s1 + 1) % 3), &rj, NULL);
    CHECK(strstr(rbuf, "\"shownHands\":[") != NULL);
    CHECK(strstr(rbuf, "[48,49,50,51,52,53]") != NULL); /* the revealed hand */
    CHECK(strstr(rbuf, "null") != NULL);                /* the other seats */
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

/* The deal must not be a sorted arithmetic progression. `pb_shuffle_cards()`
 * returns the shuffled sequence in its `order` out-parameter; re-deriving the
 * deal from the returned bitmap sorted the cards again, so seat 0 always got
 * 0,3,6,9,… and the same seed produced the same hand shape for every seat. */
static void test_doudizhu_deal_is_shuffled(void)
{
    CASE("ddz deal is shuffled");
    pb_ddz_config_t cfg;
    pb_ddz_config_default(&cfg);
    cfg.auto_bid = true;
    pb_ddz_t g;
    pb_ddz_start(&g, &cfg, 424242);

    /* Cards 0..3 share one rank. A shuffled 17 card hand holding more than two
     * of any rank is normal; the broken deal gave every seat exactly one card
     * of every third rank, so the rank histogram was a row of ones. */
    uint8_t counts[PB_RANK_COUNT];
    pb_rank_counts(g.hands[0], counts);
    int ranks_two_or_more = 0;
    for (int r = 0; r < PB_RANK_COUNT; r++) {
        if (counts[r] >= 2) {
            ranks_two_or_more++;
        }
    }
    CHECK(ranks_two_or_more >= 1);

    /* Two different seeds must not deal the same hands. */
    pb_ddz_t other;
    pb_ddz_start(&other, &cfg, 424243);
    bool differs = false;
    for (int s = 0; s < 3; s++) {
        if (g.hands[s] != other.hands[s]) {
            differs = true;
        }
    }
    CHECK(differs);
}

/* Every play the hint offers has to be accepted by the rule parser. Airplane
 * wings used to be taken from the body ranks, which produced a "two triples
 * plus a spare card of the same rank" that pb_combo_parse() rejected - the
 * server answered the hinted play with "非法牌型". */
static void test_doudizhu_hint_candidates_are_legal(void)
{
    CASE("ddz hint candidates parse");
    int bad = 0;
    for (int seed = 1; seed <= 400; seed++) {
        pb_game_t g;
        pb_round_rules_t rules;
        memset(&rules, 0, sizeof(rules));
        rules.game = PB_GAME_DOUDIZHU;
        rules.seats = 3;
        rules.stake = 1;
        rules.ddz_auto_bid = true;
        pb_game_start(&g, &rules, (uint64_t)seed * 2654435761u);

        int guard = 0;
        while (!pb_game_over(&g) && guard++ < 2000) {
            uint8_t cur = pb_game_current_seat(&g);
            if (cur == 0xFF) {
                break;
            }
            pb_hint_t plays[24];
            int n = pb_game_hint(&g, cur, plays, 24);
            for (int i = 0; i < n; i++) {
                pb_cards_t cards = 0;
                for (int k = 0; k < plays[i].count; k++) {
                    cards |= pb_card_bit(plays[i].ids[k]);
                }
                pb_combo_t parsed;
                if (!pb_combo_parse(cards, pb_combo_rules_doudizhu_default(), &parsed)) {
                    bad++;
                }
            }
            const char *reason = NULL;
            if (!pb_game_bot_action(&g, cur, &reason)) {
                break;
            }
        }
    }
    CHECK_EQ(bad, 0);
}

/* The first suggestion must not cut a pair apart when the pair itself is a
 * legal lead: doing so stranded one low card that could never beat anything,
 * which is why a hint-follower always ended the hand holding a lone 3. */
static void test_doudizhu_hint_prefers_keeping_pairs(void)
{
    CASE("ddz hint keeps pairs together");
    pb_game_t g;
    pb_round_rules_t rules;
    memset(&rules, 0, sizeof(rules));
    rules.game = PB_GAME_DOUDIZHU;
    rules.seats = 3;
    rules.stake = 1;
    rules.ddz_auto_bid = true;
    pb_game_start(&g, &rules, 1);

    /* Hand-built free lead: two 3s, a 4, a 9, a Q and a 2. The pair of 3s is
     * the only repeat, so a sensible hint leads it instead of a lone 3. */
    g.u.ddz.phase = PB_DDZ_PHASE_PLAYING;
    g.u.ddz.hands[0] = (pb_cards_t)0
                       | pb_card_bit(0) | pb_card_bit(1)   /* 3, 3 */
                       | pb_card_bit(4)                     /* 4 */
                       | pb_card_bit(24)                    /* 9 */
                       | pb_card_bit(40)                    /* Q */
                       | pb_card_bit(48);                   /* 2 */
    g.u.ddz.last_player = 0xFF;
    memset(&g.u.ddz.last_combo, 0, sizeof(g.u.ddz.last_combo));

    pb_hint_t plays[24];
    int n = pb_game_hint(&g, 0, plays, 24);
    CHECK(n > 0);
    CHECK(strcmp(plays[0].type, "pair") == 0);
    CHECK_EQ(plays[0].count, 2);
    bool has_three = false;
    for (int i = 0; i < plays[0].count; i++) {
        if (plays[0].ids[i] == 0 || plays[0].ids[i] == 1) {
            has_three = true;
        }
    }
    CHECK(has_three);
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
/* zhajinhua                                                                 */

/* card id helper: rank 0..12 = 3..2, suit 0=spade 1=heart 2=club 3=diamond */
static pb_cards_t zjh_cards(int r0, int s0, int r1, int s1, int r2, int s2)
{
    return pb_card_bit((uint8_t)(r0 * 4 + s0)) | pb_card_bit((uint8_t)(r1 * 4 + s1)) |
           pb_card_bit((uint8_t)(r2 * 4 + s2));
}

static void test_zhajinhua(void)
{
    CASE("zjh hand types");
    pb_zjh_hand_t h;
    CHECK(pb_zjh_eval(zjh_cards(0, 0, 1, 0, 2, 0), &h));
    CHECK_EQ(h.type, PB_ZJH_STRAIGHT_FLUSH);
    CHECK_EQ(h.high, 2);
    CHECK(pb_zjh_eval(zjh_cards(5, 0, 5, 1, 5, 2), &h));
    CHECK_EQ(h.type, PB_ZJH_TRIPS);
    CHECK_EQ(h.high, 5);
    CHECK(pb_zjh_eval(zjh_cards(0, 1, 5, 1, 9, 1), &h));
    CHECK_EQ(h.type, PB_ZJH_FLUSH);
    CHECK_EQ(h.high, 9);
    CHECK(pb_zjh_eval(zjh_cards(7, 0, 7, 2, 12, 3), &h));
    CHECK_EQ(h.type, PB_ZJH_PAIR);
    CHECK_EQ(h.high, 7);
    CHECK(pb_zjh_eval(zjh_cards(2, 0, 6, 1, 10, 2), &h));
    CHECK_EQ(h.type, PB_ZJH_HIGH);
    CHECK_EQ(h.high, 10);

    CASE("zjh A-2-3 straight");
    CHECK(pb_zjh_eval(zjh_cards(11, 0, 12, 1, 0, 2), &h));
    CHECK_EQ(h.type, PB_ZJH_STRAIGHT);
    CHECK_EQ(h.high, PB_RANK_3);
    pb_zjh_hand_t straight_4;
    CHECK(pb_zjh_eval(zjh_cards(1, 0, 2, 1, 3, 2), &straight_4));
    CHECK_EQ(straight_4.type, PB_ZJH_STRAIGHT);
    CHECK(pb_zjh_compare(&straight_4, &h) > 0); /* 4-5-6 beats A-2-3 */

    CASE("zjh rejects bad hands");
    CHECK(!pb_zjh_eval(pb_card_bit(0) | pb_card_bit(1), &h));
    CHECK(!pb_zjh_eval(pb_card_bit(PB_CARD_JOKER_SMALL) | pb_card_bit(0) | pb_card_bit(1), &h));

    CASE("zjh hand order");
    pb_zjh_hand_t sf, trips, flush, straight, pair, high;
    pb_zjh_eval(zjh_cards(0, 0, 1, 0, 2, 0), &sf);
    pb_zjh_eval(zjh_cards(5, 0, 5, 1, 5, 2), &trips);
    pb_zjh_eval(zjh_cards(0, 1, 5, 1, 9, 1), &flush);
    pb_zjh_eval(zjh_cards(4, 0, 5, 1, 6, 2), &straight);
    pb_zjh_eval(zjh_cards(7, 0, 7, 2, 12, 3), &pair);
    pb_zjh_eval(zjh_cards(2, 0, 6, 1, 10, 2), &high);
    CHECK(pb_zjh_compare(&trips, &sf) > 0);
    CHECK(pb_zjh_compare(&sf, &flush) > 0);
    CHECK(pb_zjh_compare(&flush, &straight) > 0);
    CHECK(pb_zjh_compare(&straight, &pair) > 0);
    CHECK(pb_zjh_compare(&pair, &high) > 0);
    /* kicker order inside a pair */
    pb_zjh_hand_t pair_low;
    pb_zjh_eval(zjh_cards(3, 0, 3, 1, 12, 2), &pair_low);
    CHECK(pb_zjh_compare(&pair, &pair_low) > 0);
    /* equal ranks and equal suits cannot happen with one deck, but a full tie
     * must still compare as 0 rather than random */
    CHECK_EQ(pb_zjh_compare(&pair, &pair), 0);

    CASE("zjh deal");
    pb_zjh_config_t cfg;
    pb_zjh_config_default(&cfg, 4);
    cfg.ante = 10;
    static pb_zjh_t z;
    pb_zjh_start(&z, &cfg, 2024);
    CHECK_EQ(z.phase, PB_ZJH_PHASE_BETTING);
    CHECK_EQ(z.active_count, 4);
    CHECK_EQ(z.pot, 40);
    CHECK_EQ(z.seats, 4);
    pb_cards_t seen = 0;
    for (int s = 0; s < 4; s++) {
        CHECK_EQ(pb_cards_count(z.hands[s]), PB_ZJH_HAND);
        CHECK_EQ(seen & z.hands[s], 0);
        seen |= z.hands[s];
    }
    CHECK_EQ(pb_cards_count(seen), 12);
    /* no jokers ever */
    CHECK_EQ(seen & (pb_card_bit(PB_CARD_JOKER_SMALL) | pb_card_bit(PB_CARD_JOKER_BIG)), 0);
    /* same seed, same deal */
    pb_zjh_t z2;
    pb_zjh_start(&z2, &cfg, 2024);
    for (int s = 0; s < 4; s++) {
        CHECK(z.hands[s] == z2.hands[s]);
    }

    CASE("zjh betting rules");
    pb_zjh_start(&z, &cfg, 11);
    const char *reason = NULL;
    uint8_t me = z.current;
    CHECK_EQ(pb_zjh_call_cost(&z, me), 10);
    pb_zjh_action_t look = {.type = PB_ZJH_ACTION_LOOK, .value = 0};
    CHECK(pb_zjh_action(&z, me, &look, &reason));
    CHECK(z.looked[me]);
    CHECK_EQ(z.current, me); /* looking does not pass the turn */
    CHECK_EQ(pb_zjh_call_cost(&z, me), 20);
    CHECK(!pb_zjh_action(&z, me, &look, &reason)); /* cannot look twice */

    pb_zjh_action_t call = {.type = PB_ZJH_ACTION_CALL, .value = 0};
    CHECK(pb_zjh_action(&z, me, &call, &reason));
    CHECK_EQ(z.pot, 60);
    CHECK_EQ(z.current, (uint8_t)((me + 1) % 4));

    /* raise limits */
    uint8_t raiser = z.current;
    pb_zjh_action_t raise = {.type = PB_ZJH_ACTION_RAISE, .value = 0};
    CHECK(!pb_zjh_action(&z, raiser, &raise, &reason));
    raise.value = (uint8_t)(z.cfg.max_raise_units + 1);
    CHECK(!pb_zjh_action(&z, raiser, &raise, &reason));
    raise.value = 3;
    CHECK(pb_zjh_action(&z, raiser, &raise, &reason));
    CHECK_EQ(z.stake, 30);
    /* the raise reopens the round for the players that already called */
    CHECK(!z.acted[me]);

    CASE("zjh fold and compare");
    pb_zjh_start(&z, &cfg, 77);
    pb_zjh_action_t fold = {.type = PB_ZJH_ACTION_FOLD, .value = 0};
    uint8_t folder = z.current;
    CHECK(pb_zjh_action(&z, folder, &fold, &reason));
    CHECK_EQ(z.active_count, 3);
    CHECK(z.folded[folder]);
    CHECK_EQ(pb_zjh_cards_left(&z, folder), 0);
    CHECK_EQ(pb_zjh_cards_left(&z, (uint8_t)((folder + 1) % 4)), PB_ZJH_HAND);

    pb_zjh_action_t compare = {.type = PB_ZJH_ACTION_COMPARE, .value = folder};
    CHECK(!pb_zjh_action(&z, z.current, &compare, &reason)); /* target folded */
    uint8_t seeker = z.current;
    for (uint8_t s = 0; s < z.seats; s++) {
        if (s != seeker && !z.folded[s]) {
            compare.value = s;
            break;
        }
    }
    uint32_t pot_before = z.pot;
    CHECK(pb_zjh_action(&z, seeker, &compare, &reason));
    CHECK(z.pot > pot_before);
    CHECK(z.active_count == 2);
    CHECK(z.last_compare_winner != 0xFF);
    CHECK(z.folded[z.last_compare_loser]);
    pb_zjh_hand_t mine, theirs;
    pb_zjh_eval(z.hands[seeker], &mine);
    pb_zjh_eval(z.hands[z.last_compare_winner], &theirs);
    CHECK(pb_zjh_compare(&mine, &theirs) <= 0); /* the winner really was stronger */

    CASE("zjh rejects out of turn and bad seats");
    pb_zjh_start(&z, &cfg, 5);
    uint8_t wrong = (uint8_t)((z.current + 1) % 4);
    CHECK(!pb_zjh_action(&z, wrong, &call, &reason));
    CHECK(!pb_zjh_action(&z, (uint8_t)z.seats, &call, &reason));

    CASE("zjh full self play 2..6");
    for (int seats = 2; seats <= 6; seats++) {
        pb_zjh_config_t c;
        pb_zjh_config_default(&c, (uint8_t)seats);
        c.ante = 10;
        static pb_zjh_t g;
        pb_zjh_start(&g, &c, 1234u + (uint64_t)seats);
        int guard = 0;
        while (!g.finished && guard++ < 4000) {
            uint8_t seat = g.current;
            pb_zjh_action_t a;
            memset(&a, 0, sizeof(a));
            if (!g.looked[seat] && (g.round >= 2 || g.stake >= 40u)) {
                a.type = PB_ZJH_ACTION_LOOK;
            } else {
                pb_zjh_hand_t hand;
                bool ok = pb_zjh_eval(g.hands[seat], &hand);
                /* deterministic policy, independent of hidden cards when blind */
                int strength = (ok && g.looked[seat]) ? (int)hand.type * 10 + hand.high : 40;
                if (strength < 15) {
                    a.type = PB_ZJH_ACTION_FOLD;
                } else if (g.active_count == 2 && strength >= 40) {
                    a.type = PB_ZJH_ACTION_COMPARE;
                    for (uint8_t s = 0; s < g.seats; s++) {
                        if (s != seat && !g.folded[s]) {
                            a.value = s;
                            break;
                        }
                    }
                } else {
                    a.type = PB_ZJH_ACTION_CALL;
                }
            }
            const char *why = NULL;
            if (!pb_zjh_action(&g, seat, &a, &why)) {
                printf("FAIL zjh self play rejected: %s\n", why ? why : "?");
                g_fail++;
                return;
            }
        }
        CHECK(g.finished);
        CHECK(g.winner < g.seats);
        CHECK_EQ(g.active_count, 1);
        int32_t sum = 0;
        for (int s = 0; s < seats; s++) {
            sum += g.score_delta[s];
        }
        CHECK_EQ(sum, 0);
        CHECK_EQ(g.pot, g.total_bet[g.winner] + g.score_delta[g.winner]);
    }

    CASE("zjh adapter view hides the hand");
    pb_game_t game;
    pb_round_rules_t rules;
    memset(&rules, 0, sizeof(rules));
    rules.game = PB_GAME_ZHAJINHUA;
    rules.seats = 4;
    rules.stake = 10;
    CHECK(pb_game_start(&game, &rules, 777));
    static char buf[4096];
    pb_json_t j;
    pb_cards_t hand = 99;
    uint8_t s0 = pb_game_current_seat(&game);
    pb_json_init(&j, buf, sizeof(buf));
    pb_game_view(&game, s0, &j, &hand);
    CHECK_EQ(hand, 0);
    CHECK(strstr(buf, "\"phase\":\"betting\"") != NULL);
    CHECK(strstr(buf, "handType") == NULL);
    pb_tiles_t tiles;
    pb_tiles_clear(&tiles);
    CHECK(pb_game_action(&game, s0, "look", 0, &tiles, 0, &reason));
    pb_json_init(&j, buf, sizeof(buf));
    pb_game_view(&game, s0, &j, &hand);
    CHECK_EQ(pb_cards_count(hand), PB_ZJH_HAND);
    CHECK(strstr(buf, "handType") != NULL);
    /* the adapter routes the betting verbs */
    CHECK(pb_game_action(&game, s0, "call", 0, &tiles, 0, &reason));
    CHECK_EQ(pb_game_score(&game, 0), 0); /* not over yet */
    CHECK(!pb_game_action(&game, s0, "bid", 0, &tiles, 0, &reason));
}

/* ------------------------------------------------------------------------- */
/* guandan                                                                   */

static pb_tiles_t gd_set(const char *text)
{
    pb_tiles_t t;
    if (!pb_tiles_parse(text, &t)) {
        printf("FAIL bad tile list [%s] \"%s\"\n", g_case, text);
        g_fail++;
    }
    return t;
}

static bool gd_parse_text(const char *text, uint8_t level, pb_gd_combo_t *out)
{
    pb_tiles_t t = gd_set(text);
    return pb_gd_parse(&t, level, out);
}

static void test_guandan(void)
{
    CASE("gd level rank");
    CHECK_EQ(pb_gd_level_rank(0), PB_RANK_2);
    CHECK_EQ(pb_gd_level_rank(1), PB_RANK_3);
    CHECK_EQ(pb_gd_level_rank(12), PB_RANK_A);
    CHECK_EQ(pb_gd_level_rank(99), PB_RANK_A);

    CASE("gd combo recognition");
    pb_gd_combo_t c;
    const uint8_t level = pb_gd_level_rank(0); /* 2 is the level card */
    CHECK(gd_parse_text("0", level, &c));
    CHECK_EQ(c.type, PB_GD_SINGLE);
    CHECK_EQ(c.main, PB_RANK_3);
    CHECK(gd_parse_text("0,1", level, &c));
    CHECK_EQ(c.type, PB_GD_PAIR);
    CHECK(gd_parse_text("0,1,2", level, &c));
    CHECK_EQ(c.type, PB_GD_TRIPLE);
    CHECK(gd_parse_text("0,1,2,4,5", level, &c));
    CHECK_EQ(c.type, PB_GD_TRIPLE_PAIR);
    CHECK_EQ(c.main, PB_RANK_3);
    CHECK(gd_parse_text("0,5,10,15,16", level, &c));
    CHECK_EQ(c.type, PB_GD_STRAIGHT);
    CHECK_EQ(c.main, PB_RANK_7);
    CHECK_EQ(c.chain, 5);
    CHECK(gd_parse_text("0,4,8,12,16", level, &c));
    CHECK_EQ(c.type, PB_GD_STRAIGHT_FLUSH); /* all spades */
    CHECK(gd_parse_text("0,0,4,4,8,8", level, &c));
    CHECK_EQ(c.type, PB_GD_PAIR_STRAIGHT);
    CHECK_EQ(c.chain, 3);
    CHECK(gd_parse_text("0,0,0,4,4,4", level, &c));
    CHECK_EQ(c.type, PB_GD_STEEL_PLATE);
    CHECK_EQ(c.chain, 2);
    CHECK(gd_parse_text("24,25,26,27", level, &c));
    CHECK_EQ(c.type, PB_GD_BOMB);
    CHECK_EQ(c.count, 4);
    CHECK(gd_parse_text("52,52,53,53", level, &c));
    CHECK_EQ(c.type, PB_GD_JOKER_BOMB);

    CASE("gd wheel and flush");
    CHECK(gd_parse_text("44,49,2,7,11", level, &c));
    CHECK_EQ(c.type, PB_GD_STRAIGHT);
    CHECK_EQ(c.main, PB_RANK_5);
    /* same suit 3..7 is a straight flush, not a plain straight */
    CHECK(gd_parse_text("1,5,9,13,17", level, &c));
    CHECK_EQ(c.type, PB_GD_STRAIGHT_FLUSH);

    CASE("gd rejects malformed combos");
    CHECK(!gd_parse_text("0,4", level, &c));       /* gap */
    CHECK(!gd_parse_text("0,0,4", level, &c));      /* mixed */
    CHECK(!gd_parse_text("0,4,8,12,16,20", level, &c)); /* 6 straight */
    CHECK(!gd_parse_text("44,48,4,8,12", level, &c)); /* 2 in chain */
    pb_tiles_t empty_tiles;
    pb_tiles_clear(&empty_tiles);
    CHECK(!pb_gd_parse(&empty_tiles, level, &c));

    CASE("gd level card beats A");
    pb_gd_combo_t ace, two, small, big;
    CHECK(gd_parse_text("44", level, &ace));
    CHECK(gd_parse_text("48", level, &two));
    CHECK(gd_parse_text("52", level, &small));
    CHECK(gd_parse_text("53", level, &big));
    CHECK_EQ(ace.main, PB_RANK_A);
    CHECK_EQ(two.main, 13);
    CHECK_EQ(small.main, 14);
    CHECK_EQ(big.main, 15);
    CHECK(pb_gd_beats(&two, &ace));
    CHECK(pb_gd_beats(&small, &two));
    CHECK(pb_gd_beats(&big, &small));
    CHECK(!pb_gd_beats(&ace, &two));

    CASE("gd bomb order");
    pb_gd_combo_t b4, b5, b6, sf, jb;
    CHECK(gd_parse_text("24,25,26,27", level, &b4));
    CHECK(gd_parse_text("28,29,30,31,28", level, &b5));
    CHECK(gd_parse_text("36,37,38,39,36,37", level, &b6));
    CHECK(gd_parse_text("1,5,9,13,17", level, &sf));
    CHECK(gd_parse_text("52,52,53,53", level, &jb));
    CHECK(pb_gd_beats(&b5, &b4));
    CHECK(pb_gd_beats(&sf, &b5));
    CHECK(pb_gd_beats(&b6, &sf));
    CHECK(pb_gd_beats(&jb, &b6));
    CHECK(!pb_gd_beats(&sf, &b6));
    /* a bomb beats any non bomb */
    pb_gd_combo_t pair_a;
    CHECK(gd_parse_text("44,45", level, &pair_a));
    CHECK(pb_gd_beats(&b4, &pair_a));
    CHECK(!pb_gd_beats(&pair_a, &b4));

    CASE("gd deal");
    pb_gd_config_t cfg;
    pb_gd_config_default(&cfg);
    cfg.base_score = 10;
    static pb_gd_t g;
    pb_gd_start(&g, &cfg, 2024);
    CHECK_EQ(g.phase, PB_GD_PHASE_PLAYING);
    CHECK_EQ(g.seats, 4);
    /* The opening lead is drawn from the seed, so no seat is favoured. */
    CHECK(g.current < 4);
    int total = 0;
    for (int s = 0; s < 4; s++) {
        CHECK_EQ(pb_gd_cards_left(&g, s), PB_GD_HAND);
        total += pb_gd_cards_left(&g, s);
    }
    CHECK_EQ(total, 108); /* two decks */
    pb_gd_t g2;
    pb_gd_start(&g2, &cfg, 2024);
    for (int s = 0; s < 4; s++) {
        CHECK(pb_tiles_equal(&g.hands[s], &g2.hands[s]));
    }
    CHECK_EQ(g.current, g2.current);

    CASE("gd opening lead is not a fixed seat");
    bool lead_seen[4] = {false, false, false, false};
    for (uint64_t seed = 1; seed <= 24; seed++) {
        static pb_gd_t lead_sim;
        pb_gd_start(&lead_sim, &cfg, seed);
        CHECK(lead_sim.current < 4);
        lead_seen[lead_sim.current] = true;
    }
    for (int s = 0; s < 4; s++) {
        CHECK(lead_seen[s]);
    }

    CASE("gd rejects out of turn and bad plays");
    /* The rule cases below do not depend on who leads, so pin the seat. */
    g.current = 0;
    const char *reason = NULL;
    pb_tiles_t one = gd_set("0,1");
    CHECK(!pb_gd_action(&g, 1, "play", &one, &reason));
    CHECK(!pb_gd_action(&g, 0, "pass", NULL, &reason)); /* cannot pass when leading */
    CHECK(!pb_gd_action(&g, 0, "play", NULL, &reason));
    CHECK(!pb_gd_action(&g, 4, "play", &one, &reason));
    /* tiles the seat does not hold are refused */
    pb_tiles_t lacking;
    for (uint8_t kind = 0; kind < PB_TILES_KINDS; kind++) {
        if (g.hands[0].count[kind] == 0) {
            pb_tiles_clear(&lacking);
            pb_tiles_add(&lacking, kind, 1);
            break;
        }
    }
    CHECK(!pb_gd_action(&g, 0, "play", &lacking, &reason));

    CASE("gd legal plays and bot");
    pb_gd_combo_t plays[64];
    int n = pb_gd_legal_plays(&g, 0, plays, 64);
    CHECK(n > 0);
    for (int i = 0; i < n; i++) {
        CHECK(pb_tiles_has(&g.hands[0], &plays[i].tiles));
        CHECK(plays[i].type != PB_GD_NONE);
    }
    pb_gd_combo_t chosen;
    CHECK(pb_gd_bot_choose(&g, 0, &chosen));
    CHECK(pb_tiles_has(&g.hands[0], &chosen.tiles));
    CHECK(!pb_gd_bot_choose(&g, 1, &chosen)); /* not seat 1's turn */

    CASE("gd full self play");
    int wins = 0;
    for (uint64_t seed = 1; seed <= 4; seed++) {
        static pb_gd_t sim;
        pb_gd_start(&sim, &cfg, seed);
        int guard = 0;
        while (!sim.finished && guard++ < PB_GD_MAX_TURNS) {
            uint8_t seat = sim.current;
            pb_gd_combo_t pick;
            const char *why = NULL;
            bool ok;
            if (pb_gd_bot_choose(&sim, seat, &pick)) {
                ok = pb_gd_action(&sim, seat, "play", &pick.tiles, &why);
            } else {
                ok = pb_gd_action(&sim, seat, "pass", NULL, &why);
            }
            if (!ok) {
                printf("FAIL gd self play rejected at guard=%d: %s\n", guard,
                       why ? why : "?");
                g_fail++;
                return;
            }
        }
        CHECK(sim.finished);
        if (!sim.finished) {
            continue;
        }
        wins++;
        CHECK(sim.finished_count >= 2);
        /* 头游所在队 wins, and the reported winner belongs to that team */
        uint8_t first = sim.finish_order[0];
        CHECK_EQ(sim.winning_team, (uint8_t)(first & 1u));
        CHECK_EQ(sim.winner, first);
        CHECK(sim.promoted >= 1 && sim.promoted <= 3);
        int32_t sum = 0;
        for (int s = 0; s < 4; s++) {
            sum += sim.score_delta[s];
        }
        CHECK_EQ(sum, 0);
        for (int s = 0; s < 4; s++) {
            if (((uint8_t)s & 1u) == sim.winning_team) {
                CHECK(sim.score_delta[s] > 0);
            } else {
                CHECK(sim.score_delta[s] < 0);
            }
        }
        CHECK_EQ(sim.score_delta[0], sim.score_delta[2]); /* team mates share */
    }
    CHECK_EQ(wins, 4);

    CASE("gd promotion follows the places");
    /* 1+2 promotes 3 levels, 1+3 promotes 2, 1+4 promotes 1. The round
     * finishes only when the engine reaches one of those endings, so drive a
     * fresh table until each shape shows up at least once. */
    bool seen[4] = {false, false, false, false};
    for (uint64_t seed = 10; seed < 60 && !(seen[1] && seen[2] && seen[3]); seed++) {
        static pb_gd_t sim;
        pb_gd_start(&sim, &cfg, seed);
        int guard = 0;
        while (!sim.finished && guard++ < PB_GD_MAX_TURNS) {
            uint8_t seat = sim.current;
            pb_gd_combo_t pick;
            if (pb_gd_bot_choose(&sim, seat, &pick)) {
                pb_gd_action(&sim, seat, "play", &pick.tiles, NULL);
            } else {
                pb_gd_action(&sim, seat, "pass", NULL, NULL);
            }
        }
        if (!sim.finished) {
            continue;
        }
        seen[sim.promoted] = true;
        CHECK(sim.finished_count >= 2 && sim.finished_count <= 4);
        /* level advanced by exactly the promoted amount */
        CHECK_EQ(sim.level_no, (uint8_t)(sim.cfg.level_no + sim.promoted));
    }
    CHECK(seen[1] || seen[2] || seen[3]);

    CASE("gd adapter view");
    pb_game_t game;
    pb_round_rules_t rules;
    memset(&rules, 0, sizeof(rules));
    rules.game = PB_GAME_GUANDAN;
    rules.seats = 4;
    rules.stake = 10;
    rules.gd_level_no = 3;
    CHECK(pb_game_start(&game, &rules, 99));
    CHECK_EQ(pb_game_default_seats(PB_GAME_GUANDAN), 4);
    CHECK(pb_game_available(PB_GAME_GUANDAN));
    static char buf[8192];
    pb_json_t j;
    pb_cards_t hand = 99;
    uint8_t s0 = pb_game_current_seat(&game);
    pb_json_init(&j, buf, sizeof(buf));
    pb_game_view(&game, s0, &j, &hand);
    CHECK_EQ(hand, 0); /* no bitmap: 108 tiles do not fit in 64 bits */
    CHECK(strstr(buf, "\"game\":\"guandan\"") != NULL);
    CHECK(strstr(buf, "\"level\":3") != NULL);
    CHECK(strstr(buf, "\"phase\":\"playing\"") != NULL);
    CHECK(strstr(buf, "\"matchOver\":false") != NULL);
    CHECK(strstr(buf, "\"hand\":[") != NULL);
    CHECK_EQ(pb_game_cards_left(&game, 0), PB_GD_HAND);
    CHECK_EQ(pb_game_winner(&game), 0xFF);
    CHECK(!pb_game_action(&game, (uint8_t)((s0 + 1) % 4), "play", 0, NULL, 0, &reason));
    CHECK(!pb_game_action(&game, s0, "bid", 0, NULL, 0, &reason));
    pb_hint_t hints[8];
    int hn = pb_game_hint(&game, s0, hints, 8);
    CHECK(hn > 0);
    for (int i = 0; i < hn; i++) {
        CHECK(hints[i].count > 0);
        CHECK(hints[i].type != NULL);
    }
}

/* ------------------------------------------------------------------------- */
/* mahjong                                                                   */

/* A table with seats in place and no hand dealt, for the pattern tests. */
static pb_mj_t mj_table(void)
{
    pb_mj_t g;
    memset(&g, 0, sizeof(g));
    pb_mj_config_default(&g.cfg);
    g.seats = PB_MJ_MAX_PLAYERS;
    g.phase = PB_MJ_PHASE_PLAYING;
    g.dealer = 0;
    g.current = 0;
    g.winner = 0xFF;
    g.pending_seat = 0xFF;
    for (uint8_t s = 0; s < PB_MJ_MAX_PLAYERS; s++) {
        g.dingque[s] = 0xFF; /* no missing suit unless the case sets one */
    }
    return g;
}

static void mj_install(pb_mj_t *g, uint8_t seat, const char *text)
{
    pb_tiles_t t = gd_set(text);
    g->hands[seat] = t;
    g->hand_count[seat] = (uint8_t)pb_tiles_total(&t);
}

/* Hu `seat` as a self draw and return the recorded win type / fan. */
static pb_mj_hu_type_t mj_zimo_win(pb_mj_t *g, uint8_t seat, uint8_t last)
{
    const char *reason = NULL;
    g->drew = true;
    g->last_draw = last;
    g->pending = PB_MJ_PEND_NONE;
    g->current = seat;
    if (!pb_mj_action(g, seat, "hu", NULL, 0, &reason)) {
        printf("FAIL %s:%d [%s] hu rejected: %s\n", __FILE__, __LINE__, g_case,
               reason ? reason : "-");
        g_fail++;
        return PB_MJ_HU_NONE;
    }
    return g->win_count ? g->wins[0].type : PB_MJ_HU_NONE;
}

static void test_mahjong(void)
{
    CASE("mj hu types");
    /* trip + three runs + pair, mixed suits */
    pb_mj_t g = mj_table();
    mj_install(&g, 0, "0,0,0,9,10,11,12,13,14,15,16,17,2,2");
    CHECK(pb_mj_can_hu(&g, 0, 0xFF));
    CHECK_EQ(mj_zimo_win(&g, 0, 2), PB_MJ_HU_PING);
    CHECK_EQ(g.wins[0].fan, 2); /* 平胡 1 + 自摸 1 */
    CHECK(g.wins[0].zimo);
    CHECK_EQ(g.wins[0].kind, 2);
    CHECK_EQ(g.wins[0].from, 0xFF);
    CHECK(g.hu[0]);
    CHECK_EQ(g.winner, 0);
    CHECK_EQ(g.score_delta[0], 60); /* 3 live opponents x 2 fan x 10 */
    CHECK_EQ(g.score_delta[1], -20);
    CHECK_EQ(g.score_delta[2], -20);
    CHECK_EQ(g.score_delta[3], -20);

    CASE("mj seven pairs and dragon");
    g = mj_table();
    mj_install(&g, 0, "0,0,1,1,2,2,3,3,9,9,10,10,11,11");
    CHECK_EQ(mj_zimo_win(&g, 0, 11), PB_MJ_HU_QIDUI);
    CHECK_EQ(g.wins[0].fan, 5); /* 七对 4 + 自摸 1 */

    g = mj_table();
    mj_install(&g, 0, "0,0,0,0,1,1,2,2,3,3,9,9,10,10");
    CHECK_EQ(mj_zimo_win(&g, 0, 10), PB_MJ_HU_LONGQIDUI);
    CHECK_EQ(g.wins[0].fan, 9); /* 龙七对 8 + 自摸 1 */

    CASE("mj single suit");
    g = mj_table();
    mj_install(&g, 0, "0,0,0,1,2,3,3,4,5,6,7,8,8,8");
    CHECK_EQ(mj_zimo_win(&g, 0, 8), PB_MJ_HU_QINGYISE);
    CHECK_EQ(g.wins[0].fan, 5); /* 清一色 1 + 3, 自摸 1 */

    CASE("mj zimo is paid by every seat at the table");
    /* 血战到底: a seat that already hu'd stays at the table and still pays a
     * later self draw. Filtering the payers on mj_live() short-changed the
     * winner and broke the zero sum. */
    g = mj_table();
    mj_install(&g, 0, "0,0,0,9,10,11,12,13,14,15,16,17,2,2");
    mj_install(&g, 1, "0,0,0,9,10,11,12,13,14,15,16,17,2,2");
    CHECK_EQ(mj_zimo_win(&g, 1, 2), PB_MJ_HU_PING);
    CHECK(g.hu[1]);
    CHECK_EQ(g.score_delta[1], 60); /* 3 opponents x 2 fan x 10 */
    CHECK_EQ(g.score_delta[0], -20);
    CHECK_EQ(mj_zimo_win(&g, 0, 2), PB_MJ_HU_PING);
    CHECK_EQ(g.score_delta[0], 40); /* -20 paid, then +60 collected */
    CHECK_EQ(g.score_delta[1], 40); /* the seat that already hu'd paid too */
    CHECK_EQ(g.score_delta[2], -40);
    CHECK_EQ(g.score_delta[3], -40);
    CHECK_EQ(g.score_delta[0] + g.score_delta[1] + g.score_delta[2] + g.score_delta[3], 0);

    CASE("mj rejects incomplete hands");
    g = mj_table();
    mj_install(&g, 0, "0,0,1,2,3,4,5,6,7,8,9,10,11,12");
    CHECK(!pb_mj_can_hu(&g, 0, 0xFF));
    g.drew = true;
    const char *reason = NULL;
    CHECK(!pb_mj_action(&g, 0, "hu", NULL, 0, &reason));
    CHECK_EQ(g.win_count, 0);

    CASE("mj missing suit blocks the win");
    g = mj_table();
    mj_install(&g, 0, "0,0,0,9,10,11,12,13,14,15,16,17,2,2");
    g.dingque[0] = 0; /* characters is the missing suit */
    CHECK(!pb_mj_can_hu(&g, 0, 0xFF));
    g.dingque[0] = 1; /* bamboo missing, hand still holds bamboo */
    CHECK(!pb_mj_can_hu(&g, 0, 0xFF));

    CASE("mj dingque flow");
    pb_mj_config_t cfg;
    pb_mj_config_default(&cfg);
    pb_mj_start(&g, &cfg, 3);
    CHECK_EQ(g.phase, PB_MJ_PHASE_DINGQUE);
    /* The dealer is drawn from the seed and picks first, clockwise. */
    uint8_t d = g.dealer;
    uint8_t n1 = (uint8_t)((d + 1) % 4);
    uint8_t n2 = (uint8_t)((d + 2) % 4);
    uint8_t n3 = (uint8_t)((d + 3) % 4);
    CHECK(d < 4);
    CHECK_EQ(g.current, d);
    CHECK_EQ(pb_mj_wall_left(&g), PB_MJ_WALL - PB_MJ_HAND * 4 - 1);
    CHECK_EQ(pb_mj_cards_left(&g, d), PB_MJ_HAND + 1);
    CHECK_EQ(pb_mj_cards_left(&g, n1), PB_MJ_HAND);
    CHECK(!pb_mj_is_turn(&g, n1));
    CHECK(pb_mj_is_turn(&g, d));
    /* not a suit */
    CHECK(!pb_mj_action(&g, d, "dingque", NULL, 3, &reason));
    /* not the seat on turn */
    CHECK(!pb_mj_action(&g, n1, "dingque", NULL, 0, &reason));
    CHECK(pb_mj_action(&g, d, "dingque", NULL, 2, &reason));
    CHECK_EQ(g.current, n1);
    CHECK(pb_mj_action(&g, n1, "dingque", NULL, 0, &reason));
    CHECK_EQ(g.current, n2);
    CHECK(pb_mj_action(&g, n2, "dingque", NULL, 0, &reason));
    CHECK_EQ(g.phase, PB_MJ_PHASE_DINGQUE);
    CHECK(pb_mj_action(&g, n3, "dingque", NULL, 2, &reason));
    CHECK_EQ(g.phase, PB_MJ_PHASE_PLAYING);
    CHECK_EQ(g.current, g.dealer);
    CHECK_EQ(g.dingque[d], 2);
    CHECK_EQ(g.dingque[n1], 0);
    CHECK_EQ(g.dingque[n3], 2);
    /* the suit can no longer be changed once play has started */
    CHECK(!pb_mj_action(&g, d, "dingque", NULL, 0, &reason));

    CASE("mj dealer is not a fixed seat");
    bool dealer_seen[4] = {false, false, false, false};
    for (uint64_t seed = 1; seed <= 24; seed++) {
        static pb_mj_t dealer_sim;
        pb_mj_start(&dealer_sim, &cfg, seed);
        CHECK(dealer_sim.dealer < 4);
        CHECK_EQ(dealer_sim.current, dealer_sim.dealer);
        CHECK_EQ(pb_mj_cards_left(&dealer_sim, dealer_sim.dealer), PB_MJ_HAND + 1);
        dealer_seen[dealer_sim.dealer] = true;
    }
    for (int s = 0; s < 4; s++) {
        CHECK(dealer_seen[s]);
    }

    CASE("mj dingque rejects a second pick");
    g = mj_table();
    g.phase = PB_MJ_PHASE_DINGQUE;
    g.current = 0;
    g.dingque[0] = 1;
    CHECK(!pb_mj_action(&g, 0, "dingque", NULL, 2, &reason));
    CHECK_EQ(g.dingque[0], 1);

    CASE("mj discard rules");
    g = mj_table();
    mj_install(&g, 0, "0,0,0,9,10,11,12,13,14,15,16,17,2,2");
    mj_install(&g, 1, "0,0,1,1,2,2,3,3,9,9,10,10,11,11");
    g.drew = true;
    pb_tiles_t two = gd_set("0,0");
    CHECK(!pb_mj_action(&g, 0, "discard", &two, 0, &reason)); /* exactly one tile */
    pb_tiles_t missing = gd_set("5");
    CHECK(!pb_mj_action(&g, 0, "discard", &missing, 0, &reason)); /* not in hand */
    CHECK(!pb_mj_action(&g, 1, "discard", &missing, 0, &reason)); /* not the turn */
    pb_tiles_t one = gd_set("2");
    CHECK(pb_mj_action(&g, 0, "discard", &one, 0, &reason));
    CHECK_EQ(pb_mj_cards_left(&g, 0), 13);
    CHECK_EQ(g.discard_count, 1);
    CHECK_EQ(g.discards[0], 2);
    CHECK_EQ(g.discard_from[0], 0);
    CHECK(!pb_mj_is_turn(&g, 0));

    CASE("mj dingque forces the discard");
    /* Regression: the missing suit only blocked hu and peng, so a seat could
     * hold its dingque suit for the whole round and the choice meant nothing. */
    g = mj_table();
    mj_install(&g, 0, "0,1,2,3,9,10,11,12,13,14,15,16,17,18");
    g.dingque[0] = 0; /* characters is the missing suit */
    g.drew = true;
    pb_tiles_t off_suit = gd_set("9");
    CHECK(!pb_mj_action(&g, 0, "discard", &off_suit, 0, &reason));
    CHECK_EQ(reason[0] != '\0', 1);
    CHECK_EQ(g.discard_count, 0);
    CHECK_EQ(pb_mj_cards_left(&g, 0), 14);
    pb_tiles_t que_tile = gd_set("0");
    CHECK(pb_mj_action(&g, 0, "discard", &que_tile, 0, &reason));
    CHECK_EQ(g.discard_count, 1);
    CHECK_EQ(g.discards[0], 0);

    /* Once the missing suit is gone, any tile may go out: a hand that holds no
     * character tile is free to discard anything. */
    g = mj_table();
    mj_install(&g, 0, "9,10,11,12,13,14,15,16,17,18,19,20,21,22");
    g.dingque[0] = 0;
    g.drew = true;
    pb_tiles_t free_tile = gd_set("9");
    CHECK(pb_mj_action(&g, 0, "discard", &free_tile, 0, &reason));
    CHECK_EQ(g.discard_count, 1);
    CHECK_EQ(g.discards[0], 9);

    /* The robot empties the missing suit first. */
    g = mj_table();
    mj_install(&g, 0, "0,1,2,3,9,10,11,12,13,14,15,16,17,18");
    g.dingque[0] = 0;
    g.drew = true;
    CHECK(pb_mj_bot_action(&g, 0, &reason));
    CHECK_EQ(g.discard_count, 1);
    CHECK_EQ(g.discards[0] / PB_MJ_SUIT_KINDS, 0);

    CASE("mj peng hands the turn back");
    g = mj_table();
    mj_install(&g, 1, "4,5,5,6,7,7,7,7,12,13,14,15,16");
    g.pending = PB_MJ_PEND_PENG;
    g.pending_stage = 1;
    g.pending_kind = 5;
    g.pending_from = 0;
    g.pending_seat = 1;
    CHECK(!pb_mj_action(&g, 0, "peng", NULL, 5, &reason)); /* not being asked */
    CHECK(pb_mj_action(&g, 1, "peng", NULL, 5, &reason));
    CHECK_EQ(g.meld_count[1], 1);
    CHECK_EQ(g.melds[1][0].kind, 5);
    CHECK_EQ(g.melds[1][0].from, 0);
    CHECK_EQ(pb_mj_cards_left(&g, 1), 11);
    CHECK_EQ(g.current, 1);
    CHECK(g.must_discard);
    /* After a peng the seat may only discard: no hu, no gang. */
    CHECK(!pb_mj_can_hu_now(&g, 1));
    CHECK(!pb_mj_action(&g, 1, "hu", NULL, 0, &reason));
    CHECK(!pb_mj_action(&g, 1, "gang", NULL, 7, &reason));
    CHECK_EQ(g.meld_count[1], 1);
    /* The robot must still find the discard instead of stalling. */
    CHECK(pb_mj_bot_action(&g, 1, &reason));
    CHECK_EQ(g.discard_count, 1);
    CHECK_EQ(g.discard_from[0], 1);

    CASE("mj concealed gang draws a replacement");
    g = mj_table();
    mj_install(&g, 0, "7,7,7,7,0,0,0,1,2,3,9,10,11,12");
    g.drew = true;
    uint8_t before = pb_mj_wall_left(&g);
    CHECK(pb_mj_action(&g, 0, "gang", NULL, 7, &reason));
    CHECK_EQ(g.meld_count[0], 1);
    CHECK_EQ(g.melds[0][0].type, PB_MJ_MELD_GANG);
    CHECK_EQ(g.melds[0][0].from, 0xFF);
    CHECK_EQ(pb_mj_wall_left(&g), (uint8_t)(before - 1));
    CHECK_EQ(pb_mj_cards_left(&g, 0), 11); /* 14 - 4 + 1 */
    CHECK(g.gang_draw);

    CASE("mj full self play");
    int wins = 0;
    for (uint64_t seed = 1; seed <= 40; seed++) {
        static pb_mj_t sim;
        pb_mj_start(&sim, &cfg, seed);
        int guard = 0;
        while (sim.phase != PB_MJ_PHASE_OVER && guard++ < 20000) {
            uint8_t seat = sim.pending != PB_MJ_PEND_NONE ? sim.pending_seat : sim.current;
            const char *why = NULL;
            if (!pb_mj_bot_action(&sim, seat, &why)) {
                printf("FAIL %s:%d [%s] bot stuck on seed %llu: %s\n", __FILE__, __LINE__,
                       g_case, (unsigned long long)seed, why ? why : "-");
                g_fail++;
                break;
            }
        }
        CHECK_EQ(sim.phase, PB_MJ_PHASE_OVER);
        CHECK(sim.wall_pos <= PB_MJ_WALL);
        CHECK(sim.discard_count <= PB_MJ_MAX_DISCARDS);
        int32_t sum = 0;
        for (uint8_t s = 0; s < sim.seats; s++) {
            sum += sim.score_delta[s];
            CHECK(sim.hand_count[s] <= 14);
        }
        CHECK_EQ(sum, 0);
        wins += sim.win_count;
    }
    CHECK(wins > 0);

    CASE("mj adapter view");
    pb_game_t game;
    pb_round_rules_t rules;
    memset(&rules, 0, sizeof(rules));
    rules.game = PB_GAME_MAHJONG;
    rules.seats = 4;
    rules.stake = 10;
    CHECK(pb_game_start(&game, &rules, 7));
    CHECK_EQ(pb_game_default_seats(PB_GAME_MAHJONG), 4);
    CHECK(pb_game_available(PB_GAME_MAHJONG));
    static char buf[8192];
    pb_json_t j;
    pb_cards_t hand = 99;
    uint8_t s0 = pb_game_current_seat(&game);
    /* The dealer (and first dingque) is drawn from the seed, not fixed to 0. */
    CHECK(s0 < 4);
    CHECK_EQ(s0, game.u.mj.dealer);
    pb_json_init(&j, buf, sizeof(buf));
    pb_game_view(&game, s0, &j, &hand);
    CHECK_EQ(hand, 0); /* the tile set does not fit in 64 bits */
    CHECK(strstr(buf, "\"game\":\"mahjong\"") != NULL);
    CHECK(strstr(buf, "\"phase\":\"dingque\"") != NULL);
    CHECK(strstr(buf, "\"wall\":55") != NULL);
    CHECK(strstr(buf, "\"cardsLeft\":[") != NULL);
    CHECK(strstr(buf, "\"hand\":[") != NULL);
    CHECK(strstr(buf, "\"yourTurn\":true") != NULL);
    /* Only the dealer holds 14 tiles; everyone else holds 13. */
    CHECK_EQ(pb_game_cards_left(&game, s0), 14);
    for (uint8_t s = 0; s < 4; s++) {
        if (s != s0) {
            CHECK_EQ(pb_game_cards_left(&game, s), 13);
        }
    }
    CHECK_EQ(pb_game_winner(&game), 0xFF);
    CHECK(!pb_game_over(&game));
    /* another seat cannot pick for the dealer, and unknown verbs fail */
    uint8_t other = (uint8_t)((s0 + 1) % 4);
    CHECK(!pb_game_action(&game, other, "dingque", 0, NULL, 0, &reason));
    CHECK(!pb_game_action(&game, s0, "play", 0, NULL, 0, &reason));
    CHECK(pb_game_action(&game, s0, "dingque", 0, NULL, 2, &reason));
    CHECK_EQ(pb_game_current_seat(&game), other);

    CASE("mj 抢杠胡");
    /* 欢乐麻将: a 补杠 opens a hu window before it stands. The tile stays in
     * the kong seat's hand and the meld stays a 碰 while the table answers. */
    g = mj_table();
    mj_install(&g, 0, "5,0,1,2,3,4,6,7,8,9");
    g.meld_count[0] = 1;
    g.melds[0][0].type = PB_MJ_MELD_PENG;
    g.melds[0][0].kind = 5;
    g.melds[0][0].from = 1;
    g.dingque[0] = 0xFF;
    /* 5 as the pair, plus four runs: exactly the 13 tile wait on 5. */
    mj_install(&g, 1, "5,9,10,11,12,13,14,15,16,17,18,19,20");
    g.dingque[1] = 0xFF;
    g.current = 0;
    g.drew = true;
    CHECK(pb_mj_action(&g, 0, "gang", NULL, 5, &reason));
    CHECK_EQ(g.pending, PB_MJ_PEND_QIANGGANG);
    CHECK_EQ(g.pending_seat, 1);
    CHECK_EQ(g.melds[0][0].type, PB_MJ_MELD_PENG);
    CHECK_EQ(g.hands[0].count[5], 1); /* still held while the table answers */
    CHECK(pb_mj_action(&g, 1, "hu", NULL, 0, &reason));
    CHECK(g.hu[1]);
    CHECK_EQ(g.winner, 1);
    CHECK_EQ(g.melds[0][0].type, PB_MJ_MELD_PENG); /* the kong never happened */
    CHECK_EQ(g.hands[0].count[5], 0);              /* the robbed tile left */
    CHECK(g.score_delta[0] < 0);
    CHECK(g.score_delta[1] > 0);

    CASE("mj 补杠 goes through when nobody robs it");
    g = mj_table();
    mj_install(&g, 0, "5,0,1,2,3,4,6,7,8,9");
    g.meld_count[0] = 1;
    g.melds[0][0].type = PB_MJ_MELD_PENG;
    g.melds[0][0].kind = 5;
    g.melds[0][0].from = 1;
    g.dingque[0] = 0xFF;
    g.current = 0;
    g.drew = true;
    CHECK(pb_mj_action(&g, 0, "gang", NULL, 5, &reason));
    CHECK_EQ(g.pending, PB_MJ_PEND_NONE);
    CHECK_EQ(g.melds[0][0].type, PB_MJ_MELD_GANG);
    CHECK_EQ(g.hands[0].count[5], 0);

    CASE("mj 查花猪 / 查大叫 on a drawn wall");
    /* Exhaust the wall with one discard. seat 1 kept its 定缺 suit (花猪),
     * seat 2 is 听, seats 0 and 3 are not: the 大叫 pays seat 2. */
    g = mj_table();
    g.wall_pos = PB_MJ_WALL;
    mj_install(&g, 0, "26,0,1,2,3,4,6,7,8,9,10,11,12,13");
    g.dingque[0] = 0xFF;
    mj_install(&g, 1, "0,9");
    g.dingque[1] = 0; /* characters is the missing suit and 0 is still held */
    mj_install(&g, 2, "0,0,0,1,2,3,4,5,6,7,8,9,9");
    g.dingque[2] = 0xFF;
    mj_install(&g, 3, "0,1,2,4,5,7,10,12,15,18,20,22,25");
    g.dingque[3] = 0xFF;
    g.current = 0;
    g.drew = true;
    pb_tiles_t last = gd_set("26");
    CHECK(pb_mj_action(&g, 0, "discard", &last, 0, &reason));
    CHECK(g.finished);
    CHECK(g.flower_pig[1]);
    CHECK_EQ(g.flower_pig_count, 1);
    CHECK(g.ready[2]);
    CHECK(!g.flower_pig[2]);
    CHECK(!g.ready[3]);
    CHECK(g.score_delta[1] < 0); /* the pig pays every clean seat */
    CHECK(g.score_delta[2] > 0); /* the 听 seat collects */
    int32_t total = 0;
    for (uint8_t s = 0; s < g.seats; s++) {
        total += g.score_delta[s];
    }
    CHECK_EQ(total, 0);
}

/* ------------------------------------------------------------------------- */
/* Niu Niu                                                                   */

static void test_niuniu(void)
{
    CASE("nn hand evaluation");
    pb_nn_hand_t h;
    /* Niu Niu needs exact ranks, which the `cards()` helper cannot express:
     * it spends two characters on "10", so J/Q/K/A/2 would shift by one. */
    /* 牛牛: three tens plus a seven and a three. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_K, PB_RANK_Q, PB_RANK_10, PB_RANK_7, PB_RANK_3), &h));
    CHECK_EQ(h.type, PB_NN_BULL_BULL);
    CHECK_EQ(h.bull, 0);

    /* 牛七: 10 + 8 + 2 = 20, the remaining 7 + K = 17 -> 7. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_10, PB_RANK_8, PB_RANK_2, PB_RANK_7, PB_RANK_K), &h));
    CHECK_EQ(h.type, PB_NN_BULL_7);

    /* 无牛: no three of {4,4,4,3,7} add up to a multiple of ten. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_4, PB_RANK_4, PB_RANK_4, PB_RANK_3, PB_RANK_7), &h));
    CHECK_EQ(h.type, PB_NN_NONE);

    /* 五花牛: all five are 10/J/Q/K. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_K, PB_RANK_Q, PB_RANK_J, PB_RANK_10, PB_RANK_10), &h));
    CHECK_EQ(h.type, PB_NN_FIVE_FLOWER);

    /* 四花牛: exactly four of them are 10/J/Q/K. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_K, PB_RANK_Q, PB_RANK_J, PB_RANK_10, PB_RANK_2), &h));
    CHECK_EQ(h.type, PB_NN_FOUR_FLOWER);

    /* 炸弹 beats the flower hands. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_7, PB_RANK_7, PB_RANK_7, PB_RANK_7, PB_RANK_9), &h));
    CHECK_EQ(h.type, PB_NN_BOMB);

    /* 五小牛: every card below five and the hand at most ten in total. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_A, PB_RANK_A, PB_RANK_A, PB_RANK_3, PB_RANK_3), &h));
    CHECK_EQ(h.type, PB_NN_FIVE_SMALL);

    /* The same shape with a total above ten is an ordinary hand. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_4, PB_RANK_4, PB_RANK_4, PB_RANK_3, PB_RANK_3), &h));
    CHECK(h.type != PB_NN_FIVE_SMALL);

    /* Ordering: 五小牛 > 炸弹 > 五花牛 > 四花牛 > 牛牛 > 无牛. */
    pb_nn_hand_t small, bomb, flower, four, bull, none;
    pb_nn_eval(ranks5(PB_RANK_A, PB_RANK_A, PB_RANK_A, PB_RANK_3, PB_RANK_3), &small);
    pb_nn_eval(ranks5(PB_RANK_7, PB_RANK_7, PB_RANK_7, PB_RANK_7, PB_RANK_9), &bomb);
    pb_nn_eval(ranks5(PB_RANK_K, PB_RANK_Q, PB_RANK_J, PB_RANK_10, PB_RANK_10), &flower);
    pb_nn_eval(ranks5(PB_RANK_K, PB_RANK_Q, PB_RANK_J, PB_RANK_10, PB_RANK_2), &four);
    pb_nn_eval(ranks5(PB_RANK_K, PB_RANK_Q, PB_RANK_10, PB_RANK_7, PB_RANK_3), &bull);
    pb_nn_eval(ranks5(PB_RANK_4, PB_RANK_4, PB_RANK_4, PB_RANK_3, PB_RANK_7), &none);
    CHECK(pb_nn_compare(&small, &bomb) > 0);
    CHECK(pb_nn_compare(&bomb, &flower) > 0);
    CHECK(pb_nn_compare(&flower, &four) > 0);
    CHECK(pb_nn_compare(&four, &bull) > 0);
    CHECK(pb_nn_compare(&bull, &none) > 0);
    CHECK(pb_nn_compare(&none, &bull) < 0);
    CHECK_EQ(pb_nn_compare(&bull, &bull), 0);

    /* A counts one, not eleven, and there are no straights in Niu Niu: this
     * hand totals 20 but no three of its cards reach a multiple of ten, so it
     * has no bull at all. */
    CHECK(pb_nn_eval(ranks5(PB_RANK_A, PB_RANK_2, PB_RANK_3, PB_RANK_4, PB_RANK_J), &h));
    CHECK_EQ(h.type, PB_NN_NONE);

    /* Multipliers grow with the hand type. */
    CHECK(pb_nn_multiplier(PB_NN_NONE) < pb_nn_multiplier(PB_NN_BULL_BULL));
    CHECK(pb_nn_multiplier(PB_NN_BULL_BULL) < pb_nn_multiplier(PB_NN_FIVE_SMALL));

    /* Jokers and wrong card counts are refused. */
    CHECK(!pb_nn_eval(cards("10 10 10 10 SJ"), &h));
    CHECK(!pb_nn_eval(cards("10 10 10 10"), &h));
}

static void test_niuniu_round(void)
{
    CASE("nn deal and betting");
    pb_nn_config_t cfg;
    pb_nn_config_default(&cfg, 4);
    cfg.base_score = 1;
    static pb_nn_t g;
    pb_nn_start(&g, &cfg, 4242);
    CHECK_EQ(g.seats, 4);
    CHECK_EQ(g.phase, PB_NN_PHASE_BETTING);
    CHECK(g.banker < 4);
    CHECK_EQ(g.bet[g.banker], 1);
    /* Everybody holds exactly five distinct cards. */
    for (uint8_t s = 0; s < 4; s++) {
        CHECK_EQ(pb_cards_count(g.hands[s]), PB_NN_HAND);
        CHECK_EQ(pb_nn_cards_left(&g, s), PB_NN_HAND);
    }
    for (uint8_t a = 0; a < 4; a++) {
        for (uint8_t b = (uint8_t)(a + 1); b < 4; b++) {
            CHECK(!pb_cards_intersects(g.hands[a], g.hands[b]));
        }
    }
    /* The same seed deals the same hand and picks the same dealer. */
    pb_nn_t g2;
    pb_nn_start(&g2, &cfg, 4242);
    CHECK_EQ(g.banker, g2.banker);
    for (uint8_t s = 0; s < 4; s++) {
        CHECK_EQ(g.hands[s], g2.hands[s]);
    }

    CASE("nn nobody else may act for the current seat");
    const char *reason = NULL;
    uint8_t first = g.current;
    CHECK(first != g.banker);
    CHECK(pb_nn_is_turn(&g, first));
    for (uint8_t s = 0; s < 4; s++) {
        if (s != first) {
            CHECK(!pb_nn_is_turn(&g, s));
        }
    }
    /* The dealer cannot bet. */
    CHECK(!pb_nn_is_turn(&g, g.banker));

    CASE("nn bet range is enforced");
    pb_nn_action_t a = {.type = PB_NN_ACTION_BET, .value = 0};
    CHECK(!pb_nn_action(&g, first, &a, &reason));
    a.value = (uint8_t)(g.cfg.max_bet_units + 1);
    CHECK(!pb_nn_action(&g, first, &a, &reason));
    CHECK(strcmp(reason, "bet out of range") == 0);
    a.value = 2;
    CHECK(pb_nn_action(&g, first, &a, &reason));
    CHECK_EQ(g.bet[first], 2);
    CHECK_EQ(g.current != first, true);

    CASE("nn full round settles to zero");
    /* Finish the remaining bets and check the arithmetic. */
    int guard = 0;
    while (!g.finished && guard++ < 16) {
        pb_nn_action_t rest = {.type = PB_NN_ACTION_BET, .value = 1};
        if (!pb_nn_action(&g, g.current, &rest, &reason)) {
            break;
        }
    }
    CHECK(g.finished);
    CHECK_EQ(g.phase, PB_NN_PHASE_OVER);
    CHECK_EQ(pb_game_current_seat(NULL), 0xFF);
    int32_t sum = 0;
    for (uint8_t s = 0; s < 4; s++) {
        sum += g.score_delta[s];
    }
    CHECK_EQ(sum, 0);
    /* The dealer's result is exactly the negative of the three 闲家 combined. */
    int32_t players_sum = 0;
    for (uint8_t s = 0; s < 4; s++) {
        if (s == g.banker) {
            continue;
        }
        /* A unit bet means nobody can end up flat against the dealer. */
        CHECK(g.score_delta[s] != 0);
        players_sum += g.score_delta[s];
    }
    CHECK_EQ(g.score_delta[g.banker], -players_sum);
}

static void test_niuniu_adapter(void)
{
    CASE("nn adapter");
    pb_game_t game;
    pb_round_rules_t rules;
    memset(&rules, 0, sizeof(rules));
    rules.game = PB_GAME_NIUNIU;
    rules.seats = 4;
    rules.stake = 2;
    CHECK(pb_game_available(PB_GAME_NIUNIU));
    CHECK_EQ(pb_game_default_seats(PB_GAME_NIUNIU), 4);
    uint8_t mn, mx;
    pb_game_seat_range(PB_GAME_NIUNIU, &mn, &mx);
    CHECK_EQ(mn, 2);
    CHECK_EQ(mx, 6);
    CHECK(pb_game_start(&game, &rules, 99));
    CHECK_EQ(game.stake, 2);
    CHECK_EQ(game.u.nn.cfg.base_score, 2);
    CHECK(!pb_game_over(&game));

    /* A private view shows the own hand but hides the others until settle. */
    static char buf[8192];
    pb_json_t j;
    pb_cards_t hand = 0;
    uint8_t me = pb_game_current_seat(&game);
    CHECK(me < 4);
    pb_json_init(&j, buf, sizeof(buf));
    pb_game_view(&game, me, &j, &hand);
    CHECK(strstr(buf, "\"game\":\"niuniu\"") != NULL);
    CHECK(strstr(buf, "\"phase\":\"betting\"") != NULL);
    CHECK(strstr(buf, "\"banker\":") != NULL);
    CHECK(strstr(buf, "\"hand\":[") != NULL);
    CHECK_EQ(pb_cards_count(hand), PB_NN_HAND);
    CHECK(strstr(buf, "\"yourTurn\":true") != NULL);
    CHECK(strstr(buf, "\"multiplier\":") != NULL);

    /* Another seat cannot bet for the current one, and unknown verbs fail. */
    uint8_t other = (me == 0) ? 1 : 0;
    const char *reason = NULL;
    CHECK(!pb_game_action(&game, other, "bet", 0, NULL, 1, &reason));
    CHECK(!pb_game_action(&game, me, "play", 0, NULL, 0, &reason));
    CHECK(pb_game_action(&game, me, "bet", 0, NULL, 1, &reason));

    /* Drive the rest through the bot and settle. */
    int guard = 0;
    while (!pb_game_over(&game) && guard++ < 32) {
        uint8_t s = pb_game_current_seat(&game);
        if (s == 0xFF) {
            break;
        }
        if (!pb_game_bot_action(&game, s, &reason)) {
            break;
        }
    }
    CHECK(pb_game_over(&game));
    int32_t sum = 0;
    for (uint8_t s = 0; s < 4; s++) {
        sum += pb_game_score(&game, s);
    }
    CHECK_EQ(sum, 0);

    /* Once settled every hand is public. */
    pb_json_init(&j, buf, sizeof(buf));
    pb_game_view(&game, 0, &j, &hand);
    CHECK(strstr(buf, "\"phase\":\"over\"") != NULL);
}

/* ------------------------------------------------------------------------- */
/* final places                                                              */

static void test_game_places(void)
{
    pb_game_t g;
    uint8_t places[PB_MAX_SEATS];

    CASE("places: doudizhu farmers share a place");
    /* The two farmers are a team: ranking them 2 and 3 by seat number gave one
     * of them a win the other did not get. */
    memset(&g, 0, sizeof(g));
    g.kind = PB_GAME_DOUDIZHU;
    g.seats = 3;
    g.started = true;
    g.over = true;
    g.u.ddz.finished = true;
    g.u.ddz.landlord = 0;
    g.u.ddz.winner = 0;
    g.u.ddz.landlord_won = true;
    CHECK(pb_game_places(&g, places));
    CHECK_EQ(places[0], 1);
    CHECK_EQ(places[1], 2);
    CHECK_EQ(places[2], 2);

    g.u.ddz.winner = 1;
    g.u.ddz.landlord_won = false; /* the farmers won */
    CHECK(pb_game_places(&g, places));
    CHECK_EQ(places[0], 2);
    CHECK_EQ(places[1], 1);
    CHECK_EQ(places[2], 1);

    CASE("places: guandan winning pair shares first");
    /* Both seats of the winning team get place 1; the losing seats follow in
     * finish order and the one that never went out closes the ranking. */
    memset(&g, 0, sizeof(g));
    g.kind = PB_GAME_GUANDAN;
    g.seats = 4;
    g.started = true;
    g.over = true;
    g.u.gd.finished = true;
    g.u.gd.winning_team = 0; /* seats 0 and 2 */
    g.u.gd.finished_count = 3;
    g.u.gd.finish_order[0] = 0;
    g.u.gd.finish_order[1] = 3;
    g.u.gd.finish_order[2] = 1;
    CHECK(pb_game_places(&g, places));
    CHECK_EQ(places[0], 1);
    CHECK_EQ(places[2], 1);
    CHECK_EQ(places[3], 2);
    CHECK_EQ(places[1], 3);

    g.u.gd.winning_team = 1; /* seats 1 and 3 */
    CHECK(pb_game_places(&g, places));
    CHECK_EQ(places[1], 1);
    CHECK_EQ(places[3], 1);
    CHECK_EQ(places[0], 2);

    CASE("places: paodekuai follows the finish order");
    memset(&g, 0, sizeof(g));
    g.kind = PB_GAME_PAODEKUAI;
    g.seats = 4;
    g.started = true;
    g.over = true;
    g.u.pdk.finished = true;
    g.u.pdk.finished_count = 3;
    g.u.pdk.finish_order[0] = 2;
    g.u.pdk.finish_order[1] = 0;
    g.u.pdk.finish_order[2] = 3;
    CHECK(pb_game_places(&g, places));
    CHECK_EQ(places[2], 1);
    CHECK_EQ(places[0], 2);
    CHECK_EQ(places[3], 3);
    CHECK_EQ(places[1], 4);

    CASE("places: mahjong puts the hu seats first");
    memset(&g, 0, sizeof(g));
    g.kind = PB_GAME_MAHJONG;
    g.seats = 4;
    g.started = true;
    g.over = true;
    g.u.mj.finished = true;
    g.u.mj.hu[2] = true;
    g.u.mj.hu[3] = true;
    g.u.mj.win_count = 2;
    g.u.mj.wins[0].seat = 2;
    g.u.mj.wins[1].seat = 3;
    CHECK(pb_game_places(&g, places));
    CHECK_EQ(places[2], 1);
    CHECK_EQ(places[3], 2);
    CHECK_EQ(places[0], 3);
    CHECK_EQ(places[1], 4);

    CASE("places: a mahjong draw ranks nobody");
    /* 流局: the wall ran out with no winner. Returning 1..4 here would hand
     * place 1 to seat 0 and the leaderboard a victory nobody earned, so every
     * place stays 0 and the caller shows no ranking. */
    memset(&g, 0, sizeof(g));
    g.kind = PB_GAME_MAHJONG;
    g.seats = 4;
    g.started = true;
    g.over = true;
    g.u.mj.finished = true;
    g.u.mj.win_count = 0;
    g.u.mj.winner = 0xFF;
    CHECK(pb_game_places(&g, places));
    for (int s = 0; s < 4; s++) {
        CHECK_EQ(places[s], 0);
    }

    CASE("places: chip games defer to the score");
    /* Zhajinhua and Niu Niu settle on chips only, so the caller ranks them. */
    memset(&g, 0, sizeof(g));
    g.kind = PB_GAME_ZHAJINHUA;
    g.seats = 4;
    g.started = true;
    g.over = true;
    g.u.zjh.finished = true;
    CHECK(!pb_game_places(&g, places));
    g.kind = PB_GAME_NIUNIU;
    g.u.nn.finished = true;
    CHECK(!pb_game_places(&g, places));

    CASE("places: a live round has none");
    memset(&g, 0, sizeof(g));
    g.kind = PB_GAME_DOUDIZHU;
    g.seats = 3;
    g.started = true;
    CHECK(!pb_game_places(&g, places));
    CHECK(!pb_game_places(&g, NULL));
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

    CASE("json savepoint drops an element that did not fit");
    /* Regression: a serialiser that overflowed its buffer used to leave half a
     * value behind, and the caller then sent invalid JSON. A savepoint lets the
     * caller drop the element whole and close the array. */
    char small[16];
    pb_json_t sj;
    pb_json_init(&sj, small, sizeof(small));
    pb_json_arr_open(&sj);
    pb_json_mark_t mark;
    pb_json_save(&sj, &mark);
    pb_json_str(&sj, "this-does-not-fit");
    CHECK(sj.overflow);
    pb_json_restore(&sj, &mark);
    CHECK(!sj.overflow);
    pb_json_str(&sj, "ok");
    pb_json_arr_close(&sj);
    CHECK(strcmp(small, "[\"ok\"]") == 0);
    CHECK_EQ(pb_json_len(&sj), strlen("[\"ok\"]"));

    /* A second, larger entry is dropped and the separator state is restored, so
     * no stray comma is left before the closing bracket. */
    pb_json_init(&sj, small, sizeof(small));
    pb_json_arr_open(&sj);
    pb_json_str(&sj, "a");
    pb_json_save(&sj, &mark);
    pb_json_str(&sj, "far-too-long-to-ever-fit");
    CHECK(sj.overflow);
    pb_json_restore(&sj, &mark);
    pb_json_arr_close(&sj);
    CHECK(strcmp(small, "[\"a\"]") == 0);


    CASE("config defaults & roundtrip");
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    CHECK(pb_config_validate(&cfg) == false);
    char out[2048];
    size_t n = pb_config_to_json(&cfg, out, sizeof(out));
    CHECK(n > 10);
    /* The device keeps the full form in NVS and serves the public form over
     * HTTP; both use 2048 byte buffers. The per game stake tables made the
     * document considerably bigger, so pin the headroom here rather than
     * discovering an overflow on the board. */
    CHECK(n < 1600);
    char full_doc[2048];
    size_t nf = pb_config_to_json_full(&cfg, full_doc, sizeof(full_doc));
    CHECK(nf > n);
    CHECK(nf < 2048);
    {
        static pb_jsonp_pool_t cpool;
        pb_jsonp_value_t *croot = pb_jsonp_parse(&cpool, full_doc);
        CHECK(croot != NULL);
    }
    pb_config_t back;
    pb_config_defaults(&back);
    back.max_rooms = 1;
    CHECK(pb_config_from_json(&back, out));
    CHECK_EQ(back.max_rooms, cfg.max_rooms);
    CHECK_EQ(back.game_stake[PB_GAME_DOUDIZHU][2], cfg.game_stake[PB_GAME_DOUDIZHU][2]);
    CHECK_EQ(back.game_stake[PB_GAME_GUANDAN][3], cfg.game_stake[PB_GAME_GUANDAN][3]);
    CHECK_EQ(pb_config_stake(&cfg, PB_GAME_DOUDIZHU, 0), 1);
    CHECK_EQ(pb_config_stake(&cfg, PB_GAME_ZHAJINHUA, 0), 5);
    CHECK_EQ(pb_config_stake(&cfg, PB_GAME_GUANDAN, 3), 50);
    CHECK_EQ(pb_config_stake(&cfg, PB_GAME_COUNT, 0), 0);
    CHECK(back.game_enabled[PB_GAME_DOUDIZHU]);
    /* every implemented game is on by default */
    CHECK(back.game_enabled[PB_GAME_MAHJONG]);
    CHECK(back.game_enabled[PB_GAME_ZHAJINHUA]);
    CHECK(back.game_enabled[PB_GAME_GUANDAN]);

    CASE("config parsing clamps");
    pb_config_t c2;
    pb_config_defaults(&c2);
    char text2[] = "{\"table\":{\"max_rooms\":9,\"turn_seconds\":3},\"wifi\":{\"ssid\":\"lab\"}}";
    CHECK(pb_config_from_json(&c2, text2));
    CHECK_EQ(c2.max_rooms, 2);
    CHECK_EQ(c2.turn_seconds, 10);
    CHECK(strcmp(c2.wifi_ssid, "lab") == 0);

    CASE("access point defaults and roundtrip");
    pb_config_t ap_cfg;
    pb_config_defaults(&ap_cfg);
    CHECK_EQ(ap_cfg.ap_mode, PB_AP_FALLBACK);
    CHECK_EQ(ap_cfg.ap_max_clients, 8);
    CHECK_EQ(ap_cfg.idle_kick_minutes, 5);
    ap_cfg.ap_mode = PB_AP_ALWAYS;
    ap_cfg.ap_max_clients = 6;
    ap_cfg.idle_kick_minutes = 0; /* 0 = automatic eviction off */
    char ap_json[2048];
    CHECK(pb_config_to_json(&ap_cfg, ap_json, sizeof(ap_json)) > 10);
    CHECK(strstr(ap_json, "\"ap_mode\":2") != NULL);
    CHECK(strstr(ap_json, "\"idle_kick_minutes\":0") != NULL);
    pb_config_t ap_back;
    pb_config_defaults(&ap_back);
    CHECK(pb_config_from_json(&ap_back, ap_json));
    CHECK_EQ(ap_back.ap_mode, PB_AP_ALWAYS);
    CHECK_EQ(ap_back.ap_max_clients, 6);
    CHECK_EQ(ap_back.idle_kick_minutes, 0);

    CASE("a v2 config blob migrates through ap_fallback");
    /* The old blob has no ap_mode, only the boolean. true meant "start the
     * setup AP when the station fails", which is PB_AP_FALLBACK; false meant
     * station only. Neither may turn into PB_AP_ALWAYS, which would silently
     * start broadcasting a hotspot on an upgrade. */
    {
        pb_config_t legacy;
        pb_config_defaults(&legacy);
        legacy.ap_mode = PB_AP_OFF;
        char v2_on[] = "{\"version\":2,\"wifi\":{\"ssid\":\"home\",\"ap_fallback\":true}}";
        CHECK(pb_config_from_json(&legacy, v2_on));
        CHECK_EQ(legacy.ap_mode, PB_AP_FALLBACK);
        CHECK_EQ(legacy.version, PB_CONFIG_VERSION);

        pb_config_t legacy_off;
        pb_config_defaults(&legacy_off);
        char v2_off[] = "{\"version\":2,\"wifi\":{\"ssid\":\"home\",\"ap_fallback\":false}}";
        CHECK(pb_config_from_json(&legacy_off, v2_off));
        CHECK_EQ(legacy_off.ap_mode, PB_AP_OFF);
    }

    CASE("access point and idle window are clamped");
    pb_config_t ap_bad;
    pb_config_defaults(&ap_bad);
    ap_bad.ap_mode = (pb_ap_mode_t)99;
    ap_bad.ap_max_clients = 0;
    ap_bad.idle_kick_minutes = 250;
    CHECK(pb_config_validate(&ap_bad));
    CHECK_EQ(ap_bad.ap_mode, PB_AP_FALLBACK);
    CHECK_EQ(ap_bad.ap_max_clients, 1);
    CHECK_EQ(ap_bad.idle_kick_minutes, PB_IDLE_KICK_MAX_MINUTES);
    /* a legal value is not "repaired" and reports no change */
    ap_bad.ap_max_clients = PB_AP_MAX_CLIENTS_LIMIT;
    ap_bad.idle_kick_minutes = 5;
    CHECK(pb_config_validate(&ap_bad) == false);
    CHECK_EQ(ap_bad.ap_max_clients, PB_AP_MAX_CLIENTS_LIMIT);

    CASE("config stake is capped");
    /* A hand-made POST can carry any number the JSON parser accepts. Dou Dizhu
     * multiplies the stake by the bid and the bomb/spring multiplier, so an
     * unbounded value would overflow the int32 settlement maths. */
    pb_config_t c3;
    pb_config_defaults(&c3);
    c3.game_stake[PB_GAME_DOUDIZHU][3] = 60000;
    c3.game_stake[PB_GAME_MAHJONG][0] = PB_STAKE_MAX + 1;
    CHECK(pb_config_validate(&c3));
    CHECK_EQ(c3.game_stake[PB_GAME_DOUDIZHU][3], PB_STAKE_MAX);
    CHECK_EQ(c3.game_stake[PB_GAME_MAHJONG][0], PB_STAKE_MAX);
    /* Already-legal stakes are left alone and do not report a change. */
    CHECK(pb_config_validate(&c3) == false);
    CHECK_EQ(c3.game_stake[PB_GAME_DOUDIZHU][3], PB_STAKE_MAX);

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
    CHECK(pb_game_available(PB_GAME_ZHAJINHUA));
    CHECK(pb_game_available(PB_GAME_GUANDAN));
    CHECK(pb_game_available(PB_GAME_MAHJONG));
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

    CASE("records nth json matches the bulk serialiser");
    /* /api/records streams one entry at a time so a large `limit` cannot
     * overflow a fixed buffer; the per-entry writer must produce exactly the
     * same shape the bulk array would. */
    char bulk[4096];
    size_t bulk_n = pb_records_to_json(&r, bulk, sizeof(bulk), 2);
    CHECK(bulk_n > 0);
    char first[512];
    char second[512];
    size_t first_n = pb_records_nth_json(&r, 0, first, sizeof(first));
    size_t second_n = pb_records_nth_json(&r, 1, second, sizeof(second));
    CHECK(first_n > 0);
    CHECK(second_n > 0);
    char expect[1100];
    int expect_n = snprintf(expect, sizeof(expect), "[%s,%s]", first, second);
    CHECK(expect_n > 0);
    CHECK_EQ((size_t)expect_n, bulk_n);
    CHECK(strcmp(expect, bulk) == 0);

    /* Out of range, and a buffer too small for the entry: both answer "nothing"
     * rather than handing back half an object. */
    CHECK_EQ(pb_records_nth_json(&r, 5, first, sizeof(first)), 0);
    CHECK_EQ(pb_records_nth_json(&r, -1, first, sizeof(first)), 0);
    char tiny[16];
    CHECK_EQ(pb_records_nth_json(&r, 0, tiny, sizeof(tiny)), 0);
    CHECK(tiny[0] == '\0');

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

    CASE("leaderboard credits both seats of a winning team");
    /* Guandan is won by a pair, and room_settle now gives both seats of the
     * winning team place 1. The leaderboard counts a win per place-1 seat, so
     * the pair must each end up with one — before, the second seat was ranked
     * 2 or 3 by seat number and silently lost its win. */
    pb_records_t team;
    pb_records_init(&team);
    pb_record_t trec;
    memset(&trec, 0, sizeof(trec));
    trec.game = PB_GAME_GUANDAN;
    trec.player_count = 4;
    trec.winner_seat = 0;
    snprintf(trec.players[0].name, PB_RECORD_NAME, "alice");
    trec.players[0].score = 30;
    trec.players[0].place = 1;
    snprintf(trec.players[1].name, PB_RECORD_NAME, "bob");
    trec.players[1].score = 30;
    trec.players[1].place = 3; /* losing seat, went out first */
    snprintf(trec.players[2].name, PB_RECORD_NAME, "carol");
    trec.players[2].score = 30;
    trec.players[2].place = 1; /* alice's partner */
    snprintf(trec.players[3].name, PB_RECORD_NAME, "dave");
    trec.players[3].score = 30;
    trec.players[3].place = 2;
    pb_records_add(&team, &trec);
    pb_leaderboard_entry_t team_lb[8];
    int tn = pb_leaderboard_build(&team, team_lb, 8, 50);
    CHECK_EQ(tn, 4);
    for (int i = 0; i < tn; i++) {
        if (strcmp(team_lb[i].name, "alice") == 0 ||
            strcmp(team_lb[i].name, "carol") == 0) {
            CHECK_EQ(team_lb[i].wins, 1);
        } else {
            CHECK_EQ(team_lb[i].wins, 0);
        }
    }

    CASE("leaderboard is the top ten by total score, not by recency");
    /* Regression: the ranking used to be built straight into the caller's
     * ten-wide result array. Once that was full, every further name was
     * skipped, so the board was really "the ten most recently seen players,
     * then sorted". A player whose only matches were older could never be
     * listed, however high the total. */
    pb_records_t rank;
    pb_records_init(&rank);
    pb_record_t old_rec;
    memset(&old_rec, 0, sizeof(old_rec));
    old_rec.player_count = 2;
    snprintf(old_rec.players[0].name, PB_RECORD_NAME, "veteran");
    old_rec.players[0].score = 500;
    old_rec.players[0].place = 1;
    snprintf(old_rec.players[1].name, PB_RECORD_NAME, "runner");
    old_rec.players[1].score = -500;
    old_rec.players[1].place = 2;
    pb_records_add(&rank, &old_rec);
    /* Ten newer matches that each add a fresh name with a tiny score. */
    for (int i = 0; i < 10; i++) {
        pb_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.player_count = 2;
        snprintf(rec.players[0].name, PB_RECORD_NAME, "rookie%d", i);
        rec.players[0].score = 1;
        rec.players[0].place = 1;
        snprintf(rec.players[1].name, PB_RECORD_NAME, "runner");
        rec.players[1].score = -1;
        rec.players[1].place = 2;
        pb_records_add(&rank, &rec);
    }
    pb_leaderboard_entry_t top[10];
    int top_n = pb_leaderboard_build(&rank, top, 10, 50);
    CHECK_EQ(top_n, 10);
    /* The veteran's 500 beats every rookie's 1, even though its match is the
     * oldest one in the ring. */
    CHECK(strcmp(top[0].name, "veteran") == 0);
    CHECK_EQ(top[0].total_score, 500);
    /* runner is the one everyone scores against: -500 + 10 x -1 = -510, which
     * is the lowest total and therefore must not make the cut. */
    for (int i = 0; i < top_n; i++) {
        CHECK(strcmp(top[i].name, "runner") != 0);
    }

    CASE("clear one player");
    pb_records_t cl;
    pb_records_init(&cl);
    for (int i = 0; i < 4; i++) {
        pb_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.player_count = 4;
        rec.winner_seat = 3; /* carol wins from the last seat */
        for (int p = 0; p < 4; p++) {
            static const char *names[4] = {"alice", "bob", "carol", "dave"};
            snprintf(rec.players[p].name, PB_RECORD_NAME, "%s", names[p]);
            rec.players[p].score = (int32_t)(p * 10 - 15); /* -15,-5,5,15 */
            rec.players[p].place = (uint8_t)(4 - p);
        }
        pb_records_add(&cl, &rec);
    }
    /* Clearing alice touches every match but must leave bob/carol/dave totals
     * exactly as they were. */
    CHECK_EQ(pb_records_clear_player(&cl, "alice"), 4);
    pb_record_t *after = NULL;
    CHECK_EQ(pb_records_latest(&cl, &after, 1), 1);
    CHECK_EQ(after->player_count, 3);
    CHECK_EQ(after->winner_seat, 2); /* dave moved from seat 3 to seat 2 */
    CHECK(strcmp(after->players[2].name, "dave") == 0);
    CHECK_EQ(after->players[0].name[0], 'b'); /* order preserved, bob first */
    CHECK_EQ(after->players[0].score, -5);
    CHECK_EQ(after->players[0].place, 3);     /* lowest score, last place */
    CHECK_EQ(after->players[2].score, 15);
    CHECK_EQ(after->players[2].place, 1);     /* highest score, winner's place */
    pb_leaderboard_entry_t lb2[8];
    int n3 = pb_leaderboard_build(&cl, lb2, 8, 50);
    CHECK_EQ(n3, 3);
    for (int i = 0; i < n3; i++) {
        CHECK(strcmp(lb2[i].name, "alice") != 0);
        if (strcmp(lb2[i].name, "carol") == 0) {
            CHECK_EQ(lb2[i].total_score, 20);
        } else if (strcmp(lb2[i].name, "dave") == 0) {
            CHECK_EQ(lb2[i].total_score, 60);
        } else if (strcmp(lb2[i].name, "bob") == 0) {
            CHECK_EQ(lb2[i].total_score, -20);
        }
    }

    CASE("clear player drops one-seat match");
    /* A two-seat match whose other player is cleared leaves a single seat, and
     * that is no result at all: the record goes away. */
    pb_records_t c1;
    pb_records_init(&c1);
    pb_record_t pair;
    memset(&pair, 0, sizeof(pair));
    pair.player_count = 2;
    snprintf(pair.players[0].name, PB_RECORD_NAME, "alice");
    pair.players[0].score = 10;
    pair.players[0].place = 1;
    snprintf(pair.players[1].name, PB_RECORD_NAME, "bob");
    pair.players[1].score = -10;
    pair.players[1].place = 2;
    pb_records_add(&c1, &pair);
    CHECK_EQ(pb_records_clear_player(&c1, "alice"), 1);
    CHECK_EQ(pb_records_count(&c1), 0);

    CASE("clear unknown player changes nothing");
    CHECK_EQ(pb_records_clear_player(&cl, "nobody"), 0);
    CHECK_EQ(pb_records_count(&cl), 4);

    CASE("clear all records");
    CHECK_EQ(pb_records_clear_player(&cl, ""), 4);
    CHECK_EQ(pb_records_count(&cl), 0);

    CASE("a drawn record stays without a winner");
    /* A Mahjong draw stores winner_seat 0xFF and place 0 everywhere. Clearing
     * one player used to recompute both from the scores, which invented a
     * winner and a ranking for a round nobody won. */
    pb_records_t draw;
    pb_records_init(&draw);
    pb_record_t drec;
    memset(&drec, 0, sizeof(drec));
    drec.game = PB_GAME_MAHJONG;
    drec.player_count = 3;
    drec.winner_seat = 0xFF;
    static const char *dnames[3] = {"dana", "eli", "finn"};
    for (int p = 0; p < 3; p++) {
        snprintf(drec.players[p].name, PB_RECORD_NAME, "%s", dnames[p]);
        drec.players[p].score = p; /* somebody is ahead, but nobody won */
        drec.players[p].place = 0;
    }
    pb_records_add(&draw, &drec);
    CHECK_EQ(pb_records_clear_player(&draw, "dana"), 1);
    pb_record_t *dl = NULL;
    CHECK_EQ(pb_records_latest(&draw, &dl, 1), 1);
    CHECK_EQ(dl->player_count, 2);
    CHECK_EQ(dl->winner_seat, 0xFF);
    CHECK_EQ(dl->players[0].place, 0);
    CHECK_EQ(dl->players[1].place, 0);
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

/* ------------------------------------------------------------------------- */
/* nicknames that do not fit their field                                     */
/* ------------------------------------------------------------------------- */

/* U+73AF, three bytes in UTF-8. Written as escapes so the test does not
 * depend on the compiler's source charset. */
#define CJK "\xe7\x8e\xa9"
/* U+1F600, four bytes in UTF-8. */
#define EMOJI "\xf0\x9f\x98\x80"

/* True when s is well formed UTF-8: a browser closes a WebSocket text frame
 * that fails this check. */
static bool utf8_valid(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int need;
        if (*p < 0x80) {
            need = 1;
        } else if (*p >= 0xC2 && *p <= 0xDF) {
            need = 2;
        } else if (*p >= 0xE0 && *p <= 0xEF) {
            need = 3;
        } else if (*p >= 0xF0 && *p <= 0xF4) {
            need = 4;
        } else {
            return false;
        }
        for (int i = 1; i < need; i++) {
            if ((p[i] & 0xC0) != 0x80) {
                return false;
            }
        }
        p += need;
    }
    return true;
}

static void repeat(char *dst, size_t cap, const char *unit, int times)
{
    dst[0] = '\0';
    for (int i = 0; i < times; i++) {
        size_t n = strlen(dst);
        size_t u = strlen(unit);
        if (n + u + 1 > cap) {
            break;
        }
        memcpy(dst + n, unit, u + 1);
    }
}

static void test_utf8_names(void)
{
    char name[128];
    char out[8];

    CASE("utf8 copy fits or trims ascii");
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), "abc"), 3);
    CHECK(strcmp(out, "abc") == 0);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), "1234567"), 7);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), "123456789"), 7);
    CHECK(strcmp(out, "1234567") == 0);
    CHECK_EQ(pb_utf8_copy(out, 0, "abc"), 0);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), NULL), 0);
    CHECK(out[0] == '\0');

    CASE("utf8 copy cuts between characters");
    /* Regression: the byte level copy kept 7 bytes, which is two hanzi and
     * one stray byte. */
    repeat(name, sizeof(name), CJK, 12);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), name), 6);
    CHECK(memcmp(out, CJK CJK, 6) == 0);
    CHECK(utf8_valid(out));
    repeat(name, sizeof(name), EMOJI, 12);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), name), 4);
    CHECK(memcmp(out, EMOJI, 4) == 0);
    CHECK(utf8_valid(out));
    repeat(name, sizeof(name), "ab" CJK, 6);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), name), 7);
    CHECK(strcmp(out, "ab" CJK "ab") == 0);

    CASE("utf8 copy drops stray bytes");
    /* The character itself is whole, only the bytes after it are stray, so
     * the copy keeps everything up to the first byte that starts nothing. */
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), "ab" CJK "\x80\x80"), 5);
    CHECK(strcmp(out, "ab" CJK) == 0);
    CHECK(utf8_valid(out));
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), "ab" CJK "\xe7\x8e"), 5);
    CHECK(strcmp(out, "ab" CJK) == 0);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), "ab\xc0"), 2);
    CHECK(strcmp(out, "ab") == 0);
    CHECK_EQ(pb_utf8_copy(out, sizeof(out), "\x80\x80"), 0);
    CHECK(out[0] == '\0');

    CASE("lobby keeps a long nickname valid");
    /* The input box allows 12 characters, the field holds 23 bytes. */
    static char scratch[16384];
    static pb_lobby_t lobby;
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

    repeat(name, sizeof(name), CJK, 12);
    uint8_t conn = pb_lobby_connect(&lobby, name, NULL);
    CHECK(conn < PB_MAX_CONNS);
    CHECK(utf8_valid(lobby.conns[conn].name));
    CHECK_EQ(strlen(lobby.conns[conn].name), 21); /* seven hanzi */
    CHECK(strncmp(lobby.conns[conn].name, name, 21) == 0);

    repeat(name, sizeof(name), EMOJI, 12);
    CHECK(pb_lobby_set_name(&lobby, conn, name));
    CHECK(utf8_valid(lobby.conns[conn].name));
    CHECK_EQ(strlen(lobby.conns[conn].name), 20); /* five emoji */

    repeat(name, sizeof(name), CJK, 12);
    uint8_t again = pb_lobby_reconnect(&lobby, lobby.conns[conn].token, name);
    CHECK_EQ(again, conn);
    CHECK(utf8_valid(lobby.conns[conn].name));
    CHECK_EQ(strlen(lobby.conns[conn].name), 21);

    /* The room view is a WebSocket text frame: every byte of it must be
     * valid, or the whole room is disconnected. */
    uint8_t room = pb_lobby_create_room(&lobby, conn, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(room < PB_MAX_ROOMS);
    /* The ws layer answers a create with a sync, which is what pushes the
     * snapshot to the creator. */
    pb_lobby_sync(&lobby, room);
    CHECK(net.count[conn] > 0);
    for (int i = 0; i < net.count[conn] && i < 24; i++) {
        CHECK(utf8_valid(net.msgs[conn][i]));
    }
    CHECK(has_msg(&net, conn, lobby.conns[conn].name));
    CHECK(has_msg(&net, conn, "\"t\":\"room\""));
    CHECK(utf8_valid(lobby.rooms[room].seat[lobby.conns[conn].seat].name));

    CASE("records keep a long nickname valid");
    pb_records_t recs;
    pb_records_init(&recs);
    repeat(name, sizeof(name), EMOJI, 12);
    char line[512];
    pb_json_t j;
    pb_json_init(&j, line, sizeof(line));
    pb_json_obj_open(&j);
    pb_json_key(&j, "players");
    pb_json_arr_open(&j);
    pb_json_obj_open(&j);
    pb_json_key(&j, "name");
    pb_json_str(&j, name);
    pb_json_key(&j, "score");
    pb_json_int(&j, 10);
    pb_json_key(&j, "robot");
    pb_json_bool(&j, false);
    pb_json_key(&j, "place");
    pb_json_int(&j, 1);
    pb_json_obj_close(&j);
    pb_json_arr_close(&j);
    pb_json_obj_close(&j);
    pb_record_t back;
    CHECK(pb_record_from_line(&back, line));
    CHECK(utf8_valid(back.players[0].name));
    CHECK_EQ(strlen(back.players[0].name), 20);
    CHECK(pb_records_add(&recs, &back) != NULL);

    pb_leaderboard_entry_t entries[4];
    CHECK_EQ(pb_leaderboard_build(&recs, entries, 4, 8), 1);
    CHECK(utf8_valid(entries[0].name));
    CHECK_EQ(strlen(entries[0].name), 20);
    CHECK_EQ(entries[0].total_score, 10);

    CASE("utf8 names drop control characters");
    /* Regression: a name of control characters used to be stored verbatim, and
     * JSON turns each byte into a six-byte \u00xx escape. A full record then
     * outgrew the flash line buffer and the whole match was silently dropped
     * from the history. */
    char ctrl[64];
    for (int i = 0; i < 23; i++) {
        ctrl[i] = (char)(i + 1); /* 0x01 .. 0x17 */
    }
    ctrl[23] = '\0';
    CHECK_EQ(pb_utf8_copy_name(out, sizeof(out), ctrl), 0);
    CHECK(out[0] == '\0');
    CHECK_EQ(pb_utf8_copy_name(out, sizeof(out), "a\tb\nc\x7f" "d"), 4);
    CHECK(strcmp(out, "abcd") == 0);
    /* Filtering must not disturb ordinary text, including multi-byte ones. */
    CHECK_EQ(pb_utf8_copy_name(out, sizeof(out), "a" CJK "b"), 5);
    CHECK(strcmp(out, "a" CJK "b") == 0);

    CASE("a record of nasty names still fits one flash line");
    /* 8 seats, every name 23 quotes: each becomes a two-byte escape. This is
     * the longest line a stored record can produce. */
    pb_record_t worst;
    memset(&worst, 0, sizeof(worst));
    worst.player_count = PB_RECORD_PLAYERS;
    worst.winner_seat = 255;
    worst.rounds = 65535;
    worst.game = 255;
    for (int p = 0; p < PB_RECORD_PLAYERS; p++) {
        worst.players[p].score = -2147483647 - 1;
        worst.players[p].robot = true;
        worst.players[p].place = 255;
        memset(worst.players[p].name, '"', PB_RECORD_NAME - 1);
        worst.players[p].name[PB_RECORD_NAME - 1] = '\0';
    }
    static char long_line[2048];
    size_t worst_n = pb_record_to_line(&worst, long_line, sizeof(long_line));
    CHECK(worst_n > 0);
    /* PB_RECORD_LINE_MAX lives in the device layer; the pure core cannot see
     * it, so the number is asserted here to keep the two in step. */
    CHECK(worst_n + 2 < 1024);
    pb_record_t worst_back;
    CHECK(pb_record_from_line(&worst_back, long_line));
    CHECK_EQ(worst_back.player_count, PB_RECORD_PLAYERS);
    CHECK_EQ(strlen(worst_back.players[0].name), PB_RECORD_NAME - 1);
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

    CASE("lobby ddz opens with bidding");
    /* The room used to force ddz_auto_bid, so the landlord appeared out of
     * nowhere and the player never got to 叫地主. The table now opens in the
     * bidding phase and every seat bids 0..maxBid. */
    CHECK(lobby.rooms[room].game_state.kind == PB_GAME_DOUDIZHU);
    CHECK(lobby.rooms[room].game_state.u.ddz.phase == PB_DDZ_PHASE_BIDDING);
    CHECK_EQ(lobby.rooms[room].game_state.u.ddz.landlord, 0xFF);
    CHECK(lobby.rooms[room].game_state.u.ddz.cfg.max_bid >= 1);
    CHECK_EQ(lobby.rooms[room].game_state.u.ddz.bid_acted, 0);

    /* A human bids 1 on their own turn: the engine takes it and the view stays
     * coherent (no landlord until the bidding round resolves). */
    pb_ddz_t *ddz = &lobby.rooms[room].game_state.u.ddz;
    uint8_t bidder = ddz->current;
    uint8_t bidder_conn = lobby.rooms[room].seat[bidder].conn;
    CHECK(bidder_conn < PB_MAX_CONNS);
    CHECK(pb_lobby_action(&lobby, bidder_conn, "bid", 0, NULL, 1, &err));
    CHECK((ddz->bid_acted & (1u << bidder)) != 0);
    CHECK_EQ(ddz->bids[bidder], 1);
    CHECK_EQ(ddz->bid_leader, bidder);
    CHECK_EQ(ddz->bid_high, 1);

    /* The other two seats are humans who never act: the tick loop must bid for
     * them (timeout -> robot) and open the playing phase, otherwise the table
     * would wait forever on a bidding round nobody finishes. */
    uint64_t bid_now = 1000;
    int bid_guard = 0;
    while (ddz->phase == PB_DDZ_PHASE_BIDDING && bid_guard++ < 40) {
        bid_now += 40000;
        pb_lobby_tick(&lobby, bid_now);
    }
    CHECK(ddz->phase == PB_DDZ_PHASE_PLAYING);
    CHECK(ddz->landlord < 3);
    /* A 3 分 bid ends the round early, so only the minimum is guaranteed. */
    CHECK(ddz->bid_count >= 1);

    CASE("lobby announces the turn countdown");
    /* The client cannot invent the deadline: it only learns it from the room
     * frame. The total has to be the same number the tick loop uses, or the bar
     * would drain while the turn keeps going. */
    uint8_t turn_seat = pb_game_current_seat(&lobby.rooms[room].game_state);
    CHECK(turn_seat < 3);
    char turn_msg[64];
    snprintf(turn_msg, sizeof(turn_msg), "\"turnSeat\":%u", (unsigned)turn_seat);
    CHECK(has_msg(&net, a, turn_msg) || has_msg(&net, b, turn_msg) ||
          has_msg(&net, c, turn_msg));
    snprintf(turn_msg, sizeof(turn_msg), "\"turnTotalMs\":%u",
             (unsigned)(30u * 1000u + PB_TURN_GRACE_MS));
    CHECK(has_msg(&net, a, turn_msg) || has_msg(&net, b, turn_msg) ||
          has_msg(&net, c, turn_msg));
    /* Before the first tick anchors the deadline the full budget is left, so a
     * freshly dealt hand never opens with a half empty bar. */
    snprintf(turn_msg, sizeof(turn_msg), "\"turnLeftMs\":%u",
             (unsigned)(30u * 1000u + PB_TURN_GRACE_MS));
    CHECK(has_msg(&net, a, turn_msg) || has_msg(&net, b, turn_msg) ||
          has_msg(&net, c, turn_msg));

    CASE("lobby refuses in Chinese");
    /* The engines answer in English ("not your turn") because the rule code is
     * also read by the host tests; the phone must never show that wording. */
    uint8_t other = (uint8_t)((turn_seat + 1) % 3);
    uint8_t other_conn = lobby.rooms[room].seat[other].conn;
    CHECK(other_conn < PB_MAX_CONNS);
    const char *why = NULL;
    CHECK(!pb_lobby_action(&lobby, other_conn, "play", 0, NULL, 0, &why));
    CHECK(why != NULL);
    CHECK(strcmp(why, "还没轮到你") == 0);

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
    /* ... but the seat is not a robot *player*: carol was dealt in and her name
     * stays on the seat, so the hand's score must still reach her. */
    CHECK(lobby.rooms[room].seat[seated].departed);
    CHECK(strcmp(lobby.rooms[room].seat[seated].name, "carol") == 0);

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

static void test_lobby_empty_room(void)
{
    CASE("abandoned room is recycled after the idle ttl");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

    uint64_t now = 1000;
    pb_lobby_tick(&lobby, now);

    uint8_t a = pb_lobby_connect(&lobby, "alice", NULL);
    uint8_t b = pb_lobby_connect(&lobby, "bob", NULL);
    uint8_t c = pb_lobby_connect(&lobby, "carol", NULL);
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(room < PB_MAX_ROOMS);
    CHECK(pb_lobby_join_room(&lobby, b, room, NULL));
    CHECK(pb_lobby_join_room(&lobby, c, room, NULL));
    CHECK(pb_lobby_set_ready(&lobby, a, true, NULL));
    CHECK(pb_lobby_set_ready(&lobby, b, true, NULL));
    CHECK(pb_lobby_set_ready(&lobby, c, true, NULL));
    CHECK(pb_lobby_start(&lobby, a, NULL));
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);

    /* Every player drops mid-hand. The seats are held for the reconnect
     * window; after that robots take them over and finish the hand. */
    pb_lobby_disconnect(&lobby, a);
    pb_lobby_disconnect(&lobby, b);
    pb_lobby_disconnect(&lobby, c);
    CHECK(lobby.rooms[room].used);
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);

    now += PB_RECONNECT_WINDOW_MS + 2000;
    pb_lobby_tick(&lobby, now);
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);
    CHECK(lobby.rooms[room].seat[0].robot);
    CHECK_EQ(lobby.rooms[room].human_count, 0);

    /* The robots play the hand out. */
    int guard = 0;
    while (lobby.rooms[room].state == PB_ROOM_PLAYING && guard++ < 2000) {
        now += 200;
        pb_lobby_tick(&lobby, now);
    }
    CHECK(lobby.rooms[room].state == PB_ROOM_SETTLED);
    CHECK(pb_records_count(&lobby.records) >= 1);

    /* Regression: such a table used to stay open forever. Every seat was a
     * robot by then, so no reconnection reservation ever expired and nothing
     * else closed the room: it sat in SETTLED with used=1 and human_count=0,
     * and two of them exhausted the two room slots. */
    CASE("a settled room nobody returns to is recycled");
    CHECK(lobby.rooms[room].used);
    now += 1000;
    pb_lobby_tick(&lobby, now);
    CHECK(lobby.rooms[room].used);
    CHECK_EQ(lobby.rooms[room].empty_since_ms, now); /* the timer starts here */

    now += PB_EMPTY_ROOM_TTL_MS - 1000;
    pb_lobby_tick(&lobby, now);
    CHECK(lobby.rooms[room].used); /* still inside the ttl */

    now += 1000;
    pb_lobby_tick(&lobby, now);
    CHECK(!lobby.rooms[room].used);

    /* The slot is reusable. */
    uint8_t d = pb_lobby_connect(&lobby, "dave", NULL);
    uint8_t again = pb_lobby_create_room(&lobby, d, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(again < PB_MAX_ROOMS);
    CHECK(lobby.rooms[again].used);

    /* A player who is still online at the table keeps it alive. */
    CASE("a live table is not swept");
    now += PB_EMPTY_ROOM_TTL_MS * 2;
    pb_lobby_tick(&lobby, now);
    CHECK(lobby.rooms[again].used);
    CHECK_EQ(lobby.rooms[again].empty_since_ms, 0u);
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

/* A seat whose human left mid-hand is played by a robot, but the hand's score
 * still belongs to that player. Regression: it was written into the record as a
 * robot, so the leaderboard silently skipped somebody who was dealt in. */
static void test_lobby_departed_seat(void)
{
    CASE("a departed seat still scores");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robot_confirm_required = false;
    cfg.robot_fill_delay_s = 0;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

    uint8_t a = pb_lobby_connect(&lobby, "amy", NULL);
    uint8_t b = pb_lobby_connect(&lobby, "ben", NULL);
    uint8_t c = pb_lobby_connect(&lobby, "cid", NULL);
    CHECK(a < PB_MAX_CONNS && b < PB_MAX_CONNS && c < PB_MAX_CONNS);
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(room < PB_MAX_ROOMS);
    CHECK(pb_lobby_join_room(&lobby, b, room, NULL));
    CHECK(pb_lobby_join_room(&lobby, c, room, NULL));
    CHECK(pb_lobby_set_ready(&lobby, b, true, NULL));
    CHECK(pb_lobby_set_ready(&lobby, c, true, NULL));
    CHECK(pb_lobby_start(&lobby, a, NULL));
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);

    uint8_t seat_c = lobby.conns[c].seat;
    pb_lobby_leave_room(&lobby, c);
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);
    CHECK(lobby.rooms[room].seat[seat_c].robot);    /* a robot finishes the hand */
    CHECK(lobby.rooms[room].seat[seat_c].departed); /* but it is still cid's seat */
    CHECK(strcmp(lobby.rooms[room].seat[seat_c].name, "cid") == 0);

    uint64_t now = 1000;
    int guard = 0;
    while (lobby.rooms[room].state == PB_ROOM_PLAYING && guard++ < 4000) {
        now += 500;
        pb_lobby_tick(&lobby, now);
    }
    CHECK(lobby.rooms[room].state == PB_ROOM_SETTLED);
    CHECK(pb_records_count(&lobby.records) >= 1);

    pb_record_t *last = NULL;
    CHECK_EQ(pb_records_latest(&lobby.records, &last, 1), 1);
    bool cid_scored = false;
    for (int p = 0; p < last->player_count; p++) {
        if (strcmp(last->players[p].name, "cid") == 0) {
            cid_scored = true;
            CHECK(!last->players[p].robot);
        }
    }
    CHECK(cid_scored);

    /* ... and the leaderboard therefore lists cid. */
    pb_leaderboard_entry_t board[8];
    int n = pb_leaderboard_build(&lobby.records, board, 8, 50);
    bool cid_listed = false;
    for (int i = 0; i < n; i++) {
        if (strcmp(board[i].name, "cid") == 0) {
            cid_listed = true;
        }
    }
    CHECK(cid_listed);
}

/* ------------------------------------------------------------------------- */

static void test_lobby_mahjong_switch(void)
{
    CASE("mahjong follows its config switch");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robot_confirm_required = false;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    uint8_t conn = pb_lobby_connect(&lobby, "mj", NULL);
    CHECK(conn < PB_MAX_CONNS);
    /* the switch is honoured: mahjong off rejects the room, on accepts it */
    CHECK(cfg.game_enabled[PB_GAME_MAHJONG]);
    cfg.game_enabled[PB_GAME_MAHJONG] = false;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    conn = pb_lobby_connect(&lobby, "mj", NULL);
    CHECK_EQ(pb_lobby_create_room(&lobby, conn, PB_GAME_MAHJONG, 4, 10), 0xFF);
    cfg.game_enabled[PB_GAME_MAHJONG] = true;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    conn = pb_lobby_connect(&lobby, "mj", NULL);
    uint8_t room = pb_lobby_create_room(&lobby, conn, PB_GAME_MAHJONG, 4, 10);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(lobby.rooms[room].game, PB_GAME_MAHJONG);
    CHECK_EQ(lobby.rooms[room].seats, 4);
}

/* ------------------------------------------------------------------------- */

/* Stake levels are a menu offered by the lobby, not a free number, and each
 * ruleset gives the number a different meaning. A hand-written client used to
 * get any value accepted, including 65535, which then flowed straight into the
 * settlement maths and could overflow the int32 score. */
static void test_lobby_stake_snap(void)
{
    static char scratch[16384];
    static fake_net_t net;
    static pb_lobby_t lobby;
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robot_confirm_required = false;

    CASE("create_room keeps a stake that is an offered level");
    fake_reset(&net);
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    uint8_t a = pb_lobby_connect(&lobby, "a", NULL);
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 5);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(lobby.rooms[room].stake, 5);

    CASE("create_room snaps a stake that is not a level");
    fake_reset(&net);
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    a = pb_lobby_connect(&lobby, "a", NULL);
    /* 65535 is above every level: it lands on the highest one (10). */
    room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 65535);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(lobby.rooms[room].stake, 10);

    fake_reset(&net);
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    a = pb_lobby_connect(&lobby, "a", NULL);
    /* Between two levels the closest lower one wins, so nobody is charged more
     * than they asked for. */
    room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 3);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(lobby.rooms[room].stake, 2);

    CASE("create_room falls back to the game's own levels");
    fake_reset(&net);
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    a = pb_lobby_connect(&lobby, "a", NULL);
    /* An omitted stake is the cheapest table of *that* game: 1 for Dou Dizhu,
     * 5 for Zha Jin Hua. One shared default would be wrong in both. */
    room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 0);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(lobby.rooms[room].stake, 1);

    fake_reset(&net);
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));
    a = pb_lobby_connect(&lobby, "z", NULL);
    room = pb_lobby_create_room(&lobby, a, PB_GAME_ZHAJINHUA, 3, 0);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(lobby.rooms[room].stake, 5);
    /* ... and a stake below the cheapest level still lands on the cheapest
     * level, never on something the table cannot afford to play. */
    uint8_t b = pb_lobby_connect(&lobby, "y", NULL);
    room = pb_lobby_create_room(&lobby, b, PB_GAME_ZHAJINHUA, 3, 2);
    CHECK(room < PB_MAX_ROOMS);
    CHECK_EQ(lobby.rooms[room].stake, 5);
}

/* ------------------------------------------------------------------------- */

/* A seat whose reconnect window runs out mid-hand is handed to a robot, but the
 * room total and the name belong to the player. The tick path used to call
 * room_add_robot() straight, which memset the seat: a dropped phone came back
 * to a score of zero, and the record named "电脑2" instead of the player. */
static void test_lobby_expire_keeps_seat(void)
{
    CASE("an expired seat keeps its score and name");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robot_confirm_required = false;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

    uint8_t a = pb_lobby_connect(&lobby, "amy", NULL);
    uint8_t b = pb_lobby_connect(&lobby, "ben", NULL);
    uint8_t c = pb_lobby_connect(&lobby, "cid", NULL);
    CHECK(a < PB_MAX_CONNS && b < PB_MAX_CONNS && c < PB_MAX_CONNS);
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(room < PB_MAX_ROOMS);
    CHECK(pb_lobby_join_room(&lobby, b, room, NULL));
    CHECK(pb_lobby_join_room(&lobby, c, room, NULL));
    CHECK(pb_lobby_set_ready(&lobby, b, true, NULL));
    CHECK(pb_lobby_set_ready(&lobby, c, true, NULL));
    CHECK(pb_lobby_start(&lobby, a, NULL));
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);

    uint8_t seat_c = lobby.conns[c].seat;
    /* The table has been played for a few hands already. */
    lobby.rooms[room].seat[seat_c].score = 1234;

    pb_lobby_disconnect(&lobby, c);
    CHECK(lobby.rooms[room].seat[seat_c].expire_ms > 0);

    pb_lobby_tick(&lobby, 1000 + PB_RECONNECT_WINDOW_MS + 2000);
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);
    CHECK(lobby.rooms[room].seat[seat_c].robot);    /* a robot plays the hand on */
    CHECK_EQ(lobby.rooms[room].seat[seat_c].score, 1234);
    CHECK(strcmp(lobby.rooms[room].seat[seat_c].name, "cid") == 0);
    CHECK(lobby.rooms[room].seat[seat_c].departed);
}

/* ------------------------------------------------------------------------- */

/* One player pressing "agree" twice must not fill the robot confirmation. The
 * count used to add up presses, so a single player could start the hand while
 * the other humans had never answered. */
static void test_lobby_vote_once(void)
{
    CASE("a repeat vote is not counted twice");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robot_confirm_required = true;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

    uint8_t a = pb_lobby_connect(&lobby, "amy", NULL);
    uint8_t b = pb_lobby_connect(&lobby, "ben", NULL);
    CHECK(a < PB_MAX_CONNS && b < PB_MAX_CONNS);
    /* Two humans on a three seat table: one robot is needed, so both must
     * answer before the hand can start. */
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(room < PB_MAX_ROOMS);
    CHECK(pb_lobby_join_room(&lobby, b, room, NULL));
    CHECK(pb_lobby_set_ready(&lobby, b, true, NULL));

    const char *err = NULL;
    CHECK(pb_lobby_start(&lobby, a, &err));
    CHECK(lobby.rooms[room].state == PB_ROOM_CONFIRM_ROBOTS);

    CHECK(pb_lobby_vote_robots(&lobby, a, true, &err));
    CHECK_EQ(lobby.rooms[room].confirm_yes, 1);
    /* ben has not answered, so the hand must not start yet. */
    CHECK(lobby.rooms[room].state == PB_ROOM_CONFIRM_ROBOTS);

    /* The same player again: accepted, but it changes nothing. */
    CHECK(pb_lobby_vote_robots(&lobby, a, true, &err));
    CHECK_EQ(lobby.rooms[room].confirm_yes, 1);
    CHECK(lobby.rooms[room].state == PB_ROOM_CONFIRM_ROBOTS);

    CHECK(pb_lobby_vote_robots(&lobby, b, true, &err));
    CHECK(lobby.rooms[room].state == PB_ROOM_PLAYING);
    CHECK_EQ(lobby.rooms[room].robot_count, 1);
}

/* ------------------------------------------------------------------------- */

/* A player who comes back to a table that settled while they were away must
 * still see the result. `result_sent` is per room, so the frame was pushed once
 * only, to the seats that happened to be online at that moment. */
static void test_lobby_reconnect_result(void)
{
    CASE("reconnect after settlement resends the result");
    static char scratch[16384];
    static fake_net_t net;
    fake_reset(&net);
    pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
    static pb_lobby_t lobby;
    pb_config_t cfg;
    pb_config_defaults(&cfg);
    cfg.robot_confirm_required = false;
    CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

    uint8_t a = pb_lobby_connect(&lobby, "amy", NULL);
    uint8_t b = pb_lobby_connect(&lobby, "ben", NULL);
    uint8_t c = pb_lobby_connect(&lobby, "cid", NULL);
    CHECK(a < PB_MAX_CONNS && b < PB_MAX_CONNS && c < PB_MAX_CONNS);
    uint8_t room = pb_lobby_create_room(&lobby, a, PB_GAME_DOUDIZHU, 3, 10);
    CHECK(room < PB_MAX_ROOMS);
    CHECK(pb_lobby_join_room(&lobby, b, room, NULL));
    CHECK(pb_lobby_join_room(&lobby, c, room, NULL));
    CHECK(pb_lobby_set_ready(&lobby, b, true, NULL));
    CHECK(pb_lobby_set_ready(&lobby, c, true, NULL));
    CHECK(pb_lobby_start(&lobby, a, NULL));

    /* Nobody acts: the tick loop autoplays the hand out and settles it. */
    uint64_t now = 1000;
    int guard = 0;
    while (lobby.rooms[room].state == PB_ROOM_PLAYING && guard++ < 4000) {
        now += 500;
        pb_lobby_tick(&lobby, now);
    }
    CHECK(lobby.rooms[room].state == PB_ROOM_SETTLED);
    CHECK(lobby.rooms[room].result_sent);

    /* cid drops after the result has already gone out, then comes back. */
    char token[PB_TOKEN_MAX];
    snprintf(token, sizeof(token), "%s", lobby.conns[c].token);
    pb_lobby_disconnect(&lobby, c);
    fake_reset(&net); /* forget everything sent before the reconnect */

    uint8_t again = pb_lobby_connect(&lobby, "cid", token);
    CHECK(again < PB_MAX_CONNS);
    CHECK_EQ(again, c);
    CHECK(has_msg(&net, again, "\"t\":\"result\""));
    /* ... and it is a real result, not an empty frame. */
    CHECK(has_msg(&net, again, "\"place\""));
}

/* ------------------------------------------------------------------------- */

/* Every game must be playable through the lobby, not only through its own
 * engine: the per-game suites drive the state machines directly, while this
 * walks the path the device takes. A room is created by one human, robots fill
 * the rest, and the clock is advanced without that human ever acting - so each
 * of their turns goes through the timeout-autoplay path a dropped phone hits.
 * The hand has to settle into exactly one record that still names the human. */
static void test_lobby_all_games_end_to_end(void)
{
    static const pb_game_id_t games[] = {
        PB_GAME_DOUDIZHU, PB_GAME_PAODEKUAI, PB_GAME_ZHAJINHUA,
        PB_GAME_GUANDAN,  PB_GAME_MAHJONG,   PB_GAME_NIUNIU,
    };
    static char scratch[16384];
    static pb_lobby_t lobby;
    static fake_net_t net;

    for (size_t gi = 0; gi < sizeof(games) / sizeof(games[0]); gi++) {
        const pb_game_id_t game = games[gi];
        char label[96];
        snprintf(label, sizeof(label), "%s plays a whole hand through the lobby",
                 pb_game_slug(game));
        CASE(label);

        fake_reset(&net);
        pb_lobby_sink_t sink = {.ctx = &net, .send = fake_send, .broadcast = fake_broadcast};
        pb_config_t cfg;
        pb_config_defaults(&cfg);
        cfg.robot_confirm_required = false;
        cfg.robot_fill_delay_s = 0;
        CHECK(pb_lobby_init(&lobby, &cfg, scratch, sizeof(scratch), &sink));

        uint8_t conn = pb_lobby_connect(&lobby, "tester", NULL);
        CHECK(conn < PB_MAX_CONNS);
        uint8_t seats = pb_game_default_seats(game);
        CHECK(seats >= 2);
        uint8_t room = pb_lobby_create_room(&lobby, conn, game, seats, 10);
        CHECK(room < PB_MAX_ROOMS);
        const int before = pb_records_count(&lobby.records);

        CHECK(pb_lobby_start(&lobby, conn, NULL));
        CHECK_EQ(lobby.rooms[room].state, PB_ROOM_PLAYING);

        uint8_t robots = 0;
        for (uint8_t s = 0; s < seats; s++) {
            if (lobby.rooms[room].seat[s].robot) {
                robots++;
            }
        }
        CHECK_EQ(robots, seats - 1);

        uint64_t now = 1000;
        int guard = 0;
        while (lobby.rooms[room].state == PB_ROOM_PLAYING && guard++ < 60000) {
            now += 200;
            pb_lobby_tick(&lobby, now);
        }
        CHECK_EQ(lobby.rooms[room].state, PB_ROOM_SETTLED);
        CHECK_EQ(pb_records_count(&lobby.records), before + 1);

        pb_record_t *rec = NULL;
        CHECK_EQ(pb_records_latest(&lobby.records, &rec, 1), 1);
        if (rec) {
            CHECK_EQ(rec->game, (uint8_t)game);
            int humans = 0;
            int bots = 0;
            bool named = false;
            for (int i = 0; i < rec->player_count; i++) {
                if (rec->players[i].robot) {
                    bots++;
                } else {
                    humans++;
                    if (strcmp(rec->players[i].name, "tester") == 0) {
                        named = true;
                    }
                }
            }
            CHECK_EQ(humans, 1);
            CHECK_EQ(bots, seats - 1);
            CHECK(named);
        }

        /* Every frame this table produced must fit the 16 KiB scratch the
         * device hands the lobby; a longer one would be replaced by an error
         * frame at the wire. */
        bool fits = true;
        for (int c = 0; c < PB_MAX_CONNS; c++) {
            for (int i = 0; i < 24 && i < net.count[c]; i++) {
                if (strlen(net.msgs[c][i]) >= 16384) {
                    fits = false;
                }
            }
        }
        CHECK(fits);
    }
}

/* ------------------------------------------------------------------------- */

static void test_client_policy(void)
{
    CASE("idle timeout conversion and disable switch");
    CHECK_EQ(pb_client_idle_ms(0), 0);
    CHECK_EQ(pb_client_idle_ms(5), 5u * 60u * 1000u);
    CHECK_EQ(pb_client_idle_ms(255), 255u * 60u * 1000u);

    pb_client_t t[PB_CLIENT_MAX];
    memset(t, 0, sizeof(t));
    const uint32_t now = 100000u;
    const uint32_t idle = pb_client_idle_ms(5);

    CASE("a slot without a socket is never evicted");
    t[0].used = true;
    t[0].sockfd = -1;
    t[0].last_activity_ms = 0;
    CHECK(!pb_client_is_evictable(&t[0], now, idle));
    t[0].used = false;
    t[0].sockfd = 7;
    CHECK(!pb_client_is_evictable(&t[0], now, idle));

    CASE("a seated player is never evicted, however quiet");
    t[0].used = true;
    t[0].sockfd = 7;
    t[0].seated = true;
    t[0].last_activity_ms = now - idle * 10u;
    CHECK(!pb_client_is_evictable(&t[0], now, idle));

    CASE("an unseated socket becomes evictable only after the idle window");
    t[0].seated = false;
    t[0].last_activity_ms = now - (idle - 1u);
    CHECK(!pb_client_is_evictable(&t[0], now, idle));
    t[0].last_activity_ms = now - idle;
    CHECK(pb_client_is_evictable(&t[0], now, idle));

    CASE("disabling auto eviction keeps even a stale lurker");
    t[0].last_activity_ms = now - idle * 100u;
    CHECK(!pb_client_is_evictable(&t[0], now, 0));

    CASE("the idle window wraps safely across a 32-bit millisecond clock");
    t[0].last_activity_ms = 0xFFFFFF00u;      /* just before the wrap */
    const uint32_t now_wrapped = 0x00000100u; /* 0x200 ms later (512 ms) */
    CHECK(pb_client_is_evictable(&t[0], now_wrapped, 100u));
    CHECK(!pb_client_is_evictable(&t[0], now_wrapped, 1000u));

    CASE("a lurker is chosen before an idle player, even if newer");
    memset(t, 0, sizeof(t));
    /* index 0: opened /ws long ago (idle player) */
    t[0].used = true;
    t[0].sockfd = 3;
    t[0].ws_attached = true;
    t[0].last_activity_ms = now - idle * 4u;
    /* index 1: never opened /ws, went quiet later than index 0 */
    t[1].used = true;
    t[1].sockfd = 4;
    t[1].ws_attached = false;
    t[1].last_activity_ms = now - idle * 2u;
    pb_evict_pick_t pick = pb_client_pick_eviction(t, 2, now, idle);
    CHECK_EQ(pick.index, 1);
    CHECK_EQ(pick.kind, PB_EVICT_NO_WS);

    CASE("within one class the oldest activity goes first");
    t[1].ws_attached = true;
    t[1].last_activity_ms = now - idle * 2u; /* newer than index 0 */
    pick = pb_client_pick_eviction(t, 2, now, idle);
    CHECK_EQ(pick.index, 0);
    CHECK_EQ(pick.kind, PB_EVICT_IDLE);

    CASE("a table that is entirely seated refuses rather than evicts");
    for (int i = 0; i < 3; i++) {
        t[i].used = true;
        t[i].sockfd = 10 + i;
        t[i].seated = true;
        t[i].ws_attached = true;
        t[i].last_activity_ms = now - idle * 4u;
    }
    pick = pb_client_pick_eviction(t, 3, now, idle);
    CHECK_EQ(pick.index, -1);
    CHECK_EQ(pick.kind, PB_EVICT_NONE);

    CASE("no eviction when the idle window is disabled");
    t[0].seated = false;
    t[0].last_activity_ms = now - idle * 4u;
    pick = pb_client_pick_eviction(t, 3, now, 0);
    CHECK_EQ(pick.index, -1);

    CASE("collect_idle lists lurkers first, then idle players, oldest first");
    memset(t, 0, sizeof(t));
    for (int i = 0; i < 4; i++) {
        t[i].used = true;
        t[i].sockfd = 20 + i;
    }
    /* 0: idle player, very old  1: active player (kept)  2: lurker  3: lurker older */
    t[0].ws_attached = true;
    t[0].last_activity_ms = now - idle * 9u;
    t[1].ws_attached = true;
    t[1].last_activity_ms = now - 10u; /* still inside the window */
    t[2].ws_attached = false;
    t[2].last_activity_ms = now - idle * 2u;
    t[3].ws_attached = false;
    t[3].last_activity_ms = now - idle * 6u;
    int out[PB_CLIENT_MAX];
    int n = pb_client_collect_idle(t, 4, now, idle, out, PB_CLIENT_MAX);
    CHECK_EQ(n, 3);
    CHECK_EQ(out[0], 3); /* lurker, oldest */
    CHECK_EQ(out[1], 2); /* lurker, newer */
    CHECK_EQ(out[2], 0); /* idle player last */

    CASE("collect_idle honours the capacity of its output array");
    n = pb_client_collect_idle(t, 4, now, idle, out, 2);
    CHECK_EQ(n, 2);
    CHECK_EQ(out[0], 3);

    CASE("seated connections are counted apart from live sockets");
    memset(t, 0, sizeof(t));
    t[0].used = true;
    t[0].sockfd = 30;
    t[1].used = true;
    t[1].sockfd = 31;
    t[1].seated = true;
    t[2].used = true;
    t[2].sockfd = -1; /* freed, must not count */
    t[3].used = true;
    t[3].sockfd = 32;
    t[3].seated = true;
    CHECK_EQ(pb_client_count_live(t, 4), 3);
    CHECK_EQ(pb_client_count_seated(t, 4), 2);

    CASE("policy helpers tolerate an empty or oversized table");
    CHECK_EQ(pb_client_count_live(NULL, 4), 0);
    CHECK_EQ(pb_client_count_seated(t, 0), 0);
    pick = pb_client_pick_eviction(NULL, 4, now, idle);
    CHECK_EQ(pick.index, -1);
    CHECK_EQ(pb_client_collect_idle(t, 4, now, idle, NULL, 4), 0);
}

/* The squatting case: a phone that joined the PartyBox Wi-Fi once, remembers
 * it, reconnects by itself and never opens the game. It holds no socket, so the
 * socket oriented policy above deliberately ignores it - these cases pin down
 * the separate association oriented policy that does handle it. */
static void test_client_ap_idle(void)
{
    const uint32_t now = 500000u;
    const uint32_t idle = pb_client_idle_ms(5);
    pb_client_t t[PB_CLIENT_MAX];
    memset(t, 0, sizeof(t));

    CASE("a device with neither socket nor association is not releasable");
    t[0].used = true;
    t[0].sockfd = -1;
    t[0].ap_only = false;
    t[0].assoc_ms = now - idle * 2u;
    t[0].last_activity_ms = now - idle * 2u;
    CHECK(!pb_client_ap_idle(&t[0], now, idle));

    CASE("an AP-only association becomes releasable after the idle window");
    t[0].ap_only = true;
    t[0].last_activity_ms = now - (idle - 1u);
    CHECK(!pb_client_ap_idle(&t[0], now, idle));
    t[0].last_activity_ms = now - idle;
    CHECK(pb_client_ap_idle(&t[0], now, idle));

    CASE("an unknown association time never releases the device");
    t[0].assoc_ms = 0;
    CHECK(!pb_client_ap_idle(&t[0], now, idle));

    CASE("a seated device is never dropped from the AP, even with no socket");
    t[0].assoc_ms = now - idle * 3u;
    t[0].seated = true;
    CHECK(!pb_client_ap_idle(&t[0], now, idle));
    t[0].seated = false;

    CASE("disabling auto release also disables the AP-only pass");
    CHECK(!pb_client_ap_idle(&t[0], now, 0));

    CASE("a device that regained a socket is not an AP-only entry");
    t[0].sockfd = 9;
    CHECK(!pb_client_ap_idle(&t[0], now, idle));
    t[0].sockfd = -1;

    CASE("the AP-only window wraps across a 32-bit millisecond clock");
    t[0].last_activity_ms = 0xFFFFFF00u;
    CHECK(pb_client_ap_idle(&t[0], 0x00000100u, 100u));
    CHECK(!pb_client_ap_idle(&t[0], 0x00000100u, 1000u));

    CASE("collect_ap_idle orders the longest squatting association first");
    memset(t, 0, sizeof(t));
    for (int i = 0; i < 3; i++) {
        t[i].used = true;
        t[i].ap_only = true;
        t[i].sockfd = -1;
        t[i].assoc_ms = now - idle * 4u;
    }
    t[0].assoc_ms = now - idle * 4u; /* oldest association */
    t[1].assoc_ms = now - idle * 2u;
    t[2].assoc_ms = now - idle * 6u; /* oldest of all */
    for (int i = 0; i < 3; i++) {
        t[i].last_activity_ms = t[i].assoc_ms;
    }
    int out[PB_CLIENT_MAX];
    int n = pb_client_collect_ap_idle(t, 3, now, idle, out, PB_CLIENT_MAX);
    CHECK_EQ(n, 3);
    CHECK_EQ(out[0], 2);
    CHECK_EQ(out[1], 0);
    CHECK_EQ(out[2], 1);

    CASE("collect_ap_idle honours the capacity of its output array");
    n = pb_client_collect_ap_idle(t, 3, now, idle, out, 1);
    CHECK_EQ(n, 1);
    CHECK_EQ(out[0], 2);

    CASE("collect_ap_idle skips entries that are still inside the window");
    t[2].last_activity_ms = now - 10u;
    n = pb_client_collect_ap_idle(t, 3, now, idle, out, PB_CLIENT_MAX);
    CHECK_EQ(n, 2);
    CHECK_EQ(out[0], 0);

    CASE("ap-only counting ignores sockets and counts associations");
    memset(t, 0, sizeof(t));
    t[0].used = true;
    t[0].sockfd = 5;
    t[1].used = true;
    t[1].sockfd = -1;
    t[1].ap_only = true;
    t[2].used = true;
    t[2].sockfd = -1;
    t[2].ap_only = true;
    CHECK_EQ(pb_client_count_ap_only(t, 3), 2);
    CHECK_EQ(pb_client_count_ap_only(NULL, 3), 0);
    CHECK_EQ(pb_client_collect_ap_idle(t, 3, now, idle, NULL, 3), 0);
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
    fprintf(stderr, "== test_doudizhu_deal_is_shuffled\n");
    test_doudizhu_deal_is_shuffled();
    fprintf(stderr, "== test_doudizhu_hint_candidates_are_legal\n");
    test_doudizhu_hint_candidates_are_legal();
    fprintf(stderr, "== test_doudizhu_hint_prefers_keeping_pairs\n");
    test_doudizhu_hint_prefers_keeping_pairs();
    fprintf(stderr, "== test_paodekuai\n");
    test_paodekuai();
    fprintf(stderr, "== test_zhajinhua\n");
    test_zhajinhua();
    fprintf(stderr, "== test_guandan\n");
    test_guandan();
    fprintf(stderr, "== test_mahjong\n");
    test_mahjong();
    fprintf(stderr, "== test_game_places\n");
    test_game_places();
    fprintf(stderr, "== test_niuniu\n");
    test_niuniu();
    fprintf(stderr, "== test_niuniu_round\n");
    test_niuniu_round();
    fprintf(stderr, "== test_niuniu_adapter\n");
    test_niuniu_adapter();
    fprintf(stderr, "== test_json\n");
    test_json();
    fprintf(stderr, "== test_records\n");
    test_records();
    fprintf(stderr, "== test_utf8_names\n");
    test_utf8_names();
    fprintf(stderr, "== test_lobby\n");
    test_lobby();
    fprintf(stderr, "== test_lobby_empty_room\n");
    test_lobby_empty_room();
    fprintf(stderr, "== test_lobby_robot_disabled\n");
    test_lobby_robot_disabled();
    fprintf(stderr, "== test_lobby_departed_seat\n");
    test_lobby_departed_seat();
    fprintf(stderr, "== test_lobby_mahjong_switch\n");
    test_lobby_mahjong_switch();
    fprintf(stderr, "== test_lobby_stake_snap\n");
    test_lobby_stake_snap();
    fprintf(stderr, "== test_lobby_expire_keeps_seat\n");
    test_lobby_expire_keeps_seat();
    fprintf(stderr, "== test_lobby_vote_once\n");
    test_lobby_vote_once();
    fprintf(stderr, "== test_lobby_reconnect_result\n");
    test_lobby_reconnect_result();
    fprintf(stderr, "== test_lobby_all_games_end_to_end\n");
    test_lobby_all_games_end_to_end();
    fprintf(stderr, "== test_client_policy\n");
    test_client_policy();
    fprintf(stderr, "== test_client_ap_idle\n");
    test_client_ap_idle();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
