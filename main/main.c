/*
 * PartyBox firmware entry point.
 *
 * Boot order
 *   1. persistent storage (NVS + SPIFFS) and the configuration
 *   2. the game core (lobby, records restored from flash)
 *   3. Wi-Fi station (with the setup AP fallback)
 *   4. HTTP server: static web client, management API, WebSocket and OTA
 *   5. a periodic task that drives turn timers, robots and Wi-Fi retries
 *
 * The ESP32 is the authoritative server: the web client only renders the JSON
 * views the core produces and sends player intents back over /ws.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
/* esp_system.h stopped pulling in esp_random() as of IDF v5.0, so the hardware
 * entropy used for the shuffle seed needs its own include. */
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "pb/config.h"
#include "pb/lobby.h"
#include "pb/records.h"
#include "pb_clients.h"
#include "pb_http.h"
#include "pb_storage.h"
#include "pb_wifi.h"
#include "pb_ws.h"

static const char *TAG = "partybox";

/* The lobby itself lives in internal RAM (it is small and touched from several
 * contexts); the JSON scratch buffer is the big one and goes to PSRAM when the
 * board has it. */
static pb_lobby_t s_lobby;
static pb_config_t s_cfg;
static char *s_scratch;

#define PB_SCRATCH_BYTES (16 * 1024)
#define PB_TICK_MS 200
#define PB_WIFI_POLL_MS 500
#define PB_CLOCK_POLL_MS 5000
/* The device table is re-derived from httpd, lwIP and the Wi-Fi driver. Once a
 * second is plenty: the shortest idle window the admin page offers is a minute,
 * and a pass walks PB_CLIENT_MAX entries. */
#define PB_CLIENTS_POLL_MS 1000

static void *alloc_scratch(size_t bytes)
{
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) {
        ESP_LOGI(TAG, "json scratch: %u bytes in PSRAM", (unsigned)bytes);
        return p;
    }
    p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
        ESP_LOGW(TAG, "json scratch: %u bytes in internal RAM (no PSRAM)", (unsigned)bytes);
    }
    return p;
}

static void log_board(void)
{
    esp_chip_info_t info;
    esp_chip_info(&info);
    ESP_LOGI(TAG, "ESP32 chip rev %d.%d, %d core(s)",
             info.revision / 100, info.revision % 100, info.cores);
    uint32_t flash_size = 0;
    if (esp_flash_get_size(NULL, &flash_size) != ESP_OK) {
        flash_size = 0;
    }
    ESP_LOGI(TAG, "flash %u KB, free heap %u KB, PSRAM %u KB",
             (unsigned)(flash_size / 1024),
             (unsigned)(esp_get_free_heap_size() / 1024),
             (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024));
    ESP_LOGI(TAG, "firmware %s on partition %s", pb_storage_app_version(),
             pb_storage_running_partition());
}

/* Records restored from SPIFFS feed both the history API and the leaderboard.
 * pb_storage_load_records() initialises the ring itself, so it is filled in
 * place: no second copy of the 30 KB record buffer is needed. */
static void restore_records(void)
{
    int n = pb_storage_load_records(&s_lobby.records);
    ESP_LOGI(TAG, "records restored: %d", n);
}

static void tick_task(void *arg)
{
    (void)arg;
    uint32_t since_wifi = 0;
    uint32_t since_clock = 0;
    uint32_t since_clients = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(PB_TICK_MS));
        pb_ws_tick();
        since_wifi += PB_TICK_MS;
        since_clock += PB_TICK_MS;
        since_clients += PB_TICK_MS;
        /* Refresh the hardware entropy on every tick. It is folded into the
         * shuffle seed of each hand, so the deal cannot be replayed from the
         * published source code. */
        pb_lobby_set_entropy(&s_lobby, ((uint64_t)esp_random() << 32) | esp_random());
        if (since_wifi >= PB_WIFI_POLL_MS) {
            since_wifi = 0;
            pb_wifi_poll();
        }
        /* Re-derive the device table and release whatever has gone idle. Once a
         * second is enough: the shortest window the admin page can configure is
         * a minute, and every pass walks 16 entries. */
        if (since_clients >= PB_CLIENTS_POLL_MS) {
            since_clients = 0;
            pb_clients_poll();
        }
        if (since_clock >= PB_CLOCK_POLL_MS) {
            since_clock = 0;
            /* 2020-01-01. A board without an NTP sync reports 1970, which would
             * file every match in the wrong century; the core then falls back
             * to its monotonic clock and the UI shows a relative time. */
            time_t now = time(NULL);
            if (now > 1577836800) {
                pb_lobby_set_wall_clock(&s_lobby, (uint32_t)now);
            }
        }
    }
}

void app_main(void)
{
    log_board();

    /* 1. storage + configuration ------------------------------------------- */
    bool storage_ok = pb_storage_init();
    pb_config_defaults(&s_cfg);
    if (storage_ok && !pb_storage_load_config(&s_cfg)) {
        ESP_LOGW(TAG, "no saved configuration, using defaults");
    }
    if (pb_config_validate(&s_cfg)) {
        ESP_LOGW(TAG, "configuration values were clamped into range");
    }

    /* 2. game core --------------------------------------------------------- */
    s_scratch = alloc_scratch(PB_SCRATCH_BYTES);
    if (!s_scratch) {
        ESP_LOGE(TAG, "cannot allocate the JSON scratch buffer");
        esp_restart();
        return;
    }
    /* The sink is installed by pb_ws_register() once the HTTP server exists;
     * until then the lobby simply has nowhere to send messages. */
    if (!pb_lobby_init(&s_lobby, &s_cfg, s_scratch, PB_SCRATCH_BYTES, NULL)) {
        ESP_LOGE(TAG, "lobby init failed");
        esp_restart();
        return;
    }
    restore_records();

    /* 3. Wi-Fi ------------------------------------------------------------- */
    pb_wifi_start(&s_cfg);
    ESP_LOGI(TAG, "device hostname: %s", s_cfg.hostname);

    /* 4. HTTP + WebSocket + OTA ------------------------------------------- */
    esp_err_t err = pb_http_start(&s_lobby, &s_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "http server failed: %s", esp_err_to_name(err));
    } else if (pb_wifi_ap_active() && !s_cfg.wifi_ssid[0]) {
        /* First boot: the AP is the only reachable interface, and pb_wifi_ip()
         * reports the *station* address, which is 0.0.0.0 until a router is
         * joined. Printing that would send the user to an address that does
         * not answer. */
        ESP_LOGI(TAG, "join Wi-Fi '%s', then open http://%s/",
                 s_cfg.ap_ssid, pb_wifi_ap_ip());
    } else {
        ESP_LOGI(TAG, "open http://%s/ in a browser on the same LAN",
                 pb_wifi_ip());
    }

    /* 5. periodic driver --------------------------------------------------- */
    xTaskCreate(tick_task, "pb_tick", 4096, NULL, 4, NULL);
    ESP_LOGI(TAG, "PartyBox ready: %d rooms max, robots %s",
             (int)s_cfg.max_rooms, s_cfg.robots_enabled ? "on" : "off");
}
