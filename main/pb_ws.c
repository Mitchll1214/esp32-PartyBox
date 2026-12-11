#include "pb_ws.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "pb/json.h"
#include "pb/jsonp.h"
#include "pb/tiles.h"
#include "pb/utf8.h"
#include "pb_clients.h"
#include "pb_storage.h"

static const char *TAG = "pb_ws";

#define WS_MAX_CLIENTS 16
#define WS_MAX_FRAME 1024
#define WS_SCRATCH 16384
#define WS_LOCK_TIMEOUT_MS 2000

typedef struct {
    int fd;
    uint8_t conn; /* slot in the lobby, 0xFF when not registered */
} ws_client_t;

static httpd_handle_t s_server;
static pb_lobby_t *s_lobby;
static SemaphoreHandle_t s_lock;
static ws_client_t s_clients[WS_MAX_CLIENTS];
static int s_client_count;

/* Two scratch buffers: the lobby emits a message per connection, and the frame
 * is copied before another message can overwrite the shared buffer. */
static char s_scratch[WS_SCRATCH];
static char s_frame[WS_SCRATCH];

/* Returns true when the lock was taken. Callers that print false must not
 * touch s_lobby, s_clients or s_scratch: a timeout means another task still
 * owns them, and continuing would read or write a half updated lobby. */
bool pb_ws_lock(void)
{
    if (!s_lock) {
        return true; /* before register() there is no shared state yet */
    }
    return xSemaphoreTakeRecursive(s_lock, pdMS_TO_TICKS(WS_LOCK_TIMEOUT_MS)) == pdTRUE;
}

void pb_ws_unlock(void)
{
    if (s_lock) {
        xSemaphoreGiveRecursive(s_lock);
    }
}

int pb_ws_client_count(void)
{
    if (!pb_ws_lock()) {
        return 0; /* the status page shows zero rather than a torn count */
    }
    int n = s_client_count;
    pb_ws_unlock();
    return n;
}

bool pb_ws_peer(int sockfd, pb_ws_peer_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!pb_ws_lock()) {
        return false; /* a timed out lock means no answer, not a guess */
    }
    uint8_t conn = 0xFF;
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (s_clients[i].fd == sockfd) {
            conn = s_clients[i].conn;
            break;
        }
    }
    /* A connection only reaches the lobby table after hello; before that the
     * socket is a lurker by definition. */
    if (conn != 0xFF && s_lobby && conn < PB_MAX_CONNS && s_lobby->conns[conn].used) {
        const pb_conn_t *lc = &s_lobby->conns[conn];
        out->found = true;
        out->conn = conn;
        out->in_room = (lc->room != 0xFF);
        snprintf(out->name, sizeof(out->name), "%s", lc->name);
    }
    pb_ws_unlock();
    return out->found;
}

static ws_client_t *client_by_conn(uint8_t conn)
{
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (s_clients[i].fd >= 0 && s_clients[i].conn == conn) {
            return &s_clients[i];
        }
    }
    return NULL;
}

static void ws_send_frame(int fd, const char *text)
{
    if (fd < 0 || !text) {
        return;
    }
    httpd_ws_frame_t frame = {
        .type = HTTPD_WS_TYPE_TEXT,
        .payload = (uint8_t *)text,
        .len = strlen(text),
    };
    esp_err_t err = httpd_ws_send_frame_async(s_server, fd, &frame);
    if (err != ESP_OK) {
        ESP_LOGD(TAG, "send to fd %d failed: %s", fd, esp_err_to_name(err));
    }
}

/* Lobby sink: the lobby hands us a JSON string built in its own scratch buffer;
 * copy it into s_frame before writing so a nested send cannot clobber it. */
static void sink_send(void *ctx, uint8_t conn, const char *json)
{
    (void)ctx;
    ws_client_t *c = client_by_conn(conn);
    if (!c) {
        return;
    }
    size_t n = strlen(json);
    if (n >= sizeof(s_frame)) {
        n = sizeof(s_frame) - 1;
    }
    memcpy(s_frame, json, n);
    s_frame[n] = '\0';
    ws_send_frame(c->fd, s_frame);
}

