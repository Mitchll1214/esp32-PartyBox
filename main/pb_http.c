#include "pb_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "pb/json.h"
#include "pb/jsonp.h"
#include "pb/records.h"
#include "pb/utf8.h"
#include "pb_ota.h"
#include "pb_clients.h"
#include "pb_storage.h"
#include "pb_wifi.h"
#include "pb_ws.h"
#include "web_assets.h"

static const char *TAG = "pb_http";

/* Silent socket timeouts tolerated while reading a request body. Each one is
 * about the httpd recv timeout, so a handful is generous for a slow phone and
 * still bounds the wait for a client that has gone away. */
#define HTTPD_RECV_TIMEOUT_RETRIES 5

static pb_lobby_t *s_lobby;
static pb_config_t *s_cfg;
static httpd_handle_t s_server;
static char s_buf[8192];

httpd_handle_t pb_http_server(void)
{
    return s_server;
}

void pb_http_schedule_reboot(int delay_ms)
{
    pb_ws_notice("设备将在几秒后重启，请稍候重新连接");
    vTaskDelay(pdMS_TO_TICKS(delay_ms > 0 ? delay_ms : 1500));
    esp_restart();
}

/* --------------------------------------------------------------------------
 * helpers
 * -------------------------------------------------------------------------- */

static esp_err_t send_json(httpd_req_t *req, const char *json, const char *status)
{
    /* Every API response marks its socket as active, which is what keeps an
     * admin page that is being used from ever looking idle. */
    pb_clients_touch(httpd_req_to_sockfd(req));
    httpd_resp_set_status(req, status ? status : "200 OK");
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, (ssize_t)strlen(json));
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message)
{
    char out[256];
    pb_json_t j;
    pb_json_init(&j, out, sizeof(out));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, false);
    pb_json_key(&j, "error");
    pb_json_str(&j, message);
    pb_json_obj_close(&j);
    return send_json(req, out, status);
}

static bool admin_allowed(httpd_req_t *req)
{
    if (!s_cfg || s_cfg->admin_token[0] == '\0') {
        return true; /* open LAN mode */
    }
    char token[PB_TOKEN_MAX + 1] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-Admin-Token", token, sizeof(token)) != ESP_OK) {
        return false;
    }
    return strcmp(token, s_cfg->admin_token) == 0;
}

#define REQUIRE_ADMIN(req)                                                        \
    do {                                                                          \
        if (!admin_allowed(req)) {                                                \
            return send_error(req, "401 Unauthorized", "需要管理令牌");           \
        }                                                                         \
    } while (0)

/* Read the whole request body into `dst` (NUL terminated).
 *
 * A socket timeout is not fatal by itself: a slow link may need a few retries.
 * But `continue` without a bound means a client that goes away half way
 * through a POST keeps the one httpd task busy forever, and every other
 * request queues behind it. After HTTPD_RECV_TIMEOUT_RETRIES silent retries
 * the body is treated as lost. */
static int read_body(httpd_req_t *req, char *dst, size_t cap)
{
    if ((size_t)req->content_len >= cap) {
        return -1;
    }
    int received = 0;
    int timeouts = 0;
    while ((size_t)received < req->content_len) {
        int r = httpd_req_recv(req, dst + received, (size_t)(req->content_len) - (size_t)received);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts <= HTTPD_RECV_TIMEOUT_RETRIES) {
                continue;
            }
            ESP_LOGW(TAG, "body recv timed out %d times at %d/%d bytes", timeouts, received,
                     (int)req->content_len);
            return -1;
        }
        if (r <= 0) {
            return -1;
        }
        timeouts = 0; /* progress arrived: the retry budget is fresh */
        received += r;
    }
    dst[received] = '\0';
    return received;
}

/* --------------------------------------------------------------------------
 * status
 * -------------------------------------------------------------------------- */

