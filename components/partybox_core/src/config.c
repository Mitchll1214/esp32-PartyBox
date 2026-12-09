#include "pb/config.h"

#include <stdio.h>
#include <string.h>

#include "pb/json.h"
#include "pb/jsonp.h"

static const char *const k_game_names[PB_GAME_COUNT] = {
    "斗地主",
    "跑得快",
    "炸金花",
    "掼蛋",
    "四川麻将",
    "牛牛",
};

static const char *const k_game_slugs[PB_GAME_COUNT] = {
    "doudizhu",
    "paodekuai",
    "zhajinhua",
    "guandan",
    "mahjong",
    "niuniu",
};

/* Factory 底分 per game, from the lowest to the highest level.
 *
 * The numbers follow what the unit means in each ruleset, which is why they
 * cannot be one shared table:
 *   - Dou Dizhu   base_score x bid x multiplier   -> 1..10
 *   - Pao De Kuai base_score per card left        -> 1..10
 *   - Zhajinhua   ante (every call costs the ante) -> 5..50
 *   - Guandan     base_score per promoted level    -> 5..50
 *   - Mahjong     base_score per fan               -> 5..50
 *   - Niuniu      base_score x hand multiplier      -> 1..10 */
static const uint16_t k_game_stake_defaults[PB_GAME_COUNT][PB_STAKE_LEVELS] = {
    {1, 2, 5, 10},   /* doudizhu */
    {1, 2, 5, 10},   /* paodekuai */
    {5, 10, 20, 50}, /* zhajinhua */
    {5, 10, 20, 50}, /* guandan */
    {5, 10, 20, 50}, /* mahjong */
    {1, 2, 5, 10},   /* niuniu */
};

const char *pb_game_name(pb_game_id_t id)
{
    if (id < 0 || id >= PB_GAME_COUNT) {
        return "unknown";
    }
    return k_game_names[id];
}

const char *pb_game_slug(pb_game_id_t id)
{
    if (id < 0 || id >= PB_GAME_COUNT) {
        return "unknown";
    }
    return k_game_slugs[id];
}

pb_game_id_t pb_game_from_slug(const char *slug)
{
    if (!slug) {
        return PB_GAME_COUNT;
    }
    for (int i = 0; i < PB_GAME_COUNT; i++) {
        if (strcmp(slug, k_game_slugs[i]) == 0) {
            return (pb_game_id_t)i;
        }
    }
    return PB_GAME_COUNT;
}

