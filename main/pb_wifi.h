/*
 * Wi-Fi station with an AP fallback.
 *
 * Behaviour:
 *   - if a SSID is configured, try to join it (retry forever, exponential
 *     backoff between attempts);
 *   - when the join keeps failing and ap_fallback is enabled, start a setup AP
 *     so the device can still be reached at 192.168.4.1 to fix the settings;
 *   - once the station is connected the AP is stopped.
 *
 * Pure offline mode: the game server runs on the ESP32 itself, so no internet
 * connection is required - only a LAN (a router is enough, a phone hotspot
 * works too).
 */
#ifndef PB_WIFI_H
#define PB_WIFI_H

#include <stdbool.h>
#include <stdint.h>

#include "pb/config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PB_WIFI_INIT = 0,
    PB_WIFI_CONNECTING,
    PB_WIFI_CONNECTED,
    PB_WIFI_AP_FALLBACK,
} pb_wifi_state_t;

/* Start Wi-Fi according to `cfg`. Returns immediately; use pb_wifi_poll() from a
 * periodic task. */
void pb_wifi_start(const pb_config_t *cfg);

/* Apply new credentials without reboot (disconnects and reconnects). */
void pb_wifi_apply(const pb_config_t *cfg);

/* Advance the state machine. Call every 500 ms or so from a timer/task. */
void pb_wifi_poll(void);

pb_wifi_state_t pb_wifi_state(void);

/* Current station IP as a dotted string, "0.0.0.0" while disconnected. */
const char *pb_wifi_ip(void);

/* Access point IP when the fallback AP is up. */
const char *pb_wifi_ap_ip(void);

/* RSSI in dBm, 0 when not connected. */
int8_t pb_wifi_rssi(void);

/* Human readable state name for the API/UI. */
const char *pb_wifi_state_name(pb_wifi_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* PB_WIFI_H */