static void sink_broadcast(void *ctx, uint8_t room, const char *json)
{
    (void)ctx;
    (void)room;
    size_t n = strlen(json);
    if (n >= sizeof(s_frame)) {
        n = sizeof(s_frame) - 1;
    }
    memcpy(s_frame, json, n);
    s_frame[n] = '\0';
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (s_clients[i].fd >= 0) {
            ws_send_frame(s_clients[i].fd, s_frame);
        }
    }
}

static void sink_recorded(void *ctx, uint8_t room, const pb_record_t *rec)
{
    (void)ctx;
    (void)room;
    if (rec) {
        pb_storage_append_record(rec);
    }
}

/* JSON text helper: the parser works in place, so handlers get a mutable copy. */
static bool msg_text(const pb_jsonp_value_t *root, const char *key, char *out, size_t cap)
{
    const char *s = pb_jsonp_get_str(root, key, NULL);
    if (!s) {
        return false;
    }
    /* Cut between characters. A nickname chopped in the middle of a character
     * is echoed to the browser inside a text frame, and a browser closes a
     * connection that receives text which is not valid UTF-8. Control
     * characters are dropped as well, so a name always fits a stored record. */
    pb_utf8_copy_name(out, cap, s);
    return true;
}

/* --- individual verbs (all called with the lock held) --------------------- */

static void handle_hello(int fd, const pb_jsonp_value_t *root)
{
    char name[PB_NAME_MAX] = {0};
    char token[PB_TOKEN_MAX] = {0};
    msg_text(root, "name", name, sizeof(name));
    msg_text(root, "token", token, sizeof(token));

    /* Drop the previous mapping for this fd, if any. */
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (s_clients[i].fd == fd && s_clients[i].conn != 0xFF) {
            pb_lobby_disconnect(s_lobby, s_clients[i].conn);
            s_clients[i].conn = 0xFF;
        }
    }

    uint8_t conn = pb_lobby_connect(s_lobby, name, token[0] ? token : NULL);
    if (conn == 0xFF) {
        const char *err = "{\"t\":\"error\",\"message\":\"服务器连接已满，请稍后再试\"}";
        ws_send_frame(fd, err);
        return;
    }
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (s_clients[i].fd == fd) {
            s_clients[i].conn = conn;
            break;
        }
    }

    pb_json_t j;
    pb_json_init(&j, s_scratch, sizeof(s_scratch));
    pb_json_obj_open(&j);
    pb_json_key(&j, "t");
    pb_json_str(&j, "hello");
    pb_json_key(&j, "token");
    pb_json_str(&j, s_lobby->conns[conn].token);
    pb_json_key(&j, "name");
    pb_json_str(&j, s_lobby->conns[conn].name);
    pb_json_key(&j, "conn");
    pb_json_int(&j, conn);
    pb_json_key(&j, "time");
    pb_json_int(&j, (long long)(esp_timer_get_time() / 1000));
    pb_json_key(&j, "games");
    pb_json_arr_open(&j);
    for (int g = 0; g < PB_GAME_COUNT; g++) {
        pb_json_obj_open(&j);
        pb_json_key(&j, "id");
        pb_json_str(&j, pb_game_slug((pb_game_id_t)g));
        pb_json_key(&j, "name");
        pb_json_str(&j, pb_game_name((pb_game_id_t)g));
        pb_json_key(&j, "enabled");
        pb_json_bool(&j, s_lobby->cfg.game_enabled[g]);
        pb_json_key(&j, "implemented");
        pb_json_bool(&j, pb_game_available((pb_game_id_t)g));
        uint8_t mn, mx;
        pb_game_seat_range((pb_game_id_t)g, &mn, &mx);
        pb_json_key(&j, "minSeats");
        pb_json_int(&j, mn);
        pb_json_key(&j, "maxSeats");
        pb_json_int(&j, mx);
        /* That game's own 底分 levels: the unit differs per ruleset, so the
         * lobby must not offer one shared table. */
        pb_json_key(&j, "stakes");
        pb_json_arr_open(&j);
        for (int i = 0; i < PB_STAKE_LEVELS; i++) {
            pb_json_int(&j, pb_config_stake(&s_lobby->cfg, (pb_game_id_t)g, (uint8_t)i));
        }
        pb_json_arr_close(&j);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    pb_json_key(&j, "you");
    pb_json_obj_open(&j);
    pb_json_key(&j, "room");
    if (s_lobby->conns[conn].room == 0xFF) {
        pb_json_null(&j);
    } else {
        pb_json_int(&j, s_lobby->conns[conn].room);
    }
    pb_json_key(&j, "seat");
    if (s_lobby->conns[conn].seat == 0xFF) {
        pb_json_null(&j);
    } else {
        pb_json_int(&j, s_lobby->conns[conn].seat);
    }
    pb_json_obj_close(&j);
    pb_json_obj_close(&j);
    if (!j.overflow) {
        ws_send_frame(fd, j.buf);
    }

    /* If the token restored a seat in a running room, re-send the state. */
    if (s_lobby->conns[conn].room != 0xFF) {
        pb_lobby_sync(s_lobby, s_lobby->conns[conn].room);
    }
}

