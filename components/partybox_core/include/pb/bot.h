/*
 * PartyBox core - deterministic robot players.
 *
 * The robots are entirely server side; they use the same engine API as remote
 * human players so a robot seat cannot do anything a human could not do. All
 * decisions are deterministic for a given state (no randomness), which keeps
 * regression tests stable.
 */
#ifndef PB_BOT_H
#define PB_BOT_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/combo.h"

#ifdef __cplusplus
extern "C" {
#endif

/* How many cards each other seat still holds, used to decide whether spending a
 * bomb is worth it. `opponent_cards[s]` is 0 for empty seats / the bot itself. */
typedef struct {
    uint8_t hand_cards;              /* number of cards the bot holds */
    uint8_t opponent_cards[8];       /* seats at the table */
    uint8_t seat_count;
    uint8_t self_seat;
    bool teammate[8];                /* seats that are on the bot's team */
} pb_bot_view_t;

/* Pick a lead (free play) from `plays`. Returns the chosen combo or false when
 * `plays` is empty. */
bool pb_bot_choose_lead(const pb_combo_t *plays, int count, const pb_bot_view_t *view,
                        pb_combo_t *out);

/* Pick a combo that beats `prev`. Returns false when the bot should pass.
 * `plays` must already contain the legal followers. */
bool pb_bot_choose_follow(const pb_combo_t *plays, int count, const pb_combo_t *prev,
                          const pb_bot_view_t *view, pb_combo_t *out);

/* Bidding decision for Dou Dizhu: returns 0 (pass) or a value in 1..max_bid. */
uint8_t pb_bot_ddz_bid(uint8_t hand_counts[15], uint8_t current_high, uint8_t max_bid);

#ifdef __cplusplus
}
#endif

#endif /* PB_BOT_H */
