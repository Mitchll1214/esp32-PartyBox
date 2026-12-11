#include "pb_wifi.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

static const char *TAG = "pb_wifi";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

#define MAX_RETRY 8

static EventGroupHandle_t s_events;
static pb_wifi_state_t s_state = PB_WIFI_INIT;
static char s_ip[16] = "0.0.0.0";
static char s_ap_ip[16] = "192.168.4.1";
static int8_t s_rssi;
static int s_retries;
static bool s_ap_started;
static bool s_started;
/* Earliest time (ms) the next AP attempt may run after a failure, 0 = no wait. */
static uint32_t s_ap_retry_at_ms;
static pb_config_t s_cfg;

/* When each associated station joined the AP. The driver does not expose this,
 * and it is the only way to tell a phone that has been holding the link for
 * ten minutes from one that just walked in - which is what the idle policy
 * needs. Written by the Wi-Fi event task, read by the tick task; a torn read
 * costs one poll interval of accuracy and nothing else. */
#define PB_AP_TRACK 10
typedef struct {
    bool used;
    uint8_t mac[6];
    uint32_t assoc_ms;
} ap_assoc_t;
static ap_assoc_t s_assoc[PB_AP_TRACK];

/* Devices kicked off the AP, held out until their deadline. A kick that is not
 * remembered does not stick: the phone reconnects by itself in a few seconds.
 * Two minutes is the default: long enough to interrupt the "connect and never
 * play" habit, short enough that a guest who was kicked by mistake is not
 * locked out for the evening. */
#define PB_AP_BLOCK_MAX 8
typedef struct {
    bool used;
    uint8_t mac[6];
    uint32_t until_ms;
} ap_block_t;
static ap_block_t s_block[PB_AP_BLOCK_MAX];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Association table ------------------------------------------------------ */

static ap_assoc_t *assoc_find(const uint8_t mac[6], bool allocate)
{
    ap_assoc_t *empty = NULL;
    for (int i = 0; i < PB_AP_TRACK; i++) {
        if (s_assoc[i].used && memcmp(s_assoc[i].mac, mac, sizeof(s_assoc[i].mac)) == 0) {
            return &s_assoc[i];
        }
        if (!s_assoc[i].used && !empty) {
            empty = &s_assoc[i];
        }
    }
    if (!allocate || !empty) {
        return NULL;
    }
    empty->used = true;
    memcpy(empty->mac, mac, sizeof(empty->mac));
    empty->assoc_ms = now_ms();
    return empty;
}

static void assoc_forget(const uint8_t mac[6])
{
    ap_assoc_t *e = assoc_find(mac, false);
    if (e) {
        e->used = false;
    }
}

/* Block list ------------------------------------------------------------- */

static ap_block_t *block_find(const uint8_t mac[6])
{
    for (int i = 0; i < PB_AP_BLOCK_MAX; i++) {
        if (s_block[i].used && memcmp(s_block[i].mac, mac, sizeof(s_block[i].mac)) == 0) {
            return &s_block[i];
        }
    }
    return NULL;
}

/* True while `mac` is still held out of the AP. Expired entries are dropped
 * here rather than by a timer: nothing else needs to know they existed. */
static bool block_active(const uint8_t mac[6])
{
    ap_block_t *b = block_find(mac);
    if (!b) {
        return false;
    }
    if ((int32_t)(now_ms() - b->until_ms) >= 0) {
        b->used = false;
        return false;
    }
    return true;
}

void pb_wifi_ap_block(const uint8_t mac[6], uint32_t seconds)
{
    if (!mac || seconds == 0) {
        return;
    }
    ap_block_t *slot = block_find(mac);
    if (!slot) {
        for (int i = 0; i < PB_AP_BLOCK_MAX; i++) {
            if (!s_block[i].used) {
                slot = &s_block[i];
                break;
            }
        }
    }
    if (!slot) {
        /* Table full: overwrite the entry that expires first. Reusing a slot is
         * better than letting a fresh kick go unenforced. */
        slot = &s_block[0];
        for (int i = 1; i < PB_AP_BLOCK_MAX; i++) {
            if ((int32_t)(s_block[i].until_ms - slot->until_ms) < 0) {
                slot = &s_block[i];
            }
        }
    }
    slot->used = true;
    memcpy(slot->mac, mac, sizeof(slot->mac));
    slot->until_ms = now_ms() + seconds * 1000u;
    ESP_LOGW(TAG, "holding %02x:%02x:%02x:%02x:%02x:%02x off the AP for %us", mac[0], mac[1],
             mac[2], mac[3], mac[4], mac[5], (unsigned)seconds);
}

