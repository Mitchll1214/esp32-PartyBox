#include "pb/records.h"

#include <stdio.h>
#include <string.h>

#include "pb/config.h"
#include "pb/json.h"
#include "pb/jsonp.h"
#include "pb/utf8.h"

void pb_records_init(pb_records_t *r)
{
    memset(r, 0, sizeof(*r));
    r->next_seq = 1;
}

/* A name that does not fit is shortened to its last whole character, never
 * cut in half: half a character is invalid UTF-8 everywhere it is echoed.
 * Control characters are dropped too, so a stored record always fits the flash
 * line buffer. */
static void copy_name(char *dst, size_t cap, const char *src)
{
    pb_utf8_copy_name(dst, cap, src);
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

/* One record as a JSON object, shared by the bulk serialiser and the
 * per-record writer so both emit exactly the same shape. */
static void pb_record_json_obj(pb_json_t *j, const pb_record_t *rec)
{
    pb_json_obj_open(j);
    pb_json_key(j, "seq");
    pb_json_int(j, rec->seq);
    pb_json_key(j, "at");
    pb_json_int(j, rec->ended_at);
    pb_json_key(j, "game");
    pb_json_str(j, pb_game_slug((pb_game_id_t)rec->game));
    pb_json_key(j, "rounds");
    pb_json_int(j, rec->rounds);
    pb_json_key(j, "winner");
    pb_json_int(j, rec->winner_seat);
    pb_json_key(j, "players");
    pb_json_arr_open(j);
    for (int p = 0; p < rec->player_count; p++) {
        pb_json_obj_open(j);
        pb_json_key(j, "name");
        pb_json_str(j, rec->players[p].name);
        pb_json_key(j, "score");
        pb_json_int(j, rec->players[p].score);
        pb_json_key(j, "robot");
        pb_json_bool(j, rec->players[p].robot);
        pb_json_key(j, "place");
        pb_json_int(j, rec->players[p].place);
        pb_json_obj_close(j);
    }
    pb_json_arr_close(j);
    pb_json_obj_close(j);
}

size_t pb_records_to_json(const pb_records_t *r, char *out, size_t cap, int max)
{
    /* "[]" needs 3 bytes with the terminator; below that nothing valid can be
     * emitted, and a truncated array is worse than an explicit empty result. */
    if (!out || cap < 3) {
        if (out && cap) {
            out[0] = '\0';
        }
        return 0;
    }
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_arr_open(&j);
    for (int i = r->count - 1; i >= 0 && max > 0; i--, max--) {
        const pb_record_t *rec = &r->items[(r->head + i) % PB_RECORD_CAPACITY];
        pb_json_mark_t mark;
        pb_json_save(&j, &mark);
        pb_record_json_obj(&j, rec);
        if (j.overflow) {
            /* The record did not fit: drop it whole and stop, so the array
             * keeps its closing bracket and the caller gets parseable JSON. */
            pb_json_restore(&j, &mark);
            break;
        }
    }
    pb_json_arr_close(&j);
    return pb_json_len(&j);
}

size_t pb_records_nth_json(const pb_records_t *r, int index, char *out, size_t cap)
{
    if (!r || !out || cap < 3 || index < 0 || index >= r->count) {
        return 0;
    }
    int i = r->count - 1 - index;
    if (i < 0) {
        return 0;
    }
    const pb_record_t *rec = &r->items[(r->head + i) % PB_RECORD_CAPACITY];
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_record_json_obj(&j, rec);
    if (j.overflow || j.len == 0) {
        out[0] = '\0';
        return 0; /* the caller gets "no more entries", never half an object */
    }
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

/* Candidates are aggregated into a bounded table before the top `max` are
 * copied out.
 *
 * The old code aggregated straight into the caller's result array, which is
 * only `max` entries wide (10 for the leaderboard screen): once it was full it
 * skipped every new name, so the ranking was really "the ten players who
 * appeared most recently, then sorted" — a player whose only records were
 * older could never enter it, however high their total. Aggregating first and
 * truncating afterwards is what "top 10 by total score" actually means.
 *
 * A party box sees far fewer than 64 distinct players, so the table covers the
 * whole window in practice; should it ever fill, the extra name is skipped
 * rather than silently overwriting somebody's total. */
enum { LB_CANDIDATES = 64 };

int pb_leaderboard_build(const pb_records_t *r, pb_leaderboard_entry_t *out, int max,
                         int record_limit)
{
    if (!out || max <= 0) {
        return 0;
    }
    memset(out, 0, sizeof(pb_leaderboard_entry_t) * (size_t)max);
    if (!r) {
        return 0;
    }
    /* Static like the parser pool in this file: the lobby serialises all of its
     * calls, and this keeps 2 KB off the httpd task stack. */
    static pb_leaderboard_entry_t cand[LB_CANDIDATES];
    memset(cand, 0, sizeof(cand));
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
                if (strcmp(cand[k].name, rec->players[p].name) == 0) {
                    slot = k;
                    break;
                }
            }
            if (slot < 0) {
                if (n >= LB_CANDIDATES) {
                    continue;
                }
                slot = n++;
                copy_name(cand[slot].name, PB_RECORD_NAME, rec->players[p].name);
            }
            cand[slot].total_score += rec->players[p].score;
            cand[slot].matches++;
            if (rec->players[p].place == 1) {
                cand[slot].wins++;
            }
        }
    }
    /* Total score first; wins break a tie, then the name keeps the order stable
     * so the screen does not reshuffle between two requests. */
    for (int i = 1; i < n; i++) {
        pb_leaderboard_entry_t key = cand[i];
        int j = i - 1;
        while (j >= 0 && (cand[j].total_score < key.total_score ||
                          (cand[j].total_score == key.total_score &&
                           (cand[j].wins < key.wins ||
                            (cand[j].wins == key.wins &&
                             strcmp(cand[j].name, key.name) > 0))))) {
            cand[j + 1] = cand[j];
            j--;
        }
        cand[j + 1] = key;
    }
    int m = n < max ? n : max;
    if (m > 0) {
        memcpy(out, cand, sizeof(pb_leaderboard_entry_t) * (size_t)m);
    }
    return m;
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
 * ledger, and clearing one player must never move somebody else's total.
 *
 * A round without a result stays without one. A Mahjong draw stores
 * `winner_seat` 0xFF and every `place` 0; recomputing them from the scores
 * handed the top scorer a victory nobody won and a rank nobody earned. */
static void record_drop_player(pb_record_t *rec, int idx)
{
    bool draw = (rec->winner_seat == 0xFF);
    bool ranked = false;
    for (int p = 0; p < (int)rec->player_count; p++) {
        if (rec->players[p].place > 0) {
            ranked = true;
            break;
        }
    }
    bool dropped_winner = !draw && (int)rec->winner_seat == idx;
    for (int p = idx; p + 1 < (int)rec->player_count; p++) {
        rec->players[p] = rec->players[p + 1];
    }
    if (rec->player_count > 0) {
        rec->player_count--;
        memset(&rec->players[rec->player_count], 0, sizeof(rec->players[0]));
    }
    if (!draw && (int)rec->winner_seat > idx) {
        rec->winner_seat--; /* the same player, one seat lower */
    }

    /* Places: rank by score, highest first. Ties keep seat order (stable). */
    if (ranked) {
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
    }

    if (!draw && (dropped_winner || (int)rec->winner_seat >= (int)rec->player_count)) {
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
