#include "pb_clients.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"

#include "pb/client.h"
#include "pb/json.h"
#include "pb_wifi.h"
#include "pb_ws.h"

static const char *TAG = "pb_clients";

/* One joined entry per device. The four sources below are re-read on every
 * poll, so the table is a cache of the truth rather than the truth itself. */
static httpd_handle_t s_server;
static pb_lobby_t *s_lobby;
static pb_client_t s_clients[PB_CLIENT_MAX];
static uint8_t s_idle_minutes;
/* httpd's max_open_sockets, reported to the admin page so "12 of 13 in use"
 * is visible before the table runs out. */
static int s_socket_limit;
static bool s_inited;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) {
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

/* --------------------------------------------------------------------------
 * table bookkeeping
 * -------------------------------------------------------------------------- */

static pb_client_t *slot_for_fd(int sockfd)
{
    if (sockfd < 0) {
        return NULL;
    }
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        if (s_clients[i].used && s_clients[i].sockfd == sockfd) {
            return &s_clients[i];
        }
    }
    return NULL;
}

/* AP-only slots are keyed by MAC, because they never own a socket. */
static pb_client_t *slot_for_mac(const uint8_t mac[PB_CLIENT_MAC_LEN])
{
    if (!mac) {
        return NULL;
    }
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        if (s_clients[i].used && !s_clients[i].ap_only &&
            memcmp(s_clients[i].mac, mac, PB_CLIENT_MAC_LEN) == 0) {
            return &s_clients[i];
        }
    }
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        if (s_clients[i].used && s_clients[i].ap_only &&
            memcmp(s_clients[i].mac, mac, PB_CLIENT_MAC_LEN) == 0) {
            return &s_clients[i];
        }
    }
    return NULL;
}

static pb_client_t *slot_alloc(void)
{
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        if (!s_clients[i].used) {
            memset(&s_clients[i], 0, sizeof(s_clients[i]));
            s_clients[i].used = true;
            s_clients[i].sockfd = -1;
            s_clients[i].aid = 0xFF;
            return &s_clients[i];
        }
    }
    return NULL;
}

static void slot_free(pb_client_t *c)
{
    if (c) {
        memset(c, 0, sizeof(*c));
        c->sockfd = -1;
        c->aid = 0xFF;
    }
}

/* --------------------------------------------------------------------------
 * lifecycle
 * -------------------------------------------------------------------------- */

void pb_clients_init(httpd_handle_t server, pb_lobby_t *lobby, const pb_config_t *cfg,
                     int socket_limit)
{
    s_server = server;
    s_lobby = lobby;
    s_idle_minutes = cfg ? cfg->idle_kick_minutes : 0;
    s_socket_limit = socket_limit > 0 ? socket_limit : 0;
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        slot_free(&s_clients[i]);
    }
    s_inited = true;
    ESP_LOGI(TAG, "client table ready: %d slots, %d sockets, idle release after %u min",
             PB_CLIENT_MAX, s_socket_limit, (unsigned)s_idle_minutes);
}

void pb_clients_apply_config(const pb_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    if (s_idle_minutes != cfg->idle_kick_minutes) {
        s_idle_minutes = cfg->idle_kick_minutes;
        ESP_LOGI(TAG, "idle release window -> %u min", (unsigned)s_idle_minutes);
    }
}

uint8_t pb_clients_idle_minutes(void)
{
    return s_idle_minutes;
}

void pb_clients_on_open(int sockfd)
{
    if (!s_inited || sockfd < 0) {
        return;
    }
    pb_client_t *c = slot_for_fd(sockfd);
    if (!c) {
        c = slot_alloc();
    }
    if (!c) {
        /* Table full: the socket still works, it just is not tracked. The
         * eviction pass will make room on the next poll. */
        ESP_LOGW(TAG, "client table full, fd %d untracked", sockfd);
        return;
    }
    c->used = true;
    c->sockfd = sockfd;
    c->ws_attached = false;
    c->seated = false;
    c->ap_only = false;
    c->last_activity_ms = now_ms();
    /* assoc_ms stays 0 here: it means "when the device joined the AP", which
     * only the poll can find out. */
}

