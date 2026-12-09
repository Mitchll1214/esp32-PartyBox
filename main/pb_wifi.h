/*
 * Wi-Fi station, with an optional access point of the board's own.
 *
 * Three modes, chosen by cfg.ap_mode:
 *   PB_AP_OFF      - station only. The board is a client of the home router
 *                    and cannot see, let alone disconnect, the phones around
 *                    it.
 *   PB_AP_FALLBACK - join the router; when that keeps failing bring a setup AP
 *                    up at 192.168.4.1 so the settings can still be fixed.
 *                    The AP is dropped once the station is connected.
 *   PB_AP_ALWAYS   - keep the AP up next to the station. Players associate
 *                    with the board itself, which is the only way it can see
 *                    who is connected and kick a device that holds resources
 *                    without ever joining a game.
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

/* One station associated with the board's own access point.
 *
 * Only available in AP mode: when the board is a plain station of the home
 * router it cannot see the phones around it at all. */
typedef struct {
    uint8_t mac[6];
    int8_t rssi;
    uint16_t aid; /* association id, needed to deauthenticate */
    /* Milliseconds since boot when the station associated with our AP, 0 when
     * unknown. The driver does not report this; the Wi-Fi event handler
     * records it, which is what lets the idle policy tell a phone that has been
     * squatting the link for ten minutes from one that just walked in. */
    uint32_t assoc_ms;
} pb_wifi_ap_sta_t;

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

/* True when the board's own access point is up. Only then does it own the
 * link to its clients and may disconnect one of them. */
bool pb_wifi_ap_active(void);

/* Fill `out` with up to `cap` stations associated with the board's AP.
 * Returns the number written, 0 when the AP is not running. */
int pb_wifi_ap_stations(pb_wifi_ap_sta_t *out, int cap);

/* Deauthenticate one station by MAC. Returns false when the AP is down or the
 * MAC is not associated.
 *
 * Note the trap this guards: the driver reads aid 0 as "every station", so a
 * failed lookup must never be passed through. */
bool pb_wifi_ap_deauth(const uint8_t mac[6]);

/* Keep a device off the AP for `seconds`, then forget it.
 *
 * Without this a kick does not stick: the phone still remembers the network,
 * reconnects within seconds and takes its association (and possibly a socket)
 * back. The block list is enforced in the Wi-Fi event handler, so it also
 * covers a phone that was never in the client table. Expiry is checked when a
 * station associates, not by a timer, so an expired entry costs nothing.
 *
 * A reboot clears the list - this is a "go away for a while", not a ban. */
void pb_wifi_ap_block(const uint8_t mac[6], uint32_t seconds);

/* Forget every blocked device (admin "解除全部拉黑"). Returns how many were
 * cleared. */
int pb_wifi_ap_unblock_all(void);

/* Number of devices currently held off the AP. */
int pb_wifi_ap_blocked_count(void);

#ifdef __cplusplus
}
#endif

#endif /* PB_WIFI_H */
