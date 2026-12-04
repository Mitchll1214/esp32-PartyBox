/*
 * Over the air firmware update.
 *
 *   POST /api/ota   raw application image in the request body
 *                   (application/octet-stream, the content of build/partybox.bin)
 *
 * The upload is written to the inactive OTA slot, verified, marked as the boot
 * partition and the device reboots after the HTTP response was sent. A failed
 * upload aborts cleanly and leaves the running image untouched, so a bad
 * transfer can never brick the board: the recovery AP fallback still works.
 */
#ifndef PB_OTA_H
#define PB_OTA_H

#include "esp_http_server.h"
#include "pb/config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Register POST /api/ota. `cfg` is read for the admin token check. */
esp_err_t pb_ota_register(httpd_handle_t server, const pb_config_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* PB_OTA_H */
