/*
 * HTTP server: static web client + JSON management API.
 *
 * Routes
 *   GET  /                     -> index.html
 *   GET  /admin                -> admin.html
 *   GET  /<file>               -> embedded web asset (css/js/html)
 *   GET  /api/status           -> runtime status (public, used by the UI)
 *   GET  /api/config           -> current configuration (secrets masked)
 *   POST /api/config           -> update configuration
 *   GET  /api/rooms            -> room list
 *   GET  /api/records?limit=N  -> match history
 *   GET  /api/leaderboard      -> aggregated scores
 *   POST /api/restart          -> reboot the device
 *   POST /api/ota              -> raw firmware image upload (OTA)
 *   POST /api/factory-reset    -> wipe configuration and records
 *   GET  /api/wifi/scan        -> nearby networks (setup helper)
 *
 * When cfg.admin_token is non-empty every /api/ route except /api/status
 * requires the header "X-Admin-Token: <token>".
 */
#ifndef PB_HTTP_H
#define PB_HTTP_H

#include <stdbool.h>

#include "esp_http_server.h"
#include "pb/config.h"
#include "pb/lobby.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start the HTTP server on port 80 and register every route. */
esp_err_t pb_http_start(pb_lobby_t *lobby, pb_config_t *cfg);

/* Handle to the server, used by the OTA module. */
httpd_handle_t pb_http_server(void);

/* Ask for a reboot after `delay_ms` (used after OTA and by the admin API). */
void pb_http_schedule_reboot(int delay_ms);

#ifdef __cplusplus
}
#endif

#endif /* PB_HTTP_H */
