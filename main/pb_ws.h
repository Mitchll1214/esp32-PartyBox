/*
 * WebSocket transport and the JSON protocol dispatcher.
 *
 * One WebSocket endpoint (/ws) carries every client. Text frames only. The
 * dispatcher translates protocol messages into pb_lobby_t calls and the lobby
 * sink turns state changes back into JSON frames.
 *
 * Protocol summary (full reference: docs/PROTOCOL.md)
 *   client -> server
 *     {"t":"hello","name":"张三","token":"<optional reconnect token>"}
 *     {"t":"rename","name":"..."}
 *     {"t":"rooms"}
 *     {"t":"create","game":"doudizhu","seats":3,"stake":50}
 *     {"t":"join_room","room":0}
 *     {"t":"leave_room"}
 *     {"t":"ready","ready":true}
 *     {"t":"start"}                  host only
 *     {"t":"vote_robots","accept":true}
 *     {"t":"action","action":"play","cards":[0,4,8]}
 *     {"t":"action","action":"pass"}
 *     {"t":"action","action":"bid","value":2}
 *     {"t":"hint"}
 *     {"t":"ping"}
 *
 *   server -> client
 *     {"t":"hello","token":...,"name":...,"config":{...}}
 *     {"t":"lobby","rooms":[...]}
 *     {"t":"room",...}   {"t":"game","view":{...}}   {"t":"result",...}
 *     {"t":"hint","plays":[{"type":"pair","cards":[..]}]}
 *     {"t":"toast","message":...}  {"t":"error","message":...}
 *     {"t":"roomClosed","message":...}  {"t":"pong"}
 */
#ifndef PB_WS_H
#define PB_WS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_http_server.h"
#include "pb/lobby.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create the shared lobby and register the /ws handler on `server`. */
esp_err_t pb_ws_register(httpd_handle_t server, pb_lobby_t *lobby);

/* Serialise all lobby access and all WebSocket writes. Recursive. Returns
 * false when the wait timed out; the caller must then skip everything it was
 * about to do, because another task still owns the lobby. A successful lock
 * always pairs with pb_ws_unlock(). */
bool pb_ws_lock(void);
void pb_ws_unlock(void);

/* Number of clients currently connected (used by the status page). */
int pb_ws_client_count(void);

/* Resolve a socket to the lobby connection seated on it, read under the ws
 * lock. The client table uses it to tell a seated player - whose phone may be
 * asleep and must never be dropped - from a browser that merely holds a
 * socket. */
typedef struct {
    bool found;              /* a lobby connection is registered on this socket */
    uint8_t conn;            /* its lobby index, valid when found */
    bool in_room;            /* it sits at a table, or its seat is being held */
    char name[PB_NAME_MAX];  /* nickname, empty before hello */
} pb_ws_peer_t;

bool pb_ws_peer(int sockfd, pb_ws_peer_t *out);

/* Broadcast a plain text notice to every connected socket (used by OTA and
 * reboot flows so players are not surprised by a restart). */
void pb_ws_notice(const char *message);

/* Periodic driver for turn timers, robot moves and the robot consent window.
 * Call every ~200 ms from the main task. */
void pb_ws_tick(void);

/* Socket callbacks handed to httpd_config_t before httpd_start(). The client
 * table is filled here, so without them no message could ever be delivered.
 *
 * open_fn must return esp_err_t: httpd closes the socket immediately when it
 * sees anything but ESP_OK (see httpd_sess_new). A void function leaves that
 * return value to whatever the ABI happened to leave in the register. */
esp_err_t pb_ws_open_callback(httpd_handle_t hd, int sockfd);
void pb_ws_close_callback(httpd_handle_t hd, int sockfd);

#ifdef __cplusplus
}
#endif

#endif /* PB_WS_H */