static esp_err_t api_status(httpd_req_t *req)
{
    if (!pb_ws_lock()) {
        return send_error(req, "503 Service Unavailable", "服务器繁忙，请稍后再试");
    }
    /* Not on the stack: rooms + stats + json come to ~9 KiB, and the httpd
     * task runs on 8 KiB. The single httpd task serves one request at a time,
     * so one set of static buffers is safe (same reason as api_clients). */
    static char rooms[2048];
    pb_lobby_rooms_json(s_lobby, rooms, sizeof(rooms));
    static char stats[1024];
    pb_lobby_stats_json(s_lobby, stats, sizeof(stats));
    int clients = pb_ws_client_count();
    pb_ws_unlock();

    static char json[6144];
    pb_json_t j;
    pb_json_init(&j, json, sizeof(json));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, true);
    pb_json_key(&j, "device");
    pb_json_obj_open(&j);
    pb_json_key(&j, "version");
    pb_json_str(&j, pb_storage_app_version());
    pb_json_key(&j, "partition");
    pb_json_str(&j, pb_storage_running_partition());
    pb_json_key(&j, "ota");
    pb_json_str(&j, pb_storage_ota_status());
    pb_json_key(&j, "uptimeMs");
    pb_json_int(&j, (long long)(esp_timer_get_time() / 1000));
    pb_json_key(&j, "freeHeap");
    pb_json_int(&j, (long long)esp_get_free_heap_size());
    pb_json_key(&j, "clients");
    pb_json_int(&j, clients);
    pb_json_obj_close(&j);
    pb_json_key(&j, "wifi");
    pb_json_obj_open(&j);
    pb_json_key(&j, "state");
    pb_json_str(&j, pb_wifi_state_name(pb_wifi_state()));
    pb_json_key(&j, "ip");
    pb_json_str(&j, pb_wifi_ip());
    pb_json_key(&j, "apIp");
    pb_json_str(&j, pb_wifi_ap_ip());
    pb_json_key(&j, "rssi");
    pb_json_int(&j, pb_wifi_rssi());
    pb_json_obj_close(&j);
    pb_json_key(&j, "lobby");
    pb_json_raw(&j, stats);
    pb_json_key(&j, "roomList");
    pb_json_raw(&j, rooms);
    pb_json_key(&j, "games");
    pb_json_arr_open(&j);
    for (int g = 0; g < PB_GAME_COUNT; g++) {
        pb_json_obj_open(&j);
        pb_json_key(&j, "id");
        pb_json_str(&j, pb_game_slug((pb_game_id_t)g));
        pb_json_key(&j, "name");
        pb_json_str(&j, pb_game_name((pb_game_id_t)g));
        pb_json_key(&j, "enabled");
        pb_json_bool(&j, s_cfg->game_enabled[g]);
        pb_json_key(&j, "implemented");
        pb_json_bool(&j, pb_game_available((pb_game_id_t)g));
        uint8_t mn, mx;
        pb_game_seat_range((pb_game_id_t)g, &mn, &mx);
        pb_json_key(&j, "minSeats");
        pb_json_int(&j, mn);
        pb_json_key(&j, "maxSeats");
        pb_json_int(&j, mx);
        pb_json_key(&j, "stakes");
        pb_json_arr_open(&j);
        for (int i = 0; i < PB_STAKE_LEVELS; i++) {
            pb_json_int(&j, pb_config_stake(s_cfg, (pb_game_id_t)g, (uint8_t)i));
        }
        pb_json_arr_close(&j);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    pb_json_obj_close(&j);
    if (j.overflow) {
        return send_error(req, "500 Internal Server Error", "状态过大");
    }
    return send_json(req, json, "200 OK");
}

/* --------------------------------------------------------------------------
 * config
 * -------------------------------------------------------------------------- */

static esp_err_t api_config_get(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    char json[2048];
    pb_json_t j;
    pb_json_init(&j, json, sizeof(json));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, true);
    pb_json_key(&j, "config");
    char cfg_json[2048];
    pb_config_to_json(s_cfg, cfg_json, sizeof(cfg_json));
    pb_json_raw(&j, cfg_json);
    pb_json_obj_close(&j);
    if (j.overflow) {
        return send_error(req, "500 Internal Server Error", "配置过大");
    }
    return send_json(req, json, "200 OK");
}

