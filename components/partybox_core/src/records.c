#include "pb/records.h"

#include <stdio.h>
#include <string.h>

#include "pb/config.h"
#include "pb/json.h"
#include "pb/jsonp.h"

void pb_records_init(pb_records_t *r)
{
    memset(r, 0, sizeof(*r));
    r->next_seq = 1;
}

static void copy_name(char *dst, size_t cap, const char *src)
{
    if (cap == 0) {
        return;
    }
    size_t n = 0;
    if (src) {
        while (src[n] && n + 1 < cap) {
            dst[n] = src[n];
            n++;
        }
    }
    dst[n] = '\0';
}

pb_record_t *pb_records_add(pb_records_t *r, const pb_record_t *rec)
{
    uint16_t slot;
    if (r->count < PB_RECORD_CAPACITY) {
        slot = (uint16_t)((r->head + r->count) % PB_RECORD_CAPACITY);
        r->count++;
    } else {
        slot = r->head;
        r->head = (uint16_t)((r->head + 1) % PB_RECORD_CAPACITY);
    }
    pb_record_t *dst = &r->items[slot];
    *dst = *rec;
    dst->seq = r->next_seq++;
    if (dst->player_count > PB_RECORD_PLAYERS) {
        dst->player_count = PB_RECORD_PLAYERS;
    }
    for (int i = 0; i < dst->player_count; i++) {
        dst->players[i].name[PB_RECORD_NAME - 1] = '\0';
    }
    return dst;
}

int pb_records_latest(const pb_records_t *r, pb_record_t **out, int max)
{
    int n = 0;
    for (int i = r->count - 1; i >= 0 && n < max; i--) {
        int idx = (r->head + i) % PB_RECORD_CAPACITY;
        out[n++] = &r->items[idx];
    }
    return n;
}

