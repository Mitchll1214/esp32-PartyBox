/*
 * PartyBox core - lobby, rooms, seats and the match lifecycle.
 *
 * Everything the business rules need lives here so that the ESP-IDF layer only
 * has to move bytes: it feeds events in (join/leave/ready/start/action/tick) and
 * receives outgoing JSON through pb_lobby_sink_t.
 *
 * Room lifecycle:
 *   WAITING  --host presses start, enough humans--> PLAYING
 *   WAITING  --host presses start, short of players, robots enabled-->
 *            CONFIRM_ROBOTS (all humans must agree, 12 s window)
 *            --all agree--> PLAYING (robots fill empty seats)
 *            --any refuses / window expires--> WAITING
 *   PLAYING  --a hand finishes--> SETTLED (accumulated scores kept)
 *   SETTLED  --host presses start again--> PLAYING (next hand)
 *
 * Limitations are documented in docs/STATUS.md.
 */
#ifndef PB_LOBBY_H
#define PB_LOBBY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pb/config.h"
#include "pb/game.h"
#include "pb/json.h"
#include "pb/records.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_MAX_ROOMS 2
#define PB_MAX_SEATS 6
#define PB_MAX_CONNS 16
#define PB_NAME_MAX 24
#define PB_TOKEN_MAX 33
#define PB_ROBOT_DELAY_MS 900u
#define PB_CONFIRM_WINDOW_MS 12000u
#define PB_TURN_GRACE_MS 4000u   /* extra time on top of cfg.turn_seconds */
#define PB_AUTOPLAY_STRIKES 3
#define PB_RECONNECT_WINDOW_MS 120000u /* a disconnected seat is held this long */
/* A room with nobody online is kept this long (a settled table so the player
 * can look at the result, a created-but-empty table so they can come back),
 * then recycled so the two room slots cannot be exhausted by abandoned
 * tables. */
#define PB_EMPTY_ROOM_TTL_MS 180000u

typedef enum {
    PB_ROOM_EMPTY = 0,
    PB_ROOM_WAITING,
    PB_ROOM_CONFIRM_ROBOTS,
    PB_ROOM_PLAYING,
    PB_ROOM_SETTLED,
} pb_room_state_t;

typedef enum {
    PB_EV_NONE = 0,
    PB_EV_JOINED_ROOM,
    PB_EV_LEFT_ROOM,
    PB_EV_ROOM_STATE,
    PB_EV_ROOM_CLOSED,
} pb_lobby_event_t;

/* Outgoing sinks implemented by the device layer (or by the test harness). */
typedef struct {
    void *ctx;
    /* Send a JSON message to one connection. */
    void (*send)(void *ctx, uint8_t conn, const char *json);
    /* Send a JSON message to every connection seated in `room`. */
    void (*broadcast)(void *ctx, uint8_t room, const char *json);
    /* Optional: called when a room's result was stored in the record ring. */
    void (*recorded)(void *ctx, uint8_t room, const pb_record_t *rec);
} pb_lobby_sink_t;

typedef struct {
    bool occupied;
    bool robot;
    bool ready;
    bool connected;
    bool departed;         /* the human left mid-hand: the robot plays on, the
                            * result still belongs to the name shown here */
    uint8_t conn;          /* connection index, 255 for robots */
    uint8_t strikes;       /* consecutive unattended turns */
    uint64_t expire_ms;    /* 0 = keep the seat; else drop it after this time */
    char name[PB_NAME_MAX];
    int32_t score;         /* accumulated across hands in this room */
    int32_t last_delta;
    uint8_t place;         /* 1..seats, decided when the hand ends */
} pb_room_seat_t;