static esp_err_t api_config_post(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    int n = read_body(req, s_buf, sizeof(s_buf));
    if (n <= 0) {
        return send_error(req, "400 Bad Request", "请求体为空或过大");
    }
    pb_config_t next = *s_cfg;
    if (!pb_config_from_json(&next, s_buf)) {
        return send_error(req, "400 Bad Request", "配置不是合法 JSON 对象");
    }
    /* Validate: reject unsupported values instead of silently changing them. */
    pb_config_t checked = next;
    pb_config_validate(&checked);
    pb_config_t tmp = next;
    if (pb_config_validate(&tmp)) {
        /* Values were clamped; tell the caller. */
        ESP_LOGW(TAG, "config values were clamped into range");
    }

    /* Any change to the radio settings has to reach the driver, not just the
     * credentials: switching the AP mode or its client limit from the admin
     * page must take effect without a reboot. pb_wifi_apply() compares the old
     * values itself, so calling it unconditionally would be correct but would
     * also churn the station link on every unrelated save. */
    bool wifi_changed = strcmp(next.wifi_ssid, s_cfg->wifi_ssid) != 0 ||
                        strcmp(next.wifi_password, s_cfg->wifi_password) != 0 ||
                        next.ap_mode != s_cfg->ap_mode ||
                        next.ap_max_clients != s_cfg->ap_max_clients ||
                        strcmp(next.ap_ssid, s_cfg->ap_ssid) != 0 ||
                        strcmp(next.ap_password, s_cfg->ap_password) != 0;
    *s_cfg = next;
    pb_storage_save_config(s_cfg);

    if (!pb_ws_lock()) {
        return send_error(req, "503 Service Unavailable", "服务器繁忙，请稍后再试");
    }
    pb_lobby_apply_config(s_lobby, s_cfg);
    pb_ws_unlock();

    /* The idle window is a policy field, so a save has to reach the table that
     * enforces it even when no Wi-Fi setting changed. */
    pb_clients_apply_config(s_cfg);

    if (wifi_changed) {
        pb_wifi_apply(s_cfg);
    }

    char json[512];
    pb_json_t j;
    pb_json_init(&j, json, sizeof(json));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, true);
    pb_json_key(&j, "saved");
    pb_json_bool(&j, true);
    pb_json_key(&j, "wifiApplied");
    pb_json_bool(&j, wifi_changed);
    pb_json_obj_close(&j);
    return send_json(req, json, "200 OK");
}

/* --------------------------------------------------------------------------
 * data endpoints
 * -------------------------------------------------------------------------- */

static esp_err_t api_rooms(httpd_req_t *req)
{
    if (!pb_ws_lock()) {
        return send_error(req, "503 Service Unavailable", "服务器繁忙，请稍后再试");
    }
    char rooms[2048];
    pb_lobby_rooms_json(s_lobby, rooms, sizeof(rooms));
    pb_ws_unlock();
    char json[2200];
    pb_json_t j;
    pb_json_init(&j, json, sizeof(json));
    pb_json_obj_open(&j);
    pb_json_key(&j, "rooms");
    pb_json_raw(&j, rooms);
    pb_json_obj_close(&j);
    return send_json(req, json, "200 OK");
}

static esp_err_t api_records(httpd_req_t *req)
{
    int limit = 20;
    char query[64];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char value[16];
        if (httpd_query_key_value(query, "limit", value, sizeof(value)) == ESP_OK) {
            limit = atoi(value);
            if (limit <= 0 || limit > PB_RECORD_CAPACITY) {
                limit = 20;
            }
        }
    }
    /* One record at a time instead of one buffer sized for the worst case: the
     * documented limit of 96 records cannot overflow anything, because each
     * entry is written straight to the socket. A record that does not fit the
     * staging buffer ends the list, and the closing brackets still make the
     * response parseable.
     *
     * Worst case per record: 8 seats, every name 23 control characters that
     * each expand to a six-byte \u00xx escape (~196 bytes per seat) plus the
     * header fields — about 1.7 KB, so 2048 leaves room to spare. */
    static char entry[2048];
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr_chunk(req, "{\"records\":[");
    bool first = true;
    for (int i = 0; i < limit && err == ESP_OK; i++) {
        if (!pb_ws_lock()) {
            break; /* the brackets below still close a shorter, valid array */
        }
        size_t n = pb_records_nth_json(&s_lobby->records, i, entry, sizeof(entry));
        pb_ws_unlock();
        if (n == 0) {
            break;
        }
        if (!first) {
            err = httpd_resp_sendstr_chunk(req, ",");
        }
        if (err == ESP_OK) {
            err = httpd_resp_send_chunk(req, entry, (ssize_t)n);
        }
        first = false;
    }
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, "]}");
    }
    httpd_resp_send_chunk(req, NULL, 0);
    pb_clients_touch(httpd_req_to_sockfd(req));
    return err;
}

static esp_err_t api_leaderboard(httpd_req_t *req)
{
    char json[2048];
    if (!pb_ws_lock()) {
        return send_error(req, "503 Service Unavailable", "服务器繁忙，请稍后再试");
    }
    pb_lobby_leaderboard_json(s_lobby, json, sizeof(json), 10, 50);
    pb_ws_unlock();
    return send_json(req, json, "200 OK");
}