size_t pb_records_to_json(const pb_records_t *r, char *out, size_t cap, int max)
{
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_arr_open(&j);
    for (int i = r->count - 1; i >= 0 && max > 0; i--, max--) {
        const pb_record_t *rec = &r->items[(r->head + i) % PB_RECORD_CAPACITY];
        pb_json_obj_open(&j);
        pb_json_key(&j, "seq");
        pb_json_int(&j, rec->seq);
        pb_json_key(&j, "at");
        pb_json_int(&j, rec->ended_at);
        pb_json_key(&j, "game");
        pb_json_str(&j, pb_game_slug((pb_game_id_t)rec->game));
        pb_json_key(&j, "rounds");
        pb_json_int(&j, rec->rounds);
        pb_json_key(&j, "winner");
        pb_json_int(&j, rec->winner_seat);
        pb_json_key(&j, "players");
        pb_json_arr_open(&j);
        for (int p = 0; p < rec->player_count; p++) {
            pb_json_obj_open(&j);
            pb_json_key(&j, "name");
            pb_json_str(&j, rec->players[p].name);
            pb_json_key(&j, "score");
            pb_json_int(&j, rec->players[p].score);
            pb_json_key(&j, "robot");
            pb_json_bool(&j, rec->players[p].robot);
            pb_json_key(&j, "place");
            pb_json_int(&j, rec->players[p].place);
            pb_json_obj_close(&j);
        }
        pb_json_arr_close(&j);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    return pb_json_len(&j);
}

bool pb_record_from_line(pb_record_t *rec, const char *line)
{
    static pb_jsonp_pool_t pool;
    pb_jsonp_value_t *root = pb_jsonp_parse(&pool, line);
    if (!root || root->type != PB_JSONP_OBJECT || !rec) {
        return false;
    }
    memset(rec, 0, sizeof(*rec));
    rec->ended_at = (uint32_t)pb_jsonp_get_int(root, "at", 0);
    pb_game_id_t gid = pb_game_from_slug(pb_jsonp_get_str(root, "game", "doudizhu"));
    rec->game = (uint8_t)(gid == PB_GAME_COUNT ? 0 : gid);
    rec->rounds = (uint16_t)pb_jsonp_get_int(root, "rounds", 0);
    rec->winner_seat = (uint8_t)pb_jsonp_get_int(root, "winner", 0);
    const pb_jsonp_value_t *players = pb_jsonp_get(root, "players");
    if (players && players->type == PB_JSONP_ARRAY) {
        for (const pb_jsonp_value_t *p = players->first_child;
             p && rec->player_count < PB_RECORD_PLAYERS; p = p->next_sibling) {
            if (p->type != PB_JSONP_OBJECT) {
                continue;
            }
            int slot = rec->player_count++;
            copy_name(rec->players[slot].name, PB_RECORD_NAME,
                      pb_jsonp_get_str(p, "name", ""));
            rec->players[slot].score = (int32_t)pb_jsonp_get_int(p, "score", 0);
            rec->players[slot].robot = pb_jsonp_get_bool(p, "robot", false);
            rec->players[slot].place = (uint8_t)pb_jsonp_get_int(p, "place", 0);
        }
    }
    return rec->player_count > 0;
}

size_t pb_record_to_line(const pb_record_t *rec, char *out, size_t cap)
{
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_obj_open(&j);
    pb_json_key(&j, "at");
    pb_json_int(&j, rec->ended_at);
    pb_json_key(&j, "game");
    pb_json_str(&j, pb_game_slug((pb_game_id_t)rec->game));
    pb_json_key(&j, "rounds");
    pb_json_int(&j, rec->rounds);
    pb_json_key(&j, "winner");
    pb_json_int(&j, rec->winner_seat);
    pb_json_key(&j, "players");
    pb_json_arr_open(&j);
    for (int p = 0; p < rec->player_count; p++) {
        pb_json_obj_open(&j);
        pb_json_key(&j, "name");
        pb_json_str(&j, rec->players[p].name);
        pb_json_key(&j, "score");
        pb_json_int(&j, rec->players[p].score);
        pb_json_key(&j, "robot");
        pb_json_bool(&j, rec->players[p].robot);
        pb_json_key(&j, "place");
        pb_json_int(&j, rec->players[p].place);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    pb_json_obj_close(&j);
    return pb_json_len(&j);
}

int pb_leaderboard_build(const pb_records_t *r, pb_leaderboard_entry_t *out, int max,
                         int record_limit)
{
    memset(out, 0, sizeof(pb_leaderboard_entry_t) * (size_t)max);
    int n = 0;
    int seen = 0;
    for (int i = r->count - 1; i >= 0 && seen < record_limit; i--, seen++) {
        const pb_record_t *rec = &r->items[(r->head + i) % PB_RECORD_CAPACITY];
        for (int p = 0; p < rec->player_count; p++) {
            if (rec->players[p].robot || rec->players[p].name[0] == '\0') {
                continue;
            }
            int slot = -1;
            for (int k = 0; k < n; k++) {
                if (strcmp(out[k].name, rec->players[p].name) == 0) {
                    slot = k;
                    break;
                }
            }
            if (slot < 0) {
                if (n >= max) {
                    continue;
                }
                slot = n++;
                copy_name(out[slot].name, PB_RECORD_NAME, rec->players[p].name);
            }
            out[slot].total_score += rec->players[p].score;
            out[slot].matches++;
            if (rec->players[p].place == 1) {
                out[slot].wins++;
            }
        }
    }
    for (int i = 1; i < n; i++) {
        pb_leaderboard_entry_t key = out[i];
        int j = i - 1;
        while (j >= 0 && (out[j].total_score < key.total_score ||
                          (out[j].total_score == key.total_score && out[j].wins < key.wins))) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = key;
    }
    return n;
}

/* --------------------------------------------------------------------------
 * Clearing one player's history
 * -------------------------------------------------------------------------- */

static int record_find_player(const pb_record_t *rec, const char *name)
{
    for (int p = 0; p < rec->player_count; p++) {
        if (strcmp(rec->players[p].name, name) == 0) {
            return p;
        }
    }
    return -1;
}

/* Remove seat `idx` from the record and recompute places / winner.
 *
 * Seat order is preserved: `winner_seat` and the record JSON both address
 * players by seat, so re-sorting would silently point the winner at somebody
 * else. Only `place` is re-derived from the scores that are left, highest
 * first. The removed player's opponents keep exactly what they earned, so the
 * record no longer sums to zero — the leaderboard is a per-player sum, not a
 * ledger, and clearing one player must never move somebody else's total. */
static void record_drop_player(pb_record_t *rec, int idx)
{
    bool dropped_winner = (int)rec->winner_seat == idx;
    for (int p = idx; p + 1 < (int)rec->player_count; p++) {
        rec->players[p] = rec->players[p + 1];
    }
    if (rec->player_count > 0) {
        rec->player_count--;
        memset(&rec->players[rec->player_count], 0, sizeof(rec->players[0]));
    }
    if ((int)rec->winner_seat > idx) {
        rec->winner_seat--; /* the same player, one seat lower */
    }

    /* Places: rank by score, highest first. Ties keep seat order (stable). */
    for (int p = 0; p < (int)rec->player_count; p++) {
        uint8_t place = 1;
        for (int q = 0; q < (int)rec->player_count; q++) {
            if (q == p) {
                continue;
            }
            if (rec->players[q].score > rec->players[p].score ||
                (rec->players[q].score == rec->players[p].score && q < p)) {
                place++;
            }
        }
        rec->players[p].place = place;
    }

    if (dropped_winner || (int)rec->winner_seat >= (int)rec->player_count) {
        /* The cleared player was the winner: the best remaining score takes
         * the win, so the record still names a winner among the seats it has. */
        int best = 0;
        for (int p = 1; p < (int)rec->player_count; p++) {
            if (rec->players[p].score > rec->players[best].score) {
                best = p;
            }
        }
        rec->winner_seat = rec->player_count > 0 ? (uint8_t)best : 0;
    }
}

int pb_records_clear_player(pb_records_t *r, const char *name)
{
    if (!r) {
        return 0;
    }
    if (!name || name[0] == '\0') {
        int n = r->count;
        r->count = 0;
        r->head = 0;
        return n;
    }
    /* Compact in place: the write cursor never passes the read cursor, so no
     * unread record is overwritten and no scratch buffer is needed. */
    uint16_t write = 0;
    int touched = 0;
    for (uint16_t i = 0; i < r->count; i++) {
        pb_record_t *rec = &r->items[(r->head + i) % PB_RECORD_CAPACITY];
        int hit = record_find_player(rec, name);
        if (hit >= 0) {
            touched++;
            record_drop_player(rec, hit);
            if (rec->player_count < 2) {
                continue; /* nothing left worth keeping */
            }
        }
        if (write != i) {
            r->items[(r->head + write) % PB_RECORD_CAPACITY] = *rec;
        }
        write++;
    }
    r->count = write;
    return touched;
}