int pb_wifi_ap_unblock_all(void)
{
    int cleared = 0;
    for (int i = 0; i < PB_AP_BLOCK_MAX; i++) {
        if (s_block[i].used) {
            s_block[i].used = false;
            cleared++;
        }
    }
    return cleared;
}

int pb_wifi_ap_blocked_count(void)
{
    int n = 0;
    const uint32_t now = now_ms();
    for (int i = 0; i < PB_AP_BLOCK_MAX; i++) {
        if (s_block[i].used) {
            if ((int32_t)(now - s_block[i].until_ms) >= 0) {
                s_block[i].used = false;
            } else {
                n++;
            }
        }
    }
    return n;
}

static void set_state(pb_wifi_state_t state)
{
    if (s_state != state) {
        s_state = state;
        ESP_LOGI(TAG, "state -> %s (ip %s)", pb_wifi_state_name(state), s_ip);
    }
}

const char *pb_wifi_state_name(pb_wifi_state_t state)
{
    switch (state) {
    case PB_WIFI_INIT:
        return "init";
    case PB_WIFI_CONNECTING:
        return "connecting";
    case PB_WIFI_CONNECTED:
        return "connected";
    case PB_WIFI_AP_FALLBACK:
        return "ap_fallback";
    default:
        return "unknown";
    }
}

/* Fill a driver AP config from the saved settings. Shared by the two entry
 * points below: one applies it before esp_wifi_start(), the other brings the
 * AP up at runtime. */
static void fill_ap_config(wifi_config_t *ap)
{
    memset(ap, 0, sizeof(*ap));
    size_t len = strnlen(s_cfg.ap_ssid, sizeof(ap->ap.ssid) - 1);
    memcpy(ap->ap.ssid, s_cfg.ap_ssid, len);
    ap->ap.ssid_len = (uint8_t)len;
    size_t plen = strnlen(s_cfg.ap_password, sizeof(ap->ap.password) - 1);
    memcpy(ap->ap.password, s_cfg.ap_password, plen);
    ap->ap.authmode = plen >= 8 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ap->ap.max_connection = s_cfg.ap_max_clients ? s_cfg.ap_max_clients : 8;
    /* Only used while the station is not connected; in APSTA the driver moves
     * the AP onto the station's channel by itself. */
    ap->ap.channel = 6;
}

static void start_ap(void)
{
    if (s_ap_started || s_cfg.ap_mode == PB_AP_OFF) {
        return;
    }
    /* A failed attempt is retried by pb_wifi_poll() every 500 ms, which would
     * flood the log for as long as the driver refuses. Back off for a while. */
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (s_ap_retry_at_ms && (int32_t)(now_ms - s_ap_retry_at_ms) < 0) {
        return;
    }
    wifi_config_t ap;
    fill_ap_config(&ap);
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "AP mode failed: %s", esp_err_to_name(err));
        s_ap_retry_at_ms = now_ms + 5000;
        return;
    }
    err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "AP config failed: %s", esp_err_to_name(err));
        esp_wifi_set_mode(WIFI_MODE_STA);
        s_ap_retry_at_ms = now_ms + 5000;
        return;
    }
    s_ap_started = true;
    s_ap_retry_at_ms = 0;
    ESP_LOGW(TAG, "AP '%s' started (http://%s/, up to %d clients)", s_cfg.ap_ssid,
             s_ap_ip, (int)ap.ap.max_connection);
    /* Only report the fallback state when the station is not up: in
     * PB_AP_ALWAYS the AP is a service next to a working station link, and
     * overwriting CONNECTED would hide the real station state from the UI. */
    if (s_state != PB_WIFI_CONNECTED) {
        set_state(PB_WIFI_AP_FALLBACK);
    }
}