/* Names that still own at least one stored record: the picker on the admin
 * page is built from this so an operator cannot mistype a name and silently
 * clear nothing. */
static esp_err_t api_record_names(httpd_req_t *req)
{
    /* Worst case a name stores PB_RECORD_NAME-1 bytes and every byte may need a
     * six-byte \u00xx escape, so 24 names need ~3.4 KB. Sized once, statically:
     * the httpd task stack is far too small for this. */
    static char names[4096];
    if (!pb_ws_lock()) {
        return send_error(req, "503 Service Unavailable", "服务器繁忙，请稍后再试");
    }
    pb_lobby_record_names_json(s_lobby, names, sizeof(names), 24);
    pb_ws_unlock();
    pb_clients_touch(httpd_req_to_sockfd(req));
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr_chunk(req, "{\"ok\":true,\"names\":");
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, names);
    }
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, "}");
    }
    httpd_resp_send_chunk(req, NULL, 0);
    return err;
}

/* POST {"name":"alice"} resets that player's history; {"name":""} wipes every
 * record. The ring lives in RAM and the file is append only, so the file is
 * rewritten from the edited ring. */
static esp_err_t api_records_clear(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    int n = read_body(req, s_buf, sizeof(s_buf));
    if (n <= 0) {
        return send_error(req, "400 Bad Request", "请求体为空或过大");
    }
    static pb_jsonp_pool_t pool;
    pb_jsonp_value_t *root = pb_jsonp_parse(&pool, s_buf);
    if (!root || root->type != PB_JSONP_OBJECT) {
        return send_error(req, "400 Bad Request", "请求体不是合法 JSON 对象");
    }
    const char *name = pb_jsonp_get_str(root, "name", NULL);
    if (!name) {
        return send_error(req, "400 Bad Request", "缺少 name 字段");
    }
    /* Cut between characters: the name is echoed back in the response. Names
     * are stored without control characters, so a request has to be normalised
     * the same way or it would match nothing. */
    char target[PB_RECORD_NAME];
    pb_utf8_copy_name(target, sizeof(target), name);
    bool wipe_all = target[0] == '\0';

    if (!pb_ws_lock()) {
        return send_error(req, "503 Service Unavailable", "服务器繁忙，请稍后再试");
    }
    int touched = pb_lobby_clear_player_records(s_lobby, target);
    bool persisted = pb_storage_rewrite_records(&s_lobby->records);
    pb_ws_unlock();

    char json[320];
    pb_json_t j;
    pb_json_init(&j, json, sizeof(json));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, true);
    pb_json_key(&j, "name");
    pb_json_str(&j, target);
    pb_json_key(&j, "cleared");
    pb_json_int(&j, touched);
    pb_json_key(&j, "persisted");
    pb_json_bool(&j, persisted);
    pb_json_key(&j, "message");
    if (wipe_all) {
        pb_json_str(&j, "已清空全部战绩");
    } else if (touched == 0) {
        pb_json_str(&j, "没有找到该玩家的战绩");
    } else {
        pb_json_str(&j, "已清除该玩家的战绩");
    }
    pb_json_obj_close(&j);
    if (j.overflow) {
        return send_error(req, "500 Internal Server Error", "响应过大");
    }
    pb_ws_notice(wipe_all ? "战绩已被管理员清空" : "一位玩家的战绩已被管理员重置");
    return send_json(req, json, "200 OK");
}

static esp_err_t api_wifi_scan(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    char out[3072];
    pb_json_t j;
    pb_json_init(&j, out, sizeof(out));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, true);
    pb_json_key(&j, "networks");
    pb_json_arr_open(&j);
    uint16_t count = 0;
    wifi_scan_config_t scan = {0};
    if (esp_wifi_scan_start(&scan, true) == ESP_OK) {
        wifi_ap_record_t *records = calloc(24, sizeof(wifi_ap_record_t));
        if (records) {
            count = 24;
            if (esp_wifi_scan_get_ap_records(&count, records) == ESP_OK) {
                for (int i = 0; i < count; i++) {
                    pb_json_obj_open(&j);
                    pb_json_key(&j, "ssid");
                    pb_json_str(&j, (const char *)records[i].ssid);
                    pb_json_key(&j, "rssi");
                    pb_json_int(&j, records[i].rssi);
                    pb_json_key(&j, "secure");
                    pb_json_bool(&j, records[i].authmode != WIFI_AUTH_OPEN);
                    pb_json_obj_close(&j);
                }
            }
            free(records);
        }
    }
    pb_json_arr_close(&j);
    pb_json_obj_close(&j);
    if (j.overflow) {
        return send_error(req, "500 Internal Server Error", "扫描结果过大");
    }
    return send_json(req, out, "200 OK");
}