void pb_clients_on_close(int sockfd)
{
    if (!s_inited || sockfd < 0) {
        return;
    }
    pb_client_t *c = slot_for_fd(sockfd);
    if (!c) {
        return;
    }
    if (!pb_wifi_ap_active() || c->aid == 0xFF) {
        /* Station mode, or the socket was never tied to an association: there
         * is nothing left to track. */
        slot_free(c);
        return;
    }
    /* The phone closed its last socket but is still associated with our AP.
     * Keep the slot - clock and all - and demote it to an AP-only entry, so an
     * idle squatter's window keeps running instead of restarting every time a
     * connection is closed. */
    c->ap_only = true;
    c->sockfd = -1;
    c->ws_attached = false;
    c->seated = false;
    c->name[0] = '\0';
}

void pb_clients_touch(int sockfd)
{
    if (!s_inited || sockfd < 0) {
        return;
    }
    pb_client_t *c = slot_for_fd(sockfd);
    if (c) {
        c->last_activity_ms = now_ms();
    }
}

void pb_clients_mark_ws(int sockfd)
{
    if (!s_inited || sockfd < 0) {
        return;
    }
    pb_client_t *c = slot_for_fd(sockfd);
    if (!c) {
        pb_clients_on_open(sockfd);
        c = slot_for_fd(sockfd);
    }
    if (c) {
        c->ws_attached = true;
        c->last_activity_ms = now_ms();
    }
}

int pb_clients_live(void)
{
    return pb_client_count_live(s_clients, PB_CLIENT_MAX);
}

/* --------------------------------------------------------------------------
 * the poll: join the four sources
 * -------------------------------------------------------------------------- */

/* One AP station with the IP its DHCP lease holds. Filled from the driver and
 * the DHCP server, which is the only way to learn a MAC at all. */
#define PB_AP_SNAP 10

typedef struct {
    uint8_t mac[PB_CLIENT_MAC_LEN];
    int8_t rssi;
    uint16_t aid;
    /* Association clock, carried over from the Wi-Fi event log. 0 means the
     * driver has no record of when the station joined. */
    uint32_t assoc_ms;
    char ip[PB_CLIENT_IP_MAX];
} ap_snap_t;

static int snap_stations(ap_snap_t *out, int cap)
{
    if (!pb_wifi_ap_active() || !out || cap <= 0) {
        return 0;
    }
    pb_wifi_ap_sta_t sta[PB_AP_SNAP];
    int n = pb_wifi_ap_stations(sta, PB_AP_SNAP < cap ? PB_AP_SNAP : cap);
    if (n <= 0) {
        return 0;
    }
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    for (int i = 0; i < n; i++) {
        memcpy(out[i].mac, sta[i].mac, PB_CLIENT_MAC_LEN);
        out[i].rssi = sta[i].rssi;
        out[i].aid = sta[i].aid;
        out[i].assoc_ms = sta[i].assoc_ms;
        out[i].ip[0] = '\0';
        if (ap) {
            esp_netif_pair_mac_ip_t pair;
            memset(&pair, 0, sizeof(pair));
            memcpy(pair.mac, sta[i].mac, PB_CLIENT_MAC_LEN);
            if (esp_netif_dhcps_get_clients_by_mac(ap, 1, &pair) == ESP_OK &&
                pair.ip.addr != 0) {
                snprintf(out[i].ip, sizeof(out[i].ip), IPSTR, IP2STR(&pair.ip));
            }
        }
    }
    return n;
}

/* getpeername is the only way to learn the IP of an already accepted socket:
 * esp_http_server does not expose it. */
static void socket_peer_ip(int sockfd, char *out, size_t cap)
{
    out[0] = '\0';
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    if (getpeername(sockfd, (struct sockaddr *)&addr, &len) != 0) {
        return;
    }
    uint32_t ip = ntohl(addr.sin_addr.s_addr);
    snprintf(out, cap, "%u.%u.%u.%u", (unsigned)((ip >> 24) & 0xFF),
             (unsigned)((ip >> 16) & 0xFF), (unsigned)((ip >> 8) & 0xFF),
             (unsigned)(ip & 0xFF));
}

static void refresh_seat_state(pb_client_t *c)
{
    c->seated = false;
    c->name[0] = '\0';
    if (c->sockfd < 0) {
        return;
    }
    pb_ws_peer_t peer;
    if (!pb_ws_peer(c->sockfd, &peer)) {
        return;
    }
    /* A player whose phone locked but whose seat is held is still a player:
     * in_room means the lobby is keeping a place for them, so the idle policy
     * must leave the socket alone. */
    c->seated = peer.in_room;
    copy_str(c->name, sizeof(c->name), peer.name);
}