static void stop_ap(void)
{
    if (!s_ap_started) {
        return;
    }
    /* An always-on AP is the point of that mode: the station connecting must
     * not take the board out of reach for the phones playing on it. */
    if (s_cfg.ap_mode == PB_AP_ALWAYS) {
        return;
    }
    esp_wifi_set_mode(WIFI_MODE_STA);
    s_ap_started = false;
}

/* Starting an already running driver returns ESP_ERR_WIFI_STATE, which is not a
 * failure here: the apply paths may be reached either before or after the first
 * start. Wrapping this in ESP_ERROR_CHECK() would abort (and reboot the board)
 * on a perfectly normal reconfiguration. */
static void ensure_wifi_started(void)
{
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_WIFI_STATE) {
        ESP_LOGE(TAG, "wifi start failed: %s", esp_err_to_name(err));
    }
}

static void refresh_ip(void)
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!netif) {
        strcpy(s_ip, "0.0.0.0");
        return;
    }
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0) {
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&info.ip));
    } else {
        strcpy(s_ip, "0.0.0.0");
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        s_rssi = ap.rssi;
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            /* The station interface also starts in APSTA when the board has no
             * credentials, which is exactly the first-boot case: the AP is the
             * only usable interface. Connecting with an empty SSID fails, and
             * every retry makes the driver sweep all channels - which drags
             * the AP off its channel and resets the TCP connections of the
             * phones already associated with it (the browser then reports
             * ERR_CONNECTION_CLOSED). Nothing to join, so do not try. */
            if (!s_cfg.wifi_ssid[0]) {
                return;
            }
            esp_wifi_connect();
            set_state(PB_WIFI_CONNECTING);
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            strcpy(s_ip, "0.0.0.0");
            s_rssi = 0;
            if (!s_cfg.wifi_ssid[0]) {
                /* Credentials were cleared while connected: stay on the AP
                 * rather than retrying a network that no longer exists. */
                s_retries = 0;
                set_state(s_ap_started ? PB_WIFI_AP_FALLBACK : PB_WIFI_CONNECTING);
                return;
            }
            if (s_retries < MAX_RETRY) {
                s_retries++;
                esp_wifi_connect();
                set_state(PB_WIFI_CONNECTING);
            } else {
                set_state(s_ap_started ? PB_WIFI_AP_FALLBACK : PB_WIFI_CONNECTING);
                xEventGroupSetBits(s_events, WIFI_FAIL_BIT);
            }
        } else if (id == WIFI_EVENT_AP_STACONNECTED && data) {
            const wifi_event_ap_staconnected_t *ev =
                (const wifi_event_ap_staconnected_t *)data;
            /* A kicked device that reconnects within its block window is sent
             * straight back out. This is what makes a kick stick: the phone
             * remembers the network and associates again by itself, and only
             * the driver event catches it - it never reaches the socket layer
             * the admin page talks to. */
            if (block_active(ev->mac)) {
                ESP_LOGW(TAG, "refusing blocked station %02x:%02x:%02x:%02x:%02x:%02x",
                         ev->mac[0], ev->mac[1], ev->mac[2], ev->mac[3], ev->mac[4],
                         ev->mac[5]);
                esp_wifi_deauth_sta(ev->aid);
                return;
            }
            ap_assoc_t *a = assoc_find(ev->mac, true);
            if (a) {
                a->assoc_ms = now_ms();
            }
            ESP_LOGI(TAG, "station %02x:%02x:%02x:%02x:%02x:%02x joined the AP",
                     ev->mac[0], ev->mac[1], ev->mac[2], ev->mac[3], ev->mac[4],
                     ev->mac[5]);
        } else if (id == WIFI_EVENT_AP_STADISCONNECTED && data) {
            const wifi_event_ap_stadisconnected_t *ev =
                (const wifi_event_ap_stadisconnected_t *)data;
            assoc_forget(ev->mac);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_retries = 0;
        refresh_ip();
        stop_ap();
        set_state(PB_WIFI_CONNECTED);
        xEventGroupSetBits(s_events, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "station connected, IP %s", s_ip);
    }
}

static void wifi_init_common(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &wifi_event_handler, NULL, NULL));
}