static void handle_message(int fd, uint8_t conn, pb_jsonp_value_t *root)
{
    char t[24] = {0};
    if (!msg_text(root, "t", t, sizeof(t))) {
        return;
    }
    const char *err = NULL;

    if (strcmp(t, "hello") == 0) {
        handle_hello(fd, root);
        return;
    }
    if (conn == 0xFF) {
        ws_send_frame(fd, "{\"t\":\"error\",\"message\":\"请先发送 hello\"}");
        return;
    }
    if (strcmp(t, "rooms") == 0) {
        char out[2048];
        pb_lobby_rooms_json(s_lobby, out, sizeof(out));
        pb_json_t j;
        pb_json_init(&j, s_scratch, sizeof(s_scratch));
        pb_json_obj_open(&j);
        pb_json_key(&j, "t");
        pb_json_str(&j, "lobby");
        pb_json_key(&j, "rooms");
        pb_json_raw(&j, out);
        pb_json_obj_close(&j);
        ws_send_frame(fd, j.buf);
        return;
    }
    if (strcmp(t, "rename") == 0) {
        char name[PB_NAME_MAX] = {0};
        if (msg_text(root, "name", name, sizeof(name))) {
            pb_lobby_set_name(s_lobby, conn, name);
        }
        pb_lobby_sync(s_lobby, s_lobby->conns[conn].room);
        return;
    }
    if (strcmp(t, "create") == 0) {
        char slug[20] = {0};
        msg_text(root, "game", slug, sizeof(slug));
        pb_game_id_t game = pb_game_from_slug(slug);
        long seats = pb_jsonp_get_int(root, "seats", 0);
        /* A missing stake falls back to that game's lowest configured level:
         * the unit differs per ruleset, so one global default would be wrong. */
        long stake = pb_jsonp_get_int(root, "stake", pb_config_stake(&s_lobby->cfg, game, 0));
        if (game == PB_GAME_COUNT) {
            ws_send_frame(fd, "{\"t\":\"error\",\"message\":\"未知游戏\"}");
            return;
        }
        if (!pb_game_available(game)) {
            ws_send_frame(fd,
                          "{\"t\":\"error\",\"message\":\"该游戏尚未实现，无法创建房间\"}");
            return;
        }
        uint8_t room = pb_lobby_create_room(s_lobby, conn, game, (uint8_t)seats, (uint16_t)stake);
        if (room == 0xFF) {
            ws_send_frame(fd, "{\"t\":\"error\",\"message\":\"房间数量已达上限或游戏不可用\"}");
            return;
        }
        pb_lobby_sync(s_lobby, room);
        return;
    }
    if (strcmp(t, "join_room") == 0) {
        long room = pb_jsonp_get_int(root, "room", -1);
        if (room < 0 || !pb_lobby_join_room(s_lobby, conn, (uint8_t)room, &err)) {
            pb_json_t j;
            pb_json_init(&j, s_scratch, sizeof(s_scratch));
            pb_json_obj_open(&j);
            pb_json_key(&j, "t");
            pb_json_str(&j, "error");
            pb_json_key(&j, "message");
            pb_json_str(&j, err ? err : "无法加入房间");
            pb_json_obj_close(&j);
            ws_send_frame(fd, j.buf);
        }
        return;
    }
    if (strcmp(t, "leave_room") == 0) {
        pb_lobby_leave_room(s_lobby, conn);
        return;
    }
    if (strcmp(t, "ready") == 0) {
        bool ready = pb_jsonp_get_bool(root, "ready", true);
        if (!pb_lobby_set_ready(s_lobby, conn, ready, &err)) {
            pb_json_t j;
            pb_json_init(&j, s_scratch, sizeof(s_scratch));
            pb_json_obj_open(&j);
            pb_json_key(&j, "t");
            pb_json_str(&j, "error");
            pb_json_key(&j, "message");
            pb_json_str(&j, err ? err : "error");
            pb_json_obj_close(&j);
            ws_send_frame(fd, j.buf);
        }
        return;
    }
    if (strcmp(t, "start") == 0) {
        if (!pb_lobby_start(s_lobby, conn, &err)) {
            pb_json_t j;
            pb_json_init(&j, s_scratch, sizeof(s_scratch));
            pb_json_obj_open(&j);
            pb_json_key(&j, "t");
            pb_json_str(&j, "error");
            pb_json_key(&j, "message");
            pb_json_str(&j, err ? err : "error");
            pb_json_obj_close(&j);
            ws_send_frame(fd, j.buf);
        }
        return;
    }
    if (strcmp(t, "vote_robots") == 0) {
        bool accept = pb_jsonp_get_bool(root, "accept", false);
        if (!pb_lobby_vote_robots(s_lobby, conn, accept, &err)) {
            ws_send_frame(fd, "{\"t\":\"error\",\"message\":\"没有待确认的机器人请求\"}");
        }
        return;
    }
    if (strcmp(t, "action") == 0) {
        char action[16] = {0};
        if (!msg_text(root, "action", action, sizeof(action))) {
            return;
        }
        pb_cards_t cards = 0;
        pb_tiles_t tiles;
        pb_tiles_clear(&tiles);
        const pb_jsonp_value_t *arr = pb_jsonp_get(root, "cards");
        if (arr && arr->type == PB_JSONP_ARRAY) {
            for (const pb_jsonp_value_t *v = arr->first_child; v; v = v->next_sibling) {
                long id = (long)v->number;
                if (v->type == PB_JSONP_NUMBER && id >= 0 && id < PB_CARD_COUNT) {
                    cards |= pb_card_bit((uint8_t)id);
                    /* The same id is a valid tile kind, so the multi-deck games
                     * read the identical client message. */
                    pb_tiles_add(&tiles, (uint8_t)id, 1);
                }
            }
        }
        uint8_t value = (uint8_t)pb_jsonp_get_int(root, "value", 0);
        if (!pb_lobby_action(s_lobby, conn, action, cards, &tiles, value, &err)) {
            pb_json_t j;
            pb_json_init(&j, s_scratch, sizeof(s_scratch));
            pb_json_obj_open(&j);
            pb_json_key(&j, "t");
            pb_json_str(&j, "error");
            pb_json_key(&j, "message");
            pb_json_str(&j, err ? err : "操作被拒绝");
            pb_json_obj_close(&j);
            ws_send_frame(fd, j.buf);
        }
        return;
    }
    if (strcmp(t, "hint") == 0) {
        char out[2048];
        pb_lobby_hint(s_lobby, conn, out, sizeof(out));
        pb_json_t j;
        pb_json_init(&j, s_scratch, sizeof(s_scratch));
        pb_json_obj_open(&j);
        pb_json_key(&j, "t");
        pb_json_str(&j, "hint");
        pb_json_key(&j, "plays");
        pb_json_raw(&j, out);
        pb_json_obj_close(&j);
        ws_send_frame(fd, j.buf);
        return;
    }
    if (strcmp(t, "ping") == 0) {
        ws_send_frame(fd, "{\"t\":\"pong\"}");
        return;
    }
    ws_send_frame(fd, "{\"t\":\"error\",\"message\":\"未知指令\"}");
}