/* Release what the policy no longer wants.
 *
 * `include_assoc` extends the pass to the Wi-Fi association of AP-only slots.
 * Automatic polling always wants that (a phone that joined the network and
 * never played is the case this whole module exists for); the manual "release
 * sockets" button does not, because an admin asking to free sockets should not
 * silently deauthenticate phones that are behaving. */
static int release_idle(uint32_t now, bool include_assoc);

void pb_clients_poll(void)
{
    if (!s_inited || !s_server) {
        return;
    }
    const uint32_t now = now_ms();

    /* 1. Which sockets does httpd hold? Anything outside this list is gone. */
    int fds[PB_CLIENT_MAX];
    size_t nfds = PB_CLIENT_MAX;
    memset(fds, 0, sizeof(fds));
    if (httpd_get_client_list(s_server, &nfds, fds) != ESP_OK) {
        nfds = 0;
    }
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        pb_client_t *c = &s_clients[i];
        if (!c->used || c->sockfd < 0) {
            continue;
        }
        bool alive = false;
        for (size_t k = 0; k < nfds; k++) {
            if (fds[k] == c->sockfd) {
                alive = true;
                break;
            }
        }
        if (!alive) {
            slot_free(c);
        }
    }

    /* 2. Reconcile the stations associated with our AP against the sockets.
     *
     * A socket can only be tied to a MAC when the AP itself handed out the
     * address, so the join key is the DHCP lease: a socket whose peer IP equals
     * a station's lease is that station. Anything left over is a device that
     * joined the Wi-Fi and never opened the game - the squatting case. */
    ap_snap_t snap[PB_AP_SNAP];
    int ns = snap_stations(snap, PB_AP_SNAP);

    for (int s = 0; s < ns; s++) {
        pb_client_t *c = slot_for_mac(snap[s].mac);
        if (!c && snap[s].ip[0]) {
            /* The socket is already in the table but has no MAC yet: adopt it
             * instead of listing the same phone twice. */
            for (int i = 0; i < PB_CLIENT_MAX; i++) {
                pb_client_t *sock = &s_clients[i];
                if (sock->used && sock->sockfd >= 0 && !sock->ap_only &&
                    strcmp(sock->ip, snap[s].ip) == 0) {
                    memcpy(sock->mac, snap[s].mac, PB_CLIENT_MAC_LEN);
                    c = sock;
                    break;
                }
            }
        }
        if (!c) {
            c = slot_alloc();
            if (!c) {
                continue;
            }
            c->ap_only = true;
            c->sockfd = -1;
            memcpy(c->mac, snap[s].mac, PB_CLIENT_MAC_LEN);
            /* The association clock comes from the Wi-Fi event log. Starting it
             * here would reset the window on every poll and nothing would ever
             * be released. */
            c->assoc_ms = snap[s].assoc_ms ? snap[s].assoc_ms : now;
            c->last_activity_ms = c->assoc_ms;
        }
        copy_str(c->ip, sizeof(c->ip), snap[s].ip);
        c->rssi = snap[s].rssi;
        c->aid = (uint8_t)(snap[s].aid > 0xFE ? 0xFF : snap[s].aid);
        if (c->sockfd >= 0) {
            c->ap_only = false;
        }
        if (snap[s].assoc_ms) {
            c->assoc_ms = snap[s].assoc_ms;
        } else if (c->assoc_ms == 0) {
            c->assoc_ms = now;
        }
    }

    /* 3. Fill in what the socket itself can tell us. getpeername() is the only
     * source of a peer address, and in station mode it is the only identity a
     * client has at all. */
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        pb_client_t *c = &s_clients[i];
        if (!c->used || c->sockfd < 0) {
            continue;
        }
        if (c->ip[0] == '\0') {
            socket_peer_ip(c->sockfd, c->ip, sizeof(c->ip));
        }
        if (c->assoc_ms == 0) {
            c->assoc_ms = now;
        }
        refresh_seat_state(c);
    }

    /* 4. Association bookkeeping for the AP-only slots has no seat to keep. */
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        if (s_clients[i].used && s_clients[i].ap_only) {
            s_clients[i].seated = false;
        }
    }

    release_idle(now, true /* also reclaim idle Wi-Fi associations */);
}

static void close_socket(int sockfd)
{
    if (sockfd < 0) {
        return;
    }
    esp_err_t err = httpd_sess_trigger_close(s_server, sockfd);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "close fd %d failed: %s", sockfd, esp_err_to_name(err));
    }
}