static esp_err_t api_restart(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    send_json(req, "{\"ok\":true,\"message\":\"重启中\"}", "200 OK");
    pb_http_schedule_reboot(800);
    return ESP_OK;
}

static esp_err_t api_factory_reset(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    pb_storage_clear_all();
    send_json(req, "{\"ok\":true,\"message\":\"已清除配置，即将重启\"}", "200 OK");
    pb_http_schedule_reboot(800);
    return ESP_OK;
}

/* --------------------------------------------------------------------------
 * online devices
 * -------------------------------------------------------------------------- */

/* GET /api/clients - the joined device table (see pb_clients.h). */
static esp_err_t api_clients(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    /* Not on the stack: the httpd task runs on 8 KiB, and a full 16-entry table
     * needs ~4 KiB of JSON. One static buffer is safe because requests are
     * served one at a time by that task. */
    static char json[6144];
    pb_clients_json(json, sizeof(json));
    return send_json(req, json, "200 OK");
}

/* POST /api/clients/kick {"id":"mac:aa:bb:..","blockSeconds":120}
 *
 * `blockSeconds` is optional; 0 lets the device come straight back, which is
 * only useful for testing - a phone that remembers the network reassociates in
 * seconds, so a kick without a block looks like nothing happened. */
static esp_err_t api_clients_kick(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    int n = read_body(req, s_buf, sizeof(s_buf));
    if (n <= 0) {
        return send_error(req, "400 Bad Request", "请求体为空或过大");
    }
    static pb_jsonp_pool_t pool;
    pb_jsonp_value_t *root = pb_jsonp_parse(&pool, s_buf);
    if (!root || root->type != PB_JSONP_OBJECT) {
        return send_error(req, "400 Bad Request", "请求体不是合法 JSON 对象");
    }
    const char *id = pb_jsonp_get_str(root, "id", NULL);
    if (!id || !id[0]) {
        return send_error(req, "400 Bad Request", "缺少 id 字段");
    }
    int block = (int)pb_jsonp_get_int(root, "blockSeconds", (long long)PB_CLIENT_KICK_BLOCK_SECONDS);
    if (block < 0) {
        block = 0;
    }
    if (block > 3600) {
        block = 3600;
    }
    /* Never close the admin page's own socket: the caller would not see the
     * result of the action they just took. */
    const bool ok = pb_clients_kick(id, httpd_req_to_sockfd(req), (uint32_t)block);

    char json[320];
    pb_json_t j;
    pb_json_init(&j, json, sizeof(json));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, ok);
    pb_json_key(&j, "message");
    if (ok) {
        pb_json_str(&j, block > 0 ? "已断线，并在拉黑窗口内拒绝重连" : "已断开该设备");
    } else {
        pb_json_str(&j, "找不到该设备，或它已经离线");
    }
    pb_json_obj_close(&j);
    return send_json(req, json, ok ? "200 OK" : "404 Not Found");
}

/* POST /api/clients/release - run the idle policy once, now. */
static esp_err_t api_clients_release(httpd_req_t *req)
{
    REQUIRE_ADMIN(req);
    const int closed = pb_clients_release_idle();
    char json[256];
    pb_json_t j;
    pb_json_init(&j, json, sizeof(json));
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, true);
    pb_json_key(&j, "closed");
    pb_json_int(&j, closed);
    pb_json_obj_close(&j);
    return send_json(req, json, "200 OK");
}

/* --------------------------------------------------------------------------
 * static web client
 * -------------------------------------------------------------------------- */

static esp_err_t serve_asset(httpd_req_t *req, const char *name)
{
    const pb_web_asset_t *asset = pb_web_asset_find(name);
    if (!asset) {
        return send_error(req, "404 Not Found", "页面不存在");
    }
    httpd_resp_set_type(req, asset->mime);
    httpd_resp_set_hdr(req, "Cache-Control", asset->cache == 0 ? "no-store" : "max-age=600");
    if (asset->gzip) {
        httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    }
    return httpd_resp_send(req, (const char *)asset->data, (ssize_t)asset->len);
}

static esp_err_t root_handler(httpd_req_t *req)
{
    return serve_asset(req, "index.html");
}