#define WS_FRAME_MAX 2048

static esp_err_t ws_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        /* Handshake: only from here on is this socket a real client rather than
         * a browser tab holding a bare TCP connection. */
        pb_clients_mark_ws(httpd_req_to_sockfd(req));
        return ESP_OK; /* handshake */
    }
    httpd_ws_frame_t frame = {0};
    esp_err_t err = httpd_ws_recv_frame(req, &frame, 0);
    if (err != ESP_OK) {
        return err;
    }
    /* A frame, even an empty one, is proof of life: it keeps the idle policy
     * from releasing a phone whose owner is actually using it. */
    pb_clients_touch(httpd_req_to_sockfd(req));
    if (frame.len == 0) {
        return ESP_OK;
    }
    if (frame.len > WS_FRAME_MAX) {
        return ESP_FAIL;
    }
    uint8_t *buf = (uint8_t *)calloc(1, frame.len + 1);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    frame.payload = buf;
    err = httpd_ws_recv_frame(req, &frame, frame.len);
    if (err != ESP_OK) {
        free(buf);
        return err;
    }

    if (!pb_ws_lock()) {
        /* Another task holds the lobby past the timeout. Dropping the frame
         * is safer than handling it without the lock. */
        ESP_LOGW(TAG, "ws message dropped: lock busy");
        free(buf);
        return ESP_ERR_TIMEOUT;
    }
    int fd = httpd_req_to_sockfd(req);
    uint8_t conn = 0xFF;
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (s_clients[i].fd == fd) {
            conn = s_clients[i].conn;
            break;
        }
    }
    if (frame.type == HTTPD_WS_TYPE_TEXT) {
        static pb_jsonp_pool_t pool;
        pb_jsonp_value_t *root = pb_jsonp_parse(&pool, (const char *)buf);
        if (!root) {
            ws_send_frame(fd, "{\"t\":\"error\",\"message\":\"消息不是合法 JSON\"}");
        } else if (root->type != PB_JSONP_OBJECT) {
            ws_send_frame(fd, "{\"t\":\"error\",\"message\":\"消息必须是对象\"}");
        } else {
            handle_message(fd, conn, root);
        }
    } else if (frame.type == HTTPD_WS_TYPE_CLOSE) {
        if (conn != 0xFF) {
            pb_lobby_disconnect(s_lobby, conn);
        }
    }
    pb_ws_unlock();
    free(buf);
    return ESP_OK;
}