typedef struct {
    bool used;
    uint8_t id;            /* 0-based id used by the protocol */
    pb_room_state_t state;
    pb_game_id_t game;
    uint8_t seats;
    uint16_t stake;
    uint8_t host_seat;     /* 0xFF when empty */
    uint8_t human_count;
    uint8_t robot_count;
    uint8_t ready_count;
    uint8_t confirm_yes;
    uint8_t confirm_no;
    uint8_t confirm_mask;  /* one bit per seat that already answered, so a
                            * player pressing "agree" twice cannot fill the
                            * count on their own */
    uint64_t confirm_deadline_ms;
    bool confirm_armed;    /* deadline still needs anchoring at the first tick */
    uint64_t turn_deadline_ms;
    uint64_t robot_deadline_ms;
    uint32_t hands_played;
    uint64_t seed;         /* advances every hand */
    uint8_t gd_level_no;   /* Guandan level carried into the next hand, 0 = 2 */
    pb_room_seat_t seat[PB_MAX_SEATS];
    pb_game_t game_state;
    pb_record_t pending_record; /* filled at settle time */
    bool result_sent;           /* the result message is pushed once per hand */
    uint32_t last_activity_ms;
    uint64_t empty_since_ms;    /* 0 = there is a human online; else the tick
                                 * that found none, for the empty-room sweep */
} pb_room_t;

typedef struct {
    bool used;
    bool online;           /* WebSocket currently attached */
    uint8_t id;
    char token[PB_TOKEN_MAX];
    char name[PB_NAME_MAX];
    uint8_t room;          /* 0xFF when not in a room */
    uint8_t seat;          /* 0xFF when not seated */
    uint8_t last_seen_room; /* room the connection was in, for reconnects */
    uint32_t last_seen_ms;
    bool stats_dirty;
} pb_conn_t;

typedef struct {
    pb_config_t cfg;
    pb_room_t rooms[PB_MAX_ROOMS];
    pb_conn_t conns[PB_MAX_CONNS];
    pb_records_t records;
    pb_lobby_sink_t sink;
    /* Rotating scratch buffer so nested sends do not clobber each other. */
    char *scratch;
    size_t scratch_cap;
    uint32_t next_token;
    uint64_t now_ms;       /* last clock seen, used by disconnect() */
    uint32_t wall_clock;   /* Unix seconds, stamped on records at settle time */
    uint64_t entropy;      /* device entropy, mixed into every shuffle seed */
} pb_lobby_t;

/* `scratch` must be a caller owned buffer of at least `cap` bytes used to build
 * outgoing JSON. Two KiB is enough for a player view, eight KiB for a room. */
bool pb_lobby_init(pb_lobby_t *l, const pb_config_t *cfg, char *scratch, size_t cap,
                   const pb_lobby_sink_t *sink);

/* Restore the record ring (optional, called after init). */
void pb_lobby_set_records(pb_lobby_t *l, const pb_records_t *records);

/* ---- connections --------------------------------------------------------- */

/* Register a connection. `preferred_token` reconnects to an existing seat when
 * it matches; pass NULL/"" otherwise. Returns the connection index or 0xFF when
 * the server is full. `name` may be empty, a default name is generated. */
uint8_t pb_lobby_connect(pb_lobby_t *l, const char *name, const char *preferred_token);

/* Change the display name (clamped to PB_NAME_MAX). */
bool pb_lobby_set_name(pb_lobby_t *l, uint8_t conn, const char *name);

/* Drop a connection. A seat in a running hand is held for
 * PB_RECONNECT_WINDOW_MS (the robot plays that seat meanwhile); a seat in a
 * waiting room is released immediately. */
void pb_lobby_disconnect(pb_lobby_t *l, uint8_t conn);

/* Reconnect an existing token; returns the connection index or 0xFF. */
uint8_t pb_lobby_reconnect(pb_lobby_t *l, const char *token, const char *name);

/* ---- lobby --------------------------------------------------------------- */

/* Room list as JSON, for the lobby screen and the HTTP API. */
void pb_lobby_rooms_json(const pb_lobby_t *l, char *out, size_t cap);

/* Create a room. Returns the room id or 0xFF when the server already hosts the
 * configured maximum number of rooms. */
uint8_t pb_lobby_create_room(pb_lobby_t *l, uint8_t conn, pb_game_id_t game, uint8_t seats,
                             uint16_t stake);

/* Join a waiting room. Returns false and writes `err` when the room is full,
 * already playing, or the game is not available. */
