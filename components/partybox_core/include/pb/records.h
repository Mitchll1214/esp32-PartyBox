/*
 * PartyBox core - game records (match history) with a fixed size ring buffer.
 *
 * Records are kept in RAM and mirrored to flash by the device layer. The ring
 * buffer is deliberately allocation free: the ESP32 serves up to two tables and
 * a few hundred records comfortably.
 */
#ifndef PB_RECORDS_H
#define PB_RECORDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PB_RECORD_PLAYERS 8
#define PB_RECORD_NAME 24
#define PB_RECORD_CAPACITY 96

typedef struct {
    char name[PB_RECORD_NAME];
    int32_t score;
    bool robot;
    uint8_t place;          /* 1 = winner */
} pb_record_player_t;

typedef struct {
    uint32_t seq;
    uint32_t ended_at;          /* unix seconds */
    uint8_t game;               /* pb_game_id_t */
    uint8_t player_count;
    uint8_t winner_seat;
    uint16_t rounds;            /* number of hands played in the match */
    pb_record_player_t players[PB_RECORD_PLAYERS];
} pb_record_t;

typedef struct {
    pb_record_t items[PB_RECORD_CAPACITY];
    uint16_t head;    /* index of the oldest record */
    uint16_t count;
    uint32_t next_seq;
} pb_records_t;

void pb_records_init(pb_records_t *r);

/* Append a record; the oldest one is dropped when full. Returns the stored
 * record (owned by the buffer). `rec.seq` is filled in. */
pb_record_t *pb_records_add(pb_records_t *r, const pb_record_t *rec);

/* Records from newest to oldest, maximum `max` entries. Returns how many were
 * written. */
int pb_records_latest(const pb_records_t *r, pb_record_t **out, int max);

/* Serialise all records as a JSON array (newest first). */
size_t pb_records_to_json(const pb_records_t *r, char *out, size_t cap, int max);

/* Serialise the `index`-th record (0 = newest) as one JSON object, so a caller
 * can stream the history one entry at a time instead of sizing a buffer for the
 * worst case. Returns 0 and an empty buffer when the entry does not fit;
 * nothing half-written is ever handed out. */
size_t pb_records_nth_json(const pb_records_t *r, int index, char *out, size_t cap);

/* Single record as one JSON object on one line (used for append-only flash
 * storage, one record per line). Returns bytes written excluding NUL. */
size_t pb_record_to_line(const pb_record_t *rec, char *out, size_t cap);

/* Parse one line produced by pb_record_to_line(). Returns false when the text is
 * not a record object. */
bool pb_record_from_line(pb_record_t *rec, const char *line);

/* Total number of records held (capped at PB_RECORD_CAPACITY). */
static inline int pb_records_count(const pb_records_t *r)
{
    return r->count;
}

/* Per-player aggregate used by the leaderboard. */
typedef struct {
    char name[PB_RECORD_NAME];
    int32_t total_score;
    uint16_t matches;
    uint16_t wins;
} pb_leaderboard_entry_t;

/* Aggregate the newest `max` records into a leaderboard, sorted by total score
 * (descending) then wins. Returns the number of entries written. */
int pb_leaderboard_build(const pb_records_t *r, pb_leaderboard_entry_t *out, int max,
                         int record_limit);

/* Drop one player from every stored record, i.e. reset that player's history to
 * its default (no matches, no score, no wins).
 *
 * The match itself is kept, because the other seats earned their points in it.
 * Their scores are left untouched: clearing one player's history must never
 * move somebody else's total. Such a record therefore no longer sums to zero,
 * which is expected — the leaderboard is a per-player sum, not a ledger.
 * A record left with fewer than two seats is dropped, since a one-seat match
 * carries no result anymore; places and the winner are recomputed for the
 * remaining seats.
 *
 * `name` is matched exactly. An empty name purges every record (full reset).
 * Returns the number of records dropped or rewritten. */
int pb_records_clear_player(pb_records_t *r, const char *name);

#ifdef __cplusplus
}
#endif

#endif /* PB_RECORDS_H */