esp_err_t pb_ws_open_callback(httpd_handle_t hd, int sockfd)
{
    if (pb_ws_lock()) {
        for (int i = 0; i < WS_MAX_CLIENTS; i++) {
            if (s_clients[i].fd < 0) {
                s_clients[i].fd = sockfd;
                s_clients[i].conn = 0xFF;
                s_client_count++;
                break;
            }
        }
        pb_ws_unlock();
    } else {
        /* No slot could be claimed; the socket still counts as a lurker below
         * so the idle policy can release it. */
        ESP_LOGW(TAG, "no ws slot for fd %d: lock busy", sockfd);
    }
    /* A new socket is a potential lurker: it counts against the budget from the
     * moment it is accepted, not from the moment it says hello. */
    pb_clients_on_open(sockfd);
    ESP_LOGI(TAG, "client connected (fd %d)", sockfd);
    (void)hd;
    /* Accept the connection even without a free WS slot: such a socket is still
     * counted as a lurker above, and pb_clients releases it when space or the
     * idle policy demands. Returning anything else makes httpd close it now. */
    return ESP_OK;
}

void pb_ws_close_callback(httpd_handle_t hd, int sockfd)
{
    bool locked = pb_ws_lock();
    uint8_t conn = 0xFF;
    if (locked) {
        for (int i = 0; i < WS_MAX_CLIENTS; i++) {
            if (s_clients[i].fd == sockfd) {
                conn = s_clients[i].conn;
                s_clients[i].fd = -1;
                s_clients[i].conn = 0xFF;
                if (s_client_count > 0) {
                    s_client_count--;
                }
                break;
            }
        }
        if (conn != 0xFF) {
            pb_lobby_disconnect(s_lobby, conn);
        }
        pb_ws_unlock();
    } else {
        /* The slot keeps a dead fd until the table is next rebuilt; the lobby
         * side is left to its own away timeout rather than touched unlocked. */
        ESP_LOGW(TAG, "close of fd %d without lock", sockfd);
    }
    /* Keep the device table in step: a phone that merely closed its socket but
     * is still associated with our AP stays listed, with its idle clock
     * running. */
    pb_clients_on_close(sockfd);
    /* httpd only calls close() itself when close_fn is NULL: httpd_sess_delete()
     * hands the socket to this callback instead. Without this the fd is leaked
     * on every disconnect, and with CONFIG_LWIP_MAX_SOCKETS=16 (13 of them
     * httpd sessions) the board stops accepting connections after a dozen
     * page loads. The fd may already be gone, so EBADF is expected. */
    close(sockfd);
    ESP_LOGI(TAG, "client disconnected (fd %d)", sockfd);
    (void)hd;
}