static esp_err_t admin_handler(httpd_req_t *req)
{
    return serve_asset(req, "admin.html");
}

static esp_err_t wildcard_handler(httpd_req_t *req)
{
    const char *path = req->uri;
    while (*path == '/') {
        path++;
    }
    if (path[0] == '\0') {
        return serve_asset(req, "index.html");
    }
    /* Simple path traversal guard. */
    if (strstr(path, "..") != NULL) {
        return send_error(req, "400 Bad Request", "非法路径");
    }
    esp_err_t err = serve_asset(req, path);
    if (err == ESP_ERR_NOT_FOUND) {
        return serve_asset(req, "index.html"); /* SPA fallback */
    }
    return err;
}

/* --------------------------------------------------------------------------
 * registration
 * -------------------------------------------------------------------------- */

esp_err_t pb_http_start(pb_lobby_t *lobby, pb_config_t *cfg)
{
    s_lobby = lobby;
    s_cfg = cfg;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 24;
    /* Eight players plus the admin page and a few control frames: the default
     * (7) is too small for an 8-seat table. */
    config.max_open_sockets = 13;
    config.backlog_conn = 13;
    /* LRU purge must stay off. When the socket table fills, esp_http_server
     * closes the *least recently active* session - which is a player whose
     * phone locked, not the browser tab that never joined a game. The client
     * will then reconnect automatically, be purged again, and the table churns
     * while the real player keeps losing their seat. pb_clients.* makes that
     * decision instead, with a seated player never evicted. */
    config.lru_purge_enable = false;
    config.stack_size = 8192;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;
    config.uri_match_fn = httpd_uri_match_wildcard;
    /* Without these the WebSocket client table is never filled and every
     * outgoing frame is silently dropped. */
    config.open_fn = pb_ws_open_callback;
    config.close_fn = pb_ws_close_callback;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed: %s", esp_err_to_name(err));
        return err;
    }

    /* The WebSocket endpoint has to be registered before the catch-all route
     * at the end of the table below. httpd_register_uri_handler() rejects a
     * handler when any already registered template matches the new URI, and
     * that catch-all template (wildcard matching is on) matches every path -
     * including "/ws". Registering it afterwards returns
     * ESP_ERR_HTTPD_HANDLER_EXISTS and silently leaves the board with no
     * WebSocket at all. */
    err = pb_ws_register(s_server, lobby);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "websocket register failed: %s", esp_err_to_name(err));
    }

    static const httpd_uri_t routes[] = {
        {.uri = "/api/status", .method = HTTP_GET, .handler = api_status},
        {.uri = "/api/config", .method = HTTP_GET, .handler = api_config_get},
        {.uri = "/api/config", .method = HTTP_POST, .handler = api_config_post},
        {.uri = "/api/rooms", .method = HTTP_GET, .handler = api_rooms},
        {.uri = "/api/records", .method = HTTP_GET, .handler = api_records},
        {.uri = "/api/leaderboard", .method = HTTP_GET, .handler = api_leaderboard},
        {.uri = "/api/records/names", .method = HTTP_GET, .handler = api_record_names},
        {.uri = "/api/records/clear", .method = HTTP_POST, .handler = api_records_clear},
        {.uri = "/api/wifi/scan", .method = HTTP_GET, .handler = api_wifi_scan},
        {.uri = "/api/clients", .method = HTTP_GET, .handler = api_clients},
        {.uri = "/api/clients/kick", .method = HTTP_POST, .handler = api_clients_kick},
        {.uri = "/api/clients/release", .method = HTTP_POST, .handler = api_clients_release},
        {.uri = "/api/restart", .method = HTTP_POST, .handler = api_restart},
        {.uri = "/api/factory-reset", .method = HTTP_POST, .handler = api_factory_reset},
        {.uri = "/admin", .method = HTTP_GET, .handler = admin_handler},
        {.uri = "/", .method = HTTP_GET, .handler = root_handler},
        {.uri = "/*", .method = HTTP_GET, .handler = wildcard_handler},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        err = httpd_register_uri_handler(s_server, &routes[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: %s", routes[i].uri, esp_err_to_name(err));
        }
    }

    /* The client table has to exist before the first request: open_fn and
     * close_fn call into it from the httpd task. */
    pb_clients_init(s_server, lobby, s_cfg, config.max_open_sockets);
    err = pb_ota_register(s_server, s_cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ota register failed: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "http server on port 80, %u web assets",
             (unsigned)pb_web_asset_count());
    return ESP_OK;
}