static int release_idle(uint32_t now, bool include_assoc)
{
    if (s_idle_minutes == 0) {
        return 0;
    }
    const uint32_t idle = pb_client_idle_ms(s_idle_minutes);
    int closed = 0;

    int picks[PB_CLIENT_MAX];
    int n = pb_client_collect_idle(s_clients, PB_CLIENT_MAX, now, idle, picks, PB_CLIENT_MAX);
    for (int i = 0; i < n; i++) {
        pb_client_t *c = &s_clients[picks[i]];
        if (!c->used || c->sockfd < 0) {
            continue;
        }
        ESP_LOGW(TAG, "releasing idle socket fd %d (%s, %s, ws=%d)", c->sockfd,
                 c->ip[0] ? c->ip : "?", c->name[0] ? c->name : "anonymous",
                 (int)c->ws_attached);
        close_socket(c->sockfd);
        closed++;
    }

    /* The AP-only pass is about the Wi-Fi association, not about sockets, so it
     * only runs where the board owns the link. `include_assoc` keeps the manual
     * "release sockets" button from also deauthenticating phones. */
    if (!include_assoc || !pb_wifi_ap_active()) {
        return closed;
    }

    int ap_picks[PB_CLIENT_MAX];
    int na = pb_client_collect_ap_idle(s_clients, PB_CLIENT_MAX, now, idle, ap_picks,
                                       PB_CLIENT_MAX);
    for (int i = 0; i < na; i++) {
        pb_client_t *c = &s_clients[ap_picks[i]];
        if (!c->used || !c->ap_only) {
            continue;
        }
        ESP_LOGW(TAG, "deauthenticating idle station %02x:%02x:%02x:%02x:%02x:%02x",
                 c->mac[0], c->mac[1], c->mac[2], c->mac[3], c->mac[4], c->mac[5]);
        pb_wifi_ap_deauth(c->mac);
        slot_free(c);
        closed++;
    }
    return closed;
}

int pb_clients_release_idle(void)
{
    if (!s_inited) {
        return 0;
    }
    /* Manual release: sockets only. An admin freeing sockets should not have
     * phones deauthenticated behind their back. */
    return release_idle(now_ms(), false);
}

/* --------------------------------------------------------------------------
 * view for the admin page
 * -------------------------------------------------------------------------- */

static const char *slot_state(const pb_client_t *c)
{
    if (c->seated) {
        return "seated";
    }
    if (c->ws_attached) {
        return "playing";
    }
    if (c->sockfd >= 0) {
        return "browsing";
    }
    return "wifi";
}

