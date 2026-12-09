/*
 * PartyBox core - persisted configuration and its JSON (de)serialisation.
 *
 * The struct is shared by the device layer (which loads/saves it in NVS or a
 * file) and the management web UI. Keeping the schema in the core keeps the
 * validation rules testable on a host.
 */
#ifndef PB_CONFIG_H
#define PB_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PB_CONFIG_VERSION 2u
#define PB_STAKE_LEVELS 4
/* Upper bound for one 底分 entry. Dou Dizhu multiplies the stake by the bid and
 * by the bomb/spring multiplier, so a runaway value inherited from a hand-made
 * POST would overflow int32 in the settlement maths. The admin page already
 * clamps its inputs to this; the config layer is the last line of defence. */
#define PB_STAKE_MAX 10000u

/* Game ids used by the config's game_enabled[] and stake tables. Declared
 * before pb_config_t because the struct sizes itself from it. */
typedef enum {
    PB_GAME_DOUDIZHU = 0,
    PB_GAME_PAODEKUAI = 1,
    PB_GAME_ZHAJINHUA = 2,
    PB_GAME_GUANDAN = 3,
    PB_GAME_MAHJONG = 4,
    PB_GAME_NIUNIU = 5,
    PB_GAME_COUNT = 6,
} pb_game_id_t;

typedef struct {
    uint32_t version;

    /* Network */
    char wifi_ssid[33];
    char wifi_password[65];
    char hostname[33];
    bool ap_fallback;          /* start a setup AP when the station fails */
    char ap_ssid[33];
    char ap_password[65];

    /* Table defaults.
     *
     * Stakes are per game, not global: "底分" means a different thing in each
     * ruleset (Dou Dizhu scores a bid multiple, Pao De Kuai scores cards left,
     * Zhajinhua uses it as the ante, Guandan per promoted level, Mahjong per
     * fan). One shared number would either make Dou Dizhu ten times too big or
     * leave the ante tables at pocket change. `game_stake[game][level]`. */
    uint16_t game_stake[PB_GAME_COUNT][PB_STAKE_LEVELS];
    bool robots_enabled;       /* allow robots to fill a short table */
    bool robot_confirm_required; /* ask real players before robots join */
    uint8_t robot_fill_delay_s;  /* grace period before robots are offered */
    uint8_t max_rooms;
    uint8_t turn_seconds;
    bool strict_rules;         /* reject rather than auto-correct */
    char admin_token[33];      /* management API token, empty = open LAN */

    /* Games */
    bool game_enabled[PB_GAME_COUNT];
} pb_config_t;

void pb_config_defaults(pb_config_t *cfg);

/* Clamp/repair every field of `cfg` into its valid range. Returns true when the
 * configuration was modified. */
bool pb_config_validate(pb_config_t *cfg);

/* Serialise into `out`. Returns the number of bytes written (excluding NUL).
 * Secrets (Wi-Fi password, AP password, admin token) are masked: only the
 * "..._set" booleans are emitted. */
size_t pb_config_to_json(const pb_config_t *cfg, char *out, size_t cap);

/* Same as pb_config_to_json() but including the secrets. Used by the device
 * layer for NVS persistence; never send this to a browser. */
size_t pb_config_to_json_full(const pb_config_t *cfg, char *out, size_t cap);

/* Parse `json` and overwrite the fields present in it. Unknown members are
 * ignored, invalid values are clamped. Returns false when the document is not a
 * JSON object at all. */
bool pb_config_from_json(pb_config_t *cfg, const char *json);

const char *pb_game_name(pb_game_id_t id);
const char *pb_game_slug(pb_game_id_t id);
/* Returns PB_GAME_COUNT for an unknown slug. */
pb_game_id_t pb_game_from_slug(const char *slug);

/* Default 底分 for `game` at `level` (0-based). Falls back to the game's first
 * level when `level` is out of range. */
uint16_t pb_config_stake(const pb_config_t *cfg, pb_game_id_t game, uint8_t level);

#ifdef __cplusplus
}
#endif

#endif /* PB_CONFIG_H */