void pb_config_defaults(pb_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->version = PB_CONFIG_VERSION;
    cfg->wifi_ssid[0] = '\0';
    cfg->wifi_password[0] = '\0';
    snprintf(cfg->hostname, sizeof(cfg->hostname), "partybox");
    cfg->ap_mode = PB_AP_FALLBACK;
    snprintf(cfg->ap_ssid, sizeof(cfg->ap_ssid), "PartyBox-Setup");
    snprintf(cfg->ap_password, sizeof(cfg->ap_password), "partybox");
    cfg->ap_max_clients = 8;
    /* Five minutes: long enough for a phone that went to sleep to come back,
     * short enough that a stale tab stops costing a socket. */
    cfg->idle_kick_minutes = 5;
    for (int g = 0; g < PB_GAME_COUNT; g++) {
        for (int i = 0; i < PB_STAKE_LEVELS; i++) {
            cfg->game_stake[g][i] = k_game_stake_defaults[g][i];
        }
    }
    cfg->robots_enabled = true;
    cfg->robot_confirm_required = true;
    cfg->robot_fill_delay_s = 15;
    cfg->max_rooms = 2;
    cfg->turn_seconds = 30;
    cfg->strict_rules = false;
    cfg->admin_token[0] = '\0';
    for (int i = 0; i < PB_GAME_COUNT; i++) {
        cfg->game_enabled[i] = true;
    }
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static uint8_t clamp_u8(long v, long lo, long hi)
{
    if (v < lo) {
        return (uint8_t)lo;
    }
    if (v > hi) {
        return (uint8_t)hi;
    }
    return (uint8_t)v;
}

bool pb_config_validate(pb_config_t *cfg)
{
    bool changed = false;
#define FIX(field, cond, value)      \
    do {                             \
        if (cond) {                  \
            (field) = (value);       \
            changed = true;          \
        }                            \
    } while (0)

    FIX(cfg->version, cfg->version != PB_CONFIG_VERSION, PB_CONFIG_VERSION);
    cfg->wifi_ssid[sizeof(cfg->wifi_ssid) - 1] = '\0';
    cfg->wifi_password[sizeof(cfg->wifi_password) - 1] = '\0';
    cfg->hostname[sizeof(cfg->hostname) - 1] = '\0';
    cfg->ap_ssid[sizeof(cfg->ap_ssid) - 1] = '\0';
    cfg->ap_password[sizeof(cfg->ap_password) - 1] = '\0';
    cfg->admin_token[sizeof(cfg->admin_token) - 1] = '\0';
    if (cfg->hostname[0] == '\0') {
        copy_str(cfg->hostname, sizeof(cfg->hostname), "partybox");
        changed = true;
    }
    if (cfg->ap_ssid[0] == '\0') {
        copy_str(cfg->ap_ssid, sizeof(cfg->ap_ssid), "PartyBox-Setup");
        changed = true;
    }
    if (strlen(cfg->ap_password) < 8) {
        copy_str(cfg->ap_password, sizeof(cfg->ap_password), "partybox");
        changed = true;
    }
    if (strlen(cfg->wifi_password) != 0 && strlen(cfg->wifi_password) < 8) {
        cfg->wifi_password[0] = '\0';
        changed = true;
    }
    for (int g = 0; g < PB_GAME_COUNT; g++) {
        for (int i = 0; i < PB_STAKE_LEVELS; i++) {
            if (cfg->game_stake[g][i] == 0) {
                cfg->game_stake[g][i] = k_game_stake_defaults[g][i];
                changed = true;
            } else if (cfg->game_stake[g][i] > PB_STAKE_MAX) {
                /* Keep settlement maths inside int32: 10000 x 3 (max bid) x
                 * 2^17 (multiplier cap) still fits with room to spare. */
                cfg->game_stake[g][i] = PB_STAKE_MAX;
                changed = true;
            }
        }
    }
    FIX(cfg->max_rooms, cfg->max_rooms < 1 || cfg->max_rooms > 2, cfg->max_rooms < 1 ? 1 : 2);
    FIX(cfg->ap_mode, cfg->ap_mode < PB_AP_OFF || cfg->ap_mode > PB_AP_ALWAYS, PB_AP_FALLBACK);
    FIX(cfg->ap_max_clients,
        cfg->ap_max_clients < 1 || cfg->ap_max_clients > PB_AP_MAX_CLIENTS_LIMIT,
        cfg->ap_max_clients < 1 ? 1 : PB_AP_MAX_CLIENTS_LIMIT);
    FIX(cfg->idle_kick_minutes, cfg->idle_kick_minutes > PB_IDLE_KICK_MAX_MINUTES,
        PB_IDLE_KICK_MAX_MINUTES);
    FIX(cfg->turn_seconds, cfg->turn_seconds < 10 || cfg->turn_seconds > 120,
        cfg->turn_seconds < 10 ? 10 : 120);
    FIX(cfg->robot_fill_delay_s, cfg->robot_fill_delay_s > 60,
        cfg->robot_fill_delay_s > 60 ? 60 : cfg->robot_fill_delay_s);
#undef FIX
    return changed;
}

static size_t config_to_json_impl(const pb_config_t *cfg, char *out, size_t cap, bool secrets)
{
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_obj_open(&j);
    pb_json_key(&j, "version");
    pb_json_int(&j, cfg->version);

    pb_json_key(&j, "wifi");
    pb_json_obj_open(&j);
    pb_json_key(&j, "ssid");
    pb_json_str(&j, cfg->wifi_ssid);
    if (secrets) {
        pb_json_key(&j, "password");
        pb_json_str(&j, cfg->wifi_password);
    }
    pb_json_key(&j, "password_set");
    pb_json_bool(&j, cfg->wifi_password[0] != '\0');
    pb_json_key(&j, "hostname");
    pb_json_str(&j, cfg->hostname);
    pb_json_key(&j, "ap_mode");
    pb_json_int(&j, cfg->ap_mode);
    /* Older admin pages only know this boolean; keep emitting it so a stale
     * cached page still renders the right switch state. */
    pb_json_key(&j, "ap_fallback");
    pb_json_bool(&j, cfg->ap_mode != PB_AP_OFF);
    pb_json_key(&j, "ap_max_clients");
    pb_json_int(&j, cfg->ap_max_clients);
    pb_json_key(&j, "idle_kick_minutes");
    pb_json_int(&j, cfg->idle_kick_minutes);
    pb_json_key(&j, "ap_ssid");
    pb_json_str(&j, cfg->ap_ssid);
    if (secrets) {
        pb_json_key(&j, "ap_password");
        pb_json_str(&j, cfg->ap_password);
    }
    pb_json_obj_close(&j);

    pb_json_key(&j, "table");
    pb_json_obj_open(&j);
    /* Per game stake tables: {"doudizhu":[1,2,5,10], ...}. The old flat
     * "stakes" array is still emitted as the Dou Dizhu table so an older
     * client keeps working, but it is no longer read back. */
    pb_json_key(&j, "stakes");
    pb_json_arr_open(&j);
    for (int i = 0; i < PB_STAKE_LEVELS; i++) {
        pb_json_int(&j, cfg->game_stake[PB_GAME_DOUDIZHU][i]);
    }
    pb_json_arr_close(&j);
    pb_json_key(&j, "game_stakes");
    pb_json_obj_open(&j);
    for (int g = 0; g < PB_GAME_COUNT; g++) {
        pb_json_key(&j, pb_game_slug((pb_game_id_t)g));
        pb_json_arr_open(&j);
        for (int i = 0; i < PB_STAKE_LEVELS; i++) {
            pb_json_int(&j, cfg->game_stake[g][i]);
        }
        pb_json_arr_close(&j);
    }
    pb_json_obj_close(&j);
    pb_json_key(&j, "robots_enabled");
    pb_json_bool(&j, cfg->robots_enabled);
    pb_json_key(&j, "robot_confirm_required");
    pb_json_bool(&j, cfg->robot_confirm_required);
    pb_json_key(&j, "robot_fill_delay_s");
    pb_json_int(&j, cfg->robot_fill_delay_s);
    pb_json_key(&j, "max_rooms");
    pb_json_int(&j, cfg->max_rooms);
    pb_json_key(&j, "turn_seconds");
    pb_json_int(&j, cfg->turn_seconds);
    pb_json_key(&j, "strict_rules");
    pb_json_bool(&j, cfg->strict_rules);
    if (secrets) {
        pb_json_key(&j, "admin_token");
        pb_json_str(&j, cfg->admin_token);
    }
    pb_json_key(&j, "admin_token_set");
    pb_json_bool(&j, cfg->admin_token[0] != '\0');
    pb_json_obj_close(&j);

    pb_json_key(&j, "games");
    pb_json_obj_open(&j);
    for (int i = 0; i < PB_GAME_COUNT; i++) {
        pb_json_key(&j, pb_game_slug((pb_game_id_t)i));
        pb_json_bool(&j, cfg->game_enabled[i]);
    }
    pb_json_obj_close(&j);
    pb_json_obj_close(&j);
    return pb_json_len(&j);
}

size_t pb_config_to_json(const pb_config_t *cfg, char *out, size_t cap)
{
    return config_to_json_impl(cfg, out, cap, false);
}

size_t pb_config_to_json_full(const pb_config_t *cfg, char *out, size_t cap)
{
    return config_to_json_impl(cfg, out, cap, true);
}

static bool parse_games(pb_config_t *cfg, const pb_jsonp_value_t *games)
{
    if (!games || games->type != PB_JSONP_OBJECT) {
        return false;
    }
    for (int i = 0; i < PB_GAME_COUNT; i++) {
        const pb_jsonp_value_t *v = pb_jsonp_get(games, pb_game_slug((pb_game_id_t)i));
        if (v && v->type == PB_JSONP_BOOL) {
            cfg->game_enabled[i] = v->boolean;
        }
    }
    return true;
}

bool pb_config_from_json(pb_config_t *cfg, const char *json)
{
    static pb_jsonp_pool_t pool;
    pb_jsonp_value_t *root = pb_jsonp_parse(&pool, json);
    if (!root || root->type != PB_JSONP_OBJECT) {
        return false;
    }

    const pb_jsonp_value_t *wifi = pb_jsonp_get(root, "wifi");
    if (wifi && wifi->type == PB_JSONP_OBJECT) {
        copy_str(cfg->wifi_ssid, sizeof(cfg->wifi_ssid), pb_jsonp_get_str(wifi, "ssid", cfg->wifi_ssid));
        const pb_jsonp_value_t *pw = pb_jsonp_get(wifi, "password");
        if (pw && pw->type == PB_JSONP_STRING) {
            copy_str(cfg->wifi_password, sizeof(cfg->wifi_password), pw->str);
        }
        copy_str(cfg->hostname, sizeof(cfg->hostname),
                 pb_jsonp_get_str(wifi, "hostname", cfg->hostname));
        /* `ap_mode` is the current field. A blob written by v2 only has the
         * boolean, where true meant "start the setup AP when joining fails",
         * i.e. exactly PB_AP_FALLBACK. */
        const pb_jsonp_value_t *mode = pb_jsonp_get(wifi, "ap_mode");
        if (mode && mode->type == PB_JSONP_NUMBER) {
            cfg->ap_mode = (pb_ap_mode_t)mode->number;
        } else {
            bool fallback = pb_jsonp_get_bool(wifi, "ap_fallback", cfg->ap_mode != PB_AP_OFF);
            cfg->ap_mode = fallback ? PB_AP_FALLBACK : PB_AP_OFF;
        }
        cfg->ap_max_clients =
            (uint8_t)pb_jsonp_get_int(wifi, "ap_max_clients", cfg->ap_max_clients);
        cfg->idle_kick_minutes =
            (uint8_t)pb_jsonp_get_int(wifi, "idle_kick_minutes", cfg->idle_kick_minutes);
        copy_str(cfg->ap_ssid, sizeof(cfg->ap_ssid), pb_jsonp_get_str(wifi, "ap_ssid", cfg->ap_ssid));
        const pb_jsonp_value_t *apw = pb_jsonp_get(wifi, "ap_password");
        if (apw && apw->type == PB_JSONP_STRING) {
            copy_str(cfg->ap_password, sizeof(cfg->ap_password), apw->str);
        }
    }

    const pb_jsonp_value_t *table = pb_jsonp_get(root, "table");
    if (table && table->type == PB_JSONP_OBJECT) {
        /* Per game tables first; the legacy flat "stakes" array (the per-game
         * layout did not exist when it was written) is then folded into the
         * Dou Dizhu row only, so an old NVS blob keeps a sensible value. */
        const pb_jsonp_value_t *tables = pb_jsonp_get(table, "game_stakes");
        if (tables && tables->type == PB_JSONP_OBJECT) {
            for (int g = 0; g < PB_GAME_COUNT; g++) {
                const pb_jsonp_value_t *row =
                    pb_jsonp_get(tables, pb_game_slug((pb_game_id_t)g));
                if (!row || row->type != PB_JSONP_ARRAY) {
                    continue;
                }
                int idx = 0;
                for (const pb_jsonp_value_t *v = row->first_child;
                     v && idx < PB_STAKE_LEVELS; v = v->next_sibling, idx++) {
                    if (v->type == PB_JSONP_NUMBER && v->number > 0) {
                        cfg->game_stake[g][idx] = (uint16_t)v->number;
                    }
                }
            }
        }
        const pb_jsonp_value_t *stakes = pb_jsonp_get(table, "stakes");
        if (stakes && stakes->type == PB_JSONP_ARRAY) {
            int idx = 0;
            for (const pb_jsonp_value_t *v = stakes->first_child; v && idx < PB_STAKE_LEVELS;
                 v = v->next_sibling, idx++) {
                if (v->type == PB_JSONP_NUMBER && v->number > 0) {
                    cfg->game_stake[PB_GAME_DOUDIZHU][idx] = (uint16_t)v->number;
                }
            }
        }
        cfg->robots_enabled = pb_jsonp_get_bool(table, "robots_enabled", cfg->robots_enabled);
        cfg->robot_confirm_required =
            pb_jsonp_get_bool(table, "robot_confirm_required", cfg->robot_confirm_required);
        cfg->robot_fill_delay_s =
            (uint8_t)pb_jsonp_get_int(table, "robot_fill_delay_s", cfg->robot_fill_delay_s);
        cfg->max_rooms = (uint8_t)pb_jsonp_get_int(table, "max_rooms", cfg->max_rooms);
        cfg->turn_seconds = (uint8_t)pb_jsonp_get_int(table, "turn_seconds", cfg->turn_seconds);
        cfg->strict_rules = pb_jsonp_get_bool(table, "strict_rules", cfg->strict_rules);
        const pb_jsonp_value_t *tok = pb_jsonp_get(table, "admin_token");
        if (tok && tok->type == PB_JSONP_STRING) {
            copy_str(cfg->admin_token, sizeof(cfg->admin_token), tok->str);
        }
    }

    parse_games(cfg, pb_jsonp_get(root, "games"));
    pb_config_validate(cfg);
    return true;
}

uint16_t pb_config_stake(const pb_config_t *cfg, pb_game_id_t game, uint8_t level)
{
    if (!cfg || game < 0 || game >= PB_GAME_COUNT) {
        return 0;
    }
    if (level >= PB_STAKE_LEVELS) {
        level = 0;
    }
    uint16_t v = cfg->game_stake[game][level];
    return v ? v : k_game_stake_defaults[game][level];
}