void pb_clients_json(char *out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    const uint32_t now = now_ms();
    pb_json_t j;
    pb_json_init(&j, out, cap);
    pb_json_obj_open(&j);
    pb_json_key(&j, "ok");
    pb_json_bool(&j, true);
    pb_json_key(&j, "apActive");
    pb_json_bool(&j, pb_wifi_ap_active());
    pb_json_key(&j, "idleMinutes");
    pb_json_int(&j, s_idle_minutes);
    pb_json_key(&j, "live");
    pb_json_int(&j, pb_client_count_live(s_clients, PB_CLIENT_MAX));
    pb_json_key(&j, "seated");
    pb_json_int(&j, pb_client_count_seated(s_clients, PB_CLIENT_MAX));
    pb_json_key(&j, "apOnly");
    pb_json_int(&j, pb_client_count_ap_only(s_clients, PB_CLIENT_MAX));
    pb_json_key(&j, "blocked");
    pb_json_int(&j, pb_wifi_ap_blocked_count());
    pb_json_key(&j, "slots");
    pb_json_int(&j, PB_CLIENT_MAX);
    pb_json_key(&j, "sockets");
    pb_json_int(&j, s_socket_limit);
    pb_json_key(&j, "clients");
    pb_json_arr_open(&j);
    for (int i = 0; i < PB_CLIENT_MAX; i++) {
        const pb_client_t *c = &s_clients[i];
        if (!c->used) {
            continue;
        }
        char mac[18];
        snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", c->mac[0], c->mac[1],
                 c->mac[2], c->mac[3], c->mac[4], c->mac[5]);
        pb_json_obj_open(&j);
        pb_json_key(&j, "id");
        if (c->mac[0] | c->mac[1] | c->mac[2] | c->mac[3] | c->mac[4] | c->mac[5]) {
            pb_json_fmt(&j, "mac:%s", mac);
        } else if (c->ip[0]) {
            pb_json_fmt(&j, "ip:%s", c->ip);
        } else {
            pb_json_fmt(&j, "fd:%d", c->sockfd);
        }
        pb_json_key(&j, "mac");
        if (c->mac[0] | c->mac[1] | c->mac[2] | c->mac[3] | c->mac[4] | c->mac[5]) {
            pb_json_str(&j, mac);
        } else {
            pb_json_null(&j);
        }
        pb_json_key(&j, "ip");
        if (c->ip[0]) {
            pb_json_str(&j, c->ip);
        } else {
            pb_json_null(&j);
        }
        pb_json_key(&j, "name");
        pb_json_str(&j, c->name);
        pb_json_key(&j, "state");
        pb_json_str(&j, slot_state(c));
        pb_json_key(&j, "ws");
        pb_json_bool(&j, c->ws_attached);
        pb_json_key(&j, "seated");
        pb_json_bool(&j, c->seated);
        pb_json_key(&j, "ap");
        pb_json_bool(&j, c->aid != 0xFF);
        pb_json_key(&j, "rssi");
        pb_json_int(&j, c->rssi);
        pb_json_key(&j, "assocSec");
        pb_json_int(&j, c->assoc_ms ? (long long)((uint32_t)(now - c->assoc_ms) / 1000u) : -1);
        pb_json_key(&j, "idleSec");
        pb_json_int(&j, (long long)((uint32_t)(now - c->last_activity_ms) / 1000u));
        pb_json_key(&j, "deauthable");
        pb_json_bool(&j, pb_wifi_ap_active() && c->aid != 0xFF);
        pb_json_obj_close(&j);
    }
    pb_json_arr_close(&j);
    pb_json_obj_close(&j);
}

/* --------------------------------------------------------------------------
 * kick
 * -------------------------------------------------------------------------- */

static bool parse_id(const char *id, bool *want_mac, uint8_t mac[PB_CLIENT_MAC_LEN],
                     char *ip, size_t ip_cap)
{
    if (!id || !id[0]) {
        return false;
    }
    ip[0] = '\0';
    *want_mac = false;
    const char *body = id;
    if (strncmp(body, "mac:", 4) == 0) {
        *want_mac = true;
        body += 4;
    } else if (strncmp(body, "ip:", 3) == 0) {
        body += 3;
    } else if (strchr(body, ':')) {
        /* A bare address that looks like a MAC (six hex pairs). */
        *want_mac = true;
    }
    if (*want_mac) {
        unsigned m[6];
        if (sscanf(body, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6) {
            return false;
        }
        for (int i = 0; i < 6; i++) {
            mac[i] = (uint8_t)m[i];
        }
        return true;
    }
    copy_str(ip, ip_cap, body);
    return ip[0] != '\0';
}

bool pb_clients_kick(const char *id, int self_fd, uint32_t block_seconds)
{
    if (!s_inited || !id) {
        return false;
    }
    bool want_mac = false;
    uint8_t mac[PB_CLIENT_MAC_LEN] = {0};
    char ip[PB_CLIENT_IP_MAX];
    if (!parse_id(id, &want_mac, mac, ip, sizeof(ip))) {
        return false;
    }

    pb_client_t *c = want_mac ? slot_for_mac(mac) : NULL;
    if (!c && !want_mac) {
        for (int i = 0; i < PB_CLIENT_MAX; i++) {
            if (s_clients[i].used && strcmp(s_clients[i].ip, ip) == 0) {
                c = &s_clients[i];
                break;
            }
        }
    }
    if (!c) {
        return false;
    }

    bool acted = false;
    /* Deauthenticate and block first: the phone then has no link to reconnect
     * over, so the socket close below cannot be undone three seconds later. */
    if (pb_wifi_ap_active() && c->aid != 0xFF) {
        acted |= pb_wifi_ap_deauth(c->mac);
        if (block_seconds > 0) {
            pb_wifi_ap_block(c->mac, block_seconds);
        }
    }
    if (c->sockfd >= 0 && c->sockfd != self_fd) {
        close_socket(c->sockfd);
        acted = true;
    }
    if (acted) {
        ESP_LOGW(TAG, "kicked %s (%s)", c->ip[0] ? c->ip : "?", c->name[0] ? c->name : "anonymous");
        slot_free(c);
    }
    return acted;
}