static void apply_hostname(void)
{
    if (s_cfg.hostname[0] == '\0') {
        return;
    }
    /* DHCP announces this name, so the board is reachable as <hostname>.local
     * on networks with mDNS-capable routers and shows up in the client list. */
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif) {
        esp_err_t err = esp_netif_set_hostname(netif, s_cfg.hostname);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "cannot set hostname '%s': %s", s_cfg.hostname,
                     esp_err_to_name(err));
        }
    }
}

static void start_station(void)
{
    const bool want_ap = (s_cfg.ap_mode == PB_AP_ALWAYS);

    if (!s_cfg.wifi_ssid[0]) {
        /* No credentials yet: only the board's own AP can be reached. */
        if (s_cfg.ap_mode == PB_AP_OFF) {
            ESP_LOGW(TAG, "no wifi credentials and AP mode is off: the board is unreachable");
        }
        start_ap();
        /* start_ap() only configures the interface; the driver still has to be
         * started before the AP really serves the network. */
        ensure_wifi_started();
        return;
    }
    apply_hostname();
    wifi_config_t sta = {0};
    size_t slen = strnlen(s_cfg.wifi_ssid, sizeof(sta.sta.ssid) - 1);
    size_t plen = strnlen(s_cfg.wifi_password, sizeof(sta.sta.password) - 1);
    memcpy(sta.sta.ssid, s_cfg.wifi_ssid, slen);
    memcpy(sta.sta.password, s_cfg.wifi_password, plen);
    sta.sta.threshold.authmode = plen ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;
    sta.sta.pmf_cfg.required = false;
    /* APSTA has to be selected before the interfaces are configured; switching
     * mode on a running driver would drop the station link. */
    ESP_ERROR_CHECK(esp_wifi_set_mode(want_ap ? WIFI_MODE_APSTA : WIFI_MODE_STA));
    if (want_ap) {
        wifi_config_t ap;
        fill_ap_config(&ap);
        if (esp_wifi_set_config(WIFI_IF_AP, &ap) == ESP_OK) {
            s_ap_started = true;
        } else {
            ESP_LOGW(TAG, "AP config failed, continuing as a station only");
        }
    }
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE)); /* keep latency low for games */
    s_retries = 0;
    set_state(PB_WIFI_CONNECTING);
    ensure_wifi_started();
}

void pb_wifi_start(const pb_config_t *cfg)
{
    if (cfg) {
        s_cfg = *cfg;
    }
    if (!s_events) {
        s_events = xEventGroupCreate();
    }
    if (!s_started) {
        wifi_init_common();
        s_started = true;
    }
    start_station();
}

void pb_wifi_apply(const pb_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    /* Read the old values before overwriting: the AP needs reconfiguring when
     * any of its settings changed, and the comparison has to happen first. */
    const pb_ap_mode_t prev_mode = s_cfg.ap_mode;
    const bool ssid_changed = strcmp(s_cfg.wifi_ssid, cfg->wifi_ssid) != 0 ||
                              strcmp(s_cfg.wifi_password, cfg->wifi_password) != 0;
    const bool ap_mode_changed = prev_mode != cfg->ap_mode;
    const bool ap_settings_changed =
        strcmp(s_cfg.ap_ssid, cfg->ap_ssid) != 0 ||
        strcmp(s_cfg.ap_password, cfg->ap_password) != 0 ||
        s_cfg.ap_max_clients != cfg->ap_max_clients;
    s_cfg = *cfg;

    if (!s_started) {
        pb_wifi_start(&s_cfg);
        return;
    }

    if (ssid_changed) {
        ESP_LOGI(TAG, "applying new credentials");
        esp_wifi_disconnect();
        stop_ap();
        s_retries = 0;
        if (!s_cfg.wifi_ssid[0]) {
            start_ap();
            ensure_wifi_started();
            return;
        }
        const bool want_ap = (s_cfg.ap_mode == PB_AP_ALWAYS);
        wifi_config_t sta = {0};
        size_t slen = strnlen(s_cfg.wifi_ssid, sizeof(sta.sta.ssid) - 1);
        size_t plen = strnlen(s_cfg.wifi_password, sizeof(sta.sta.password) - 1);
        memcpy(sta.sta.ssid, s_cfg.wifi_ssid, slen);
        memcpy(sta.sta.password, s_cfg.wifi_password, plen);
        ESP_ERROR_CHECK(esp_wifi_set_mode(want_ap ? WIFI_MODE_APSTA : WIFI_MODE_STA));
        if (want_ap) {
            wifi_config_t ap;
            fill_ap_config(&ap);
            if (esp_wifi_set_config(WIFI_IF_AP, &ap) == ESP_OK) {
                s_ap_started = true;
            }
        }
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
        set_state(PB_WIFI_CONNECTING);
        ensure_wifi_started();
        esp_wifi_connect();
        return;
    }

    if (ap_mode_changed) {
        if (s_cfg.ap_mode == PB_AP_ALWAYS) {
            start_ap();
        } else if (s_state == PB_WIFI_CONNECTED) {
            /* The station is up and the AP is no longer wanted: drop it so the
             * radio is not left advertising a network nobody asked for. */
            stop_ap();
        }
    } else if (ap_settings_changed && s_ap_started) {
        /* Credentials or the client limit changed while the AP is serving:
         * apply them in place, the station link is untouched. */
        wifi_config_t ap;
        fill_ap_config(&ap);
        if (esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) {
            ESP_LOGW(TAG, "AP reconfigure failed");
        } else {
            ESP_LOGI(TAG, "AP '%s' reconfigured (up to %d clients)", s_cfg.ap_ssid,
                     (int)ap.ap.max_connection);
        }
    }
}

