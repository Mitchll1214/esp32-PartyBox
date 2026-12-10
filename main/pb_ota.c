#include "pb_ota.h"

#include <string.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "pb_http.h"
#include "pb_storage.h"
#include "pb_ws.h"

static const char *TAG = "pb_ota";

#define OTA_CHUNK 4096
#define OTA_REBOOT_DELAY_MS 1500
/* A firmware image is large; a stalled upload must not hold the single httpd
 * task forever. Each timeout is about the recv timeout (10 s), and the budget
 * is per chunk, so real progress refills it. */
#define OTA_RECV_TIMEOUT_RETRIES 5

static const pb_config_t *s_cfg;

static bool admin_allowed(httpd_req_t *req)
{
    if (!s_cfg || s_cfg->admin_token[0] == '\0') {
        return true; /* open LAN mode */
    }
    char token[PB_TOKEN_MAX + 1] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-Admin-Token", token, sizeof(token)) != ESP_OK) {
        return false;
    }
    return strcmp(token, s_cfg->admin_token) == 0;
}

static esp_err_t send_text(httpd_req_t *req, const char *status, const char *body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static void reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(OTA_REBOOT_DELAY_MS));
    esp_restart();
}

static esp_err_t ota_upload(httpd_req_t *req)
{
    if (!admin_allowed(req)) {
        return send_text(req, "401 Unauthorized", "{\"ok\":false,\"error\":\"需要管理令牌\"}");
    }
    if (req->content_len <= 0) {
        return send_text(req, "400 Bad Request", "{\"ok\":false,\"error\":\"固件为空\"}");
    }

    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    if (!target) {
        ESP_LOGE(TAG, "no OTA slot available");
        pb_storage_set_ota_status("no partition");
        return send_text(req, "500 Internal Server Error",
                         "{\"ok\":false,\"error\":\"没有可用的 OTA 分区\"}");
    }
    if ((size_t)req->content_len > target->size) {
        ESP_LOGE(TAG, "image too large: %d > %u", (int)req->content_len,
                 (unsigned)target->size);
        pb_storage_set_ota_status("too large");
        return send_text(req, "413 Payload Too Large",
                         "{\"ok\":false,\"error\":\"固件大于分区容量\"}");
    }

    ESP_LOGI(TAG, "receiving %d bytes into %s", (int)req->content_len, target->label);
    esp_ota_handle_t handle = 0;
    esp_err_t err = esp_ota_begin(target, (size_t)req->content_len, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin: %s", esp_err_to_name(err));
        pb_storage_set_ota_status("begin failed");
        return send_text(req, "500 Internal Server Error",
                         "{\"ok\":false,\"error\":\"无法开始写入\"}");
    }

    static char chunk[OTA_CHUNK];
    size_t remaining = (size_t)req->content_len;
    int timeouts = 0;
    while (remaining > 0) {
        size_t want = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        int got = httpd_req_recv(req, chunk, want);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts <= OTA_RECV_TIMEOUT_RETRIES) {
                continue;
            }
            /* The uploader stopped talking. Abort rather than spin: this
             * handler runs on the single httpd task. */
            ESP_LOGE(TAG, "upload stalled: %d timeouts with %u bytes left", timeouts,
                     (unsigned)remaining);
            esp_ota_abort(handle);
            pb_storage_set_ota_status("aborted");
            return send_text(req, "408 Request Timeout",
                             "{\"ok\":false,\"error\":\"传输超时，已回滚\"}");
        }
        timeouts = 0; /* a chunk arrived: the retry budget is fresh */
        if (got <= 0) {
            ESP_LOGE(TAG, "recv failed (%d) with %u bytes left", got, (unsigned)remaining);
            esp_ota_abort(handle);
            pb_storage_set_ota_status("aborted");
            return send_text(req, "400 Bad Request",
                             "{\"ok\":false,\"error\":\"传输中断，已回滚\"}");
        }
        err = esp_ota_write(handle, chunk, (size_t)got);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write: %s", esp_err_to_name(err));
            esp_ota_abort(handle);
            pb_storage_set_ota_status("write failed");
            return send_text(req, "500 Internal Server Error",
                             "{\"ok\":false,\"error\":\"写入失败，已回滚\"}");
        }
        remaining -= (size_t)got;
    }

    err = esp_ota_end(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end: %s", esp_err_to_name(err));
        pb_storage_set_ota_status("invalid image");
        return send_text(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"固件校验失败，未切换分区\"}");
    }
    err = esp_ota_set_boot_partition(target);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set boot partition: %s", esp_err_to_name(err));
        pb_storage_set_ota_status("boot set failed");
        return send_text(req, "500 Internal Server Error",
                         "{\"ok\":false,\"error\":\"无法切换启动分区\"}");
    }

    pb_storage_set_ota_status("ok");
    ESP_LOGI(TAG, "OTA complete, booting %s", target->label);
    pb_ws_notice("固件更新完成，设备即将重启");

    esp_err_t sent = send_text(req, "200 OK",
                               "{\"ok\":true,\"message\":\"固件已写入，设备即将重启\"}");

    /* Reboot from a task so the HTTP response has a chance to flush. */
    xTaskCreate(reboot_task, "pb_reboot", 2048, NULL, 5, NULL);
    return sent;
}

esp_err_t pb_ota_register(httpd_handle_t server, const pb_config_t *cfg)
{
    s_cfg = cfg;
    static const httpd_uri_t uri = {
        .uri = "/api/ota",
        .method = HTTP_POST,
        .handler = ota_upload,
        .user_ctx = NULL,
    };
    return httpd_register_uri_handler(server, &uri);
}
