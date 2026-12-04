#include "pb_wifi.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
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
static pb_config_t s_cfg;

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

static void start_ap(void)
{
    if (s_ap_started || !s_cfg.ap_fallback) {
        return;
    }
    wifi_config_t ap = {0};
    size_t len = strnlen(s_cfg.ap_ssid, sizeof(ap.ap.ssid) - 1);
    memcpy(ap.ap.ssid, s_cfg.ap_ssid, len);
    ap.ap.ssid_len = (uint8_t)len;
    size_t plen = strnlen(s_cfg.ap_password, sizeof(ap.ap.password) - 1);
    memcpy(ap.ap.password, s_cfg.ap_password, plen);
    ap.ap.authmode = plen >= 8 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ap.ap.max_connection = 8;
    ap.ap.channel = 6;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    s_ap_started = true;
    ESP_LOGW(TAG, "setup AP '%s' started (http://%s/)", s_cfg.ap_ssid, s_ap_ip);
    set_state(PB_WIFI_AP_FALLBACK);
}

static void stop_ap(void)
{
    if (!s_ap_started) {
        return;
    }
    esp_wifi_set_mode(WIFI_MODE_STA);
    s_ap_started = false;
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
            esp_wifi_connect();
            set_state(PB_WIFI_CONNECTING);
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            strcpy(s_ip, "0.0.0.0");
            s_rssi = 0;
            if (s_retries < MAX_RETRY) {
                s_retries++;
                esp_wifi_connect();
                set_state(PB_WIFI_CONNECTING);
            } else {
                set_state(s_ap_started ? PB_WIFI_AP_FALLBACK : PB_WIFI_CONNECTING);
                xEventGroupSetBits(s_events, WIFI_FAIL_BIT);
            }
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
    if (!s_cfg.wifi_ssid[0]) {
        /* No credentials yet: only the setup AP is available. */
        start_ap();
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
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE)); /* keep latency low for games */
    s_retries = 0;
    set_state(PB_WIFI_CONNECTING);
    ESP_ERROR_CHECK(esp_wifi_start());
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
    bool ssid_changed = strcmp(s_cfg.wifi_ssid, cfg->wifi_ssid) != 0 ||
                        strcmp(s_cfg.wifi_password, cfg->wifi_password) != 0;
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
            return;
        }
        wifi_config_t sta = {0};
        size_t slen = strnlen(s_cfg.wifi_ssid, sizeof(sta.sta.ssid) - 1);
        size_t plen = strnlen(s_cfg.wifi_password, sizeof(sta.sta.password) - 1);
        memcpy(sta.sta.ssid, s_cfg.wifi_ssid, slen);
        memcpy(sta.sta.password, s_cfg.wifi_password, plen);
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
        s_retries = 0;
        set_state(PB_WIFI_CONNECTING);
        esp_wifi_start();
        esp_wifi_connect();
    }
}

void pb_wifi_poll(void)
{
    if (!s_started) {
        return;
    }
    if (s_state == PB_WIFI_CONNECTED) {
        refresh_ip();
        return;
    }
    if (s_state == PB_WIFI_CONNECTING && s_retries >= MAX_RETRY && !s_ap_started) {
        /* The join kept failing: bring up the setup AP. */
        start_ap();
    }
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