void pb_ws_notice(const char *message)
{
    if (!pb_ws_lock()) {
        ESP_LOGW(TAG, "notice dropped: lock busy"); /* s_scratch is not ours */
        return;
    }
    pb_json_t j;
    pb_json_init(&j, s_scratch, sizeof(s_scratch));
    pb_json_obj_open(&j);
    pb_json_key(&j, "t");
    pb_json_str(&j, "notice");
    pb_json_key(&j, "message");
    pb_json_str(&j, message ? message : "");
    pb_json_obj_close(&j);
    if (!j.overflow) {
        sink_broadcast(NULL, 0, j.buf);
    }
    pb_ws_unlock();
}

esp_err_t pb_ws_register(httpd_handle_t server, pb_lobby_t *lobby)
{
    s_server = server;
    s_lobby = lobby;
    if (!s_lock) {
        s_lock = xSemaphoreCreateRecursiveMutex();
    }
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        s_clients[i].fd = -1;
        s_clients[i].conn = 0xFF;
    }

    static pb_lobby_sink_t sink;
    sink.ctx = NULL;
    sink.send = sink_send;
    sink.broadcast = sink_broadcast;
    sink.recorded = sink_recorded;

    /* Wire the transport callbacks and hand the lobby a message buffer. The
     * lobby itself is created by main(); re-initialising it here would drop the
     * connections that are already seated. */
    s_lobby->sink = sink;
    s_lobby->scratch = s_scratch;
    s_lobby->scratch_cap = sizeof(s_scratch);

    static const httpd_uri_t ws_uri = {
        .uri = "/ws",
        .method = HTTP_GET,
        .handler = ws_handler,
        .user_ctx = NULL,
        .is_websocket = true,
        .handle_ws_control_frames = true,
        .supported_subprotocol = NULL,
    };
    return httpd_register_uri_handler(server, &ws_uri);
}

/* Exposed for main.c: the periodic driver for timers and robots. */
void pb_ws_tick(void)
{
    if (!pb_ws_lock()) {
        return; /* skip one 200 ms pass rather than tick an unlocked lobby */
    }
    pb_lobby_tick(s_lobby, (uint64_t)(esp_timer_get_time() / 1000));
    pb_ws_unlock();
}
