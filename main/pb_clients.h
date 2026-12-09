/*
 * Online device table: who is using the board's sockets right now.
 *
 * Four sources have to be joined before the admin page can show anything
 * truthful, and each of them knows a different slice:
 *   - esp_http_server knows the sockets (httpd_get_client_list) and can close
 *     one (httpd_sess_trigger_close);
 *   - lwip answers getpeername(), the only way to get a socket's IP;
 *   - the Wi-Fi driver knows which devices are associated to our own AP, and
 *     only from there can a device be deauthenticated;
 *   - the lobby knows whether a socket actually sits at a table.
 *
 * This module keeps that joined view in a PB_CLIENT_MAX table and performs the
 * two actions the admin page offers: kick one device, release every idle one.
 *
 * Threading: the table is only touched by the httpd task (open/close/touch/ws
 * callbacks and the kick handlers) and by the single tick task via
 * pb_clients_poll(). Fields are word sized and pb_clients_poll() re-derives
 * everything from the authoritative sources on every pass, so a touch that
 * races a poll costs at most one polling interval of accuracy - no lock is
 * taken, which is what keeps the httpd task from ever waiting on the tick task.
 *
 * The eviction *policy* lives in components/partybox_core (pb/client.h) where
 * it is host tested; this file only feeds it and carries out its verdict.
 */
#ifndef PB_CLIENTS_H
#define PB_CLIENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_http_server.h"
#include "pb/config.h"
#include "pb/lobby.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bind the table to the running server/lobby and apply the idle policy. Call
 * once after httpd_start() and before the first request is served.
 * `socket_limit` is httpd_config_t.max_open_sockets, reported to the admin page
 * so "12 of 13 in use" is visible before the table runs out. */
void pb_clients_init(httpd_handle_t server, pb_lobby_t *lobby, const pb_config_t *cfg,
                     int socket_limit);

/* Re-read the policy fields (idle_kick_minutes) after a settings change. */
void pb_clients_apply_config(const pb_config_t *cfg);

/* Socket lifecycle, wired to httpd_config_t.open_fn / close_fn (via pb_ws). */
void pb_clients_on_open(int sockfd);
void pb_clients_on_close(int sockfd);

/* Record traffic on a socket: an HTTP response or a WebSocket frame. */
void pb_clients_touch(int sockfd);

/* The socket completed the WebSocket handshake, so it is a real client and not
 * a lurker holding a bare TCP connection. */
void pb_clients_mark_ws(int sockfd);

/* Refresh the joined view and release idle sockets. Call from the tick task
 * every second or so. */
void pb_clients_poll(void);

/* Number of sockets the table currently owns. */
int pb_clients_live(void);

/* JSON for GET /api/clients. `cap` should be at least 6144 bytes: one entry
 * costs roughly 250 bytes (id, mac, ip, name, state, ws/seated/ap, rssi and two
 * counters), and the table holds PB_CLIENT_MAX of them.
 *
 * The writer cannot report truncation, so a short buffer yields cut-off,
 * unparseable JSON rather than a partial list - size it for a full table. */
void pb_clients_json(char *out, size_t cap);

/* Kick one device. `id` is "ip:192.168.4.7", a bare IP, "mac:aa:bb:cc:dd:ee:ff"
 * or a bare MAC. `self_fd` is the caller's own socket (pass -1 when unknown) and
 * is never closed, so the admin page cannot kick itself off mid-request.
 *
 * `block_seconds` keeps the device off our AP for that long after the kick
 * (0 = let it come straight back). This is the difference between a kick that
 * holds and one a phone undoes by itself: the network is still remembered, so
 * without a block it reassociates within seconds. Ignored in station mode,
 * where the board has no authority over the link.
 *
 * When the device is associated to our own AP it is deauthenticated as well,
 * which is the only form of kick a phone cannot silently undo. In station mode
 * only the TCP connection can be closed, and the client will reconnect. */
bool pb_clients_kick(const char *id, int self_fd, uint32_t block_seconds);

/* Default block window for an admin kick: long enough to break the "connect and
 * never play" habit, short enough that a guest kicked by mistake is not locked
 * out for the evening. */
#define PB_CLIENT_KICK_BLOCK_SECONDS 120u

/* Release every connection the policy considers idle right now, returning how
 * many were closed. Used by the "立即清理" button. */
int pb_clients_release_idle(void);

/* Idle window currently in force, in minutes (0 = automatic release is off). */
uint8_t pb_clients_idle_minutes(void);

#ifdef __cplusplus
}
#endif

#endif /* PB_CLIENTS_H */