void pb_wifi_poll(void)
{
    if (!s_started) {
        return;
    }
    if (s_state == PB_WIFI_CONNECTED) {
        refresh_ip();
        /* Always-on AP is part of the mode, not of the fallback path: keep it
         * up even if the station came back. */
        if (s_cfg.ap_mode == PB_AP_ALWAYS && !s_ap_started) {
            start_ap();
        }
        return;
    }
    if (s_state == PB_WIFI_CONNECTING && s_retries >= MAX_RETRY && !s_ap_started) {
        /* The join kept failing: bring up the setup AP. */
        start_ap();
    }
}

bool pb_wifi_ap_active(void)
{
    return s_ap_started;
}

int pb_wifi_ap_stations(pb_wifi_ap_sta_t *out, int cap)
{
    if (!s_ap_started || !out || cap <= 0) {
        return 0;
    }
    wifi_sta_list_t list = {0};
    if (esp_wifi_ap_get_sta_list(&list) != ESP_OK) {
        return 0;
    }
    int n = 0;
    for (int i = 0; i < list.num && n < cap; i++) {
        memcpy(out[n].mac, list.sta[i].mac, sizeof(out[n].mac));
        out[n].rssi = list.sta[i].rssi;
        /* The list carries no aid; it has to be looked up separately and is
         * what deauth needs. 0 means "not resolvable" here. */
        uint16_t aid = 0;
        out[n].aid = (esp_wifi_ap_get_sta_aid(list.sta[i].mac, &aid) == ESP_OK) ? aid : 0;
        /* Association time comes from our own event log: the driver keeps no
         * such record, and without it the idle policy would restart its clock
         * on every poll and never release anything. */
        const ap_assoc_t *a = assoc_find(list.sta[i].mac, true);
        out[n].assoc_ms = a ? a->assoc_ms : 0;
        n++;
    }
    return n;
}

bool pb_wifi_ap_deauth(const uint8_t mac[6])
{
    if (!s_ap_started || !mac) {
        return false;
    }
    uint16_t aid = 0;
    if (esp_wifi_ap_get_sta_aid(mac, &aid) != ESP_OK) {
        ESP_LOGW(TAG, "cannot resolve aid for the station to kick");
        return false;
    }
    /* Guard rail around a driver quirk: aid 0 deauthenticates *every* station,
     * which would take the whole party off the air. */
    if (aid == 0) {
        ESP_LOGW(TAG, "refusing to deauth with aid 0 (that means every client)");
        return false;
    }
    esp_err_t err = esp_wifi_deauth_sta(aid);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "deauth failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGW(TAG, "station deauthenticated");
    return true;
}

pb_wifi_state_t pb_wifi_state(void)
{
    return s_state;
}

const char *pb_wifi_ip(void)
{
    return s_ip;
}

const char *pb_wifi_ap_ip(void)
{
    return s_ap_ip;
}

int8_t pb_wifi_rssi(void)
{
    return s_rssi;
}