bool pb_lobby_join_room(pb_lobby_t *l, uint8_t conn, uint8_t room, const char **err);

void pb_lobby_leave_room(pb_lobby_t *l, uint8_t conn);

/* Toggle the ready flag. */
bool pb_lobby_set_ready(pb_lobby_t *l, uint8_t conn, bool ready, const char **err);

/* Host only: evaluate the table and start, or ask for robot consent. */
bool pb_lobby_start(pb_lobby_t *l, uint8_t conn, const char **err);

/* Vote on the robot consent request. */
bool pb_lobby_vote_robots(pb_lobby_t *l, uint8_t conn, bool accept, const char **err);

/* Host only: request another hand after a settled round. */
bool pb_lobby_rematch(pb_lobby_t *l, uint8_t conn, const char **err);

/* Close the room (host, or automatically when the last human leaves). */
void pb_lobby_close_room(pb_lobby_t *l, uint8_t room, const char *reason);

/* ---- play ---------------------------------------------------------------- */

/* Play / pass / bid for the calling connection. `cards` carries the 54-bit
 * selection used by Dou Dizhu / Pao De Kuai; `tiles` carries the same selection
 * for the multi-deck games (Guandan, Mahjong). Either may be NULL/0. */
bool pb_lobby_action(pb_lobby_t *l, uint8_t conn, const char *type, pb_cards_t cards,
                     const pb_tiles_t *tiles, uint8_t value, const char **err);

/* Hint for the calling connection: writes a JSON array of card bitmaps. */
void pb_lobby_hint(pb_lobby_t *l, uint8_t conn, char *out, size_t cap);

/* Push the private state to one connection and the public state to the room. */
void pb_lobby_sync(pb_lobby_t *l, uint8_t room);

/* Drive timers, robots and turn timeouts. Call every ~200 ms with a monotonic
 * millisecond clock. */
void pb_lobby_tick(pb_lobby_t *l, uint64_t now_ms);

/* Wall clock used for the `at` field of stored records. The device layer sets
 * it from time(NULL); until it is set the monotonic clock is used instead. */
void pb_lobby_set_wall_clock(pb_lobby_t *l, uint32_t unix_seconds);

/* Hardware entropy (esp_random() on the device). Mixed into the shuffle seed of
 * every hand, so the deal cannot be predicted from the source code. The device
 * layer should refresh it on each tick; a value of 0 still mixes the room id and
 * hand counter, which keeps the host tests reproducible. */
void pb_lobby_set_entropy(pb_lobby_t *l, uint64_t entropy);

/* ---- maintenance --------------------------------------------------------- */

/* Number of open rooms. */
uint8_t pb_lobby_room_count(const pb_lobby_t *l);

/* Room index that `seat` of `room` may act for, or 0xFF. */
uint8_t pb_lobby_seat_of(const pb_lobby_t *l, uint8_t conn);

/* Apply a new configuration (Wi-Fi credentials are handled by the device layer).
 * Changing the number of rooms does not kill running games. */
void pb_lobby_apply_config(pb_lobby_t *l, const pb_config_t *cfg);

/* Statistics for the management page. */
void pb_lobby_stats_json(const pb_lobby_t *l, char *out, size_t cap);

/* Leaderboard (top `max` players over the newest `window` records). */
void pb_lobby_leaderboard_json(const pb_lobby_t *l, char *out, size_t cap, int max, int window);

/* Reset one player's history to its default: every stored record loses that
 * seat, so the player no longer shows up on the leaderboard or in the history.
 * An empty `name` wipes the whole record ring. The device layer must persist the
 * ring afterwards (see pb_storage_rewrite_records). Returns the number of
 * records dropped or rewritten. */
int pb_lobby_clear_player_records(pb_lobby_t *l, const char *name);

/* Distinct human names that still appear in the stored records, as a JSON
 * array of strings (newest match first). Used by the management page to offer
 * a picker instead of free text. */
void pb_lobby_record_names_json(const pb_lobby_t *l, char *out, size_t cap, int max);

#ifdef __cplusplus
}
#endif

#endif /* PB_LOBBY_H */
