#include "pb_storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_spiffs.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "pb/jsonp.h"

static const char *TAG = "pb_storage";

#define NVS_NS "pbcfg"
#define NVS_KEY_CFG "config"
#define NVS_KEY_OTA "ota_status"

static bool s_spiffs_ok;
static char s_ota_status[32] = "none";

bool pb_storage_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs init failed: %s", esp_err_to_name(err));
    }

    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "spiffs",
        .max_files = 4,
        .format_if_mount_failed = true,
    };
    err = esp_vfs_spiffs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spiffs mount failed: %s (records will not persist)",
                 esp_err_to_name(err));
        s_spiffs_ok = false;
    } else {
        size_t total = 0, used = 0;
        esp_spiffs_info("spiffs", &total, &used);
        ESP_LOGI(TAG, "spiffs mounted: %u/%u bytes used", (unsigned)used, (unsigned)total);
        s_spiffs_ok = true;
    }

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_ota_status);
        if (nvs_get_str(h, NVS_KEY_OTA, s_ota_status, &len) != ESP_OK) {
            strcpy(s_ota_status, "none");
        }
        nvs_close(h);
    }
    return s_spiffs_ok;
}

bool pb_storage_load_config(pb_config_t *cfg)
{
    if (!cfg) {
        return false;
    }
    pb_config_defaults(cfg);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = 0;
    bool ok = false;
    if (nvs_get_blob(h, NVS_KEY_CFG, NULL, &len) == ESP_OK && len > 0 && len < 2048) {
        char *buf = (char *)malloc(len + 1);
        if (buf) {
            size_t got = len;
            if (nvs_get_blob(h, NVS_KEY_CFG, buf, &got) == ESP_OK) {
                buf[got] = '\0';
                ok = pb_config_from_json(cfg, buf);
            }
            free(buf);
        }
    }
    nvs_close(h);
    if (!ok) {
        pb_config_defaults(cfg);
    }
    return ok;
}

bool pb_storage_save_config(const pb_config_t *cfg)
{
    if (!cfg) {
        return false;
    }
    /* Full form: the NVS copy must keep the Wi-Fi password and the admin token,
     * which the public JSON view deliberately omits. Sized for the per game
     * stake tables (six games x four levels) on top of the scalar fields. */
    char buf[2048];
    size_t n = pb_config_to_json_full(cfg, buf, sizeof(buf));
    if (n == 0 || n >= sizeof(buf)) {
        ESP_LOGE(TAG, "config too large to persist (%u bytes)", (unsigned)n);
        return false;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return false;
    }
    err = nvs_set_blob(h, NVS_KEY_CFG, buf, n);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs save failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

/* -------------------------------------------------------------------------- */

static int count_lines(FILE *f)
{
    int lines = 0;
    int ch;
    bool seen = false;
    while ((ch = fgetc(f)) != EOF) {
        if (ch == '\n') {
            lines++;
            seen = false;
        } else if (ch != '\r') {
            seen = true;
        }
    }
    if (seen) {
        lines++;
    }
    return lines;
}

static void compact_records(void)
{
    if (!s_spiffs_ok) {
        return;
    }
    FILE *f = fopen(PB_RECORDS_PATH, "r");
    if (!f) {
        return;
    }
    int total = count_lines(f);
    /* Keep the newest PB_RECORD_CAPACITY - 1 lines. */
    int keep = PB_RECORD_CAPACITY - 1;
    if (total <= keep) {
        fclose(f);
        return;
    }
    int skip = total - keep;
    char *line = (char *)malloc(PB_RECORD_LINE_MAX);
    FILE *out = fopen("/spiffs/records.tmp", "w");
    if (!line || !out) {
        free(line);
        if (out) {
            fclose(out);
        }
        fclose(f);
        return;
    }
    int idx = 0;
    while (fgets(line, PB_RECORD_LINE_MAX, f)) {
        if (idx++ < skip) {
            continue;
        }
        fputs(line, out);
    }
    free(line);
    fclose(f);
    fclose(out);
    remove(PB_RECORDS_PATH);
    if (rename("/spiffs/records.tmp", PB_RECORDS_PATH) != 0) {
        ESP_LOGE(TAG, "record compaction rename failed");
    } else {
        ESP_LOGI(TAG, "record file compacted (%d -> %d lines)", total, keep);
    }
}

bool pb_storage_append_record(const pb_record_t *rec)
{
    if (!s_spiffs_ok || !rec) {
        return false;
    }
    FILE *f = fopen(PB_RECORDS_PATH, "a");
    if (!f) {
        ESP_LOGE(TAG, "cannot open %s for append", PB_RECORDS_PATH);
        return false;
    }
    char line[PB_RECORD_LINE_MAX];
    size_t n = pb_record_to_line(rec, line, sizeof(line));
    if (n == 0 || n + 2 >= sizeof(line)) {
        /* Never silently: a dropped line means the match is missing from the
         * history after the next reboot, which is impossible to debug later. */
        ESP_LOGE(TAG, "record line does not fit %d bytes, not saved", PB_RECORD_LINE_MAX);
        fclose(f);
        return false;
    }
    fwrite(line, 1, n, f);
    fputc('\n', f);
    long size = ftell(f);
    fclose(f);
    if (size > PB_RECORDS_FILE_SOFT_LIMIT) {
        compact_records();
    }
    return true;
}

int pb_storage_load_records(pb_records_t *recs)
{
    if (!recs) {
        return 0;
    }
    pb_records_init(recs);
    if (!s_spiffs_ok) {
        return 0;
    }
    FILE *f = fopen(PB_RECORDS_PATH, "r");
    if (!f) {
        return 0;
    }
    char line[PB_RECORD_LINE_MAX];
    int loaded = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = '\0';
        }
        if (n == 0) {
            continue;
        }
        pb_record_t rec;
        if (pb_record_from_line(&rec, line)) {
            pb_records_add(recs, &rec);
            loaded++;
        }
    }
    fclose(f);
    ESP_LOGI(TAG, "loaded %d records", loaded);
    return loaded;
}

bool pb_storage_rewrite_records(const pb_records_t *recs)
{
    if (!s_spiffs_ok || !recs) {
        return false;
    }
    FILE *out = fopen("/spiffs/records.tmp", "w");
    if (!out) {
        ESP_LOGE(TAG, "cannot open record temp file for rewrite");
        return false;
    }
    char line[PB_RECORD_LINE_MAX];
    bool ok = true;
    for (int i = 0; i < recs->count; i++) {
        const pb_record_t *rec = &recs->items[(recs->head + i) % PB_RECORD_CAPACITY];
        size_t n = pb_record_to_line(rec, line, sizeof(line));
        if (n == 0 || n + 2 >= sizeof(line)) {
            continue;
        }
        if (fwrite(line, 1, n, out) != n || fputc('\n', out) == EOF) {
            ok = false;
            break;
        }
    }
    if (fclose(out) != 0) {
        ok = false;
    }
    if (!ok) {
        ESP_LOGE(TAG, "record rewrite failed, keeping the old file");
        remove("/spiffs/records.tmp");
        return false;
    }
    /* Rename over the live file: readers see either the old or the new one. */
    remove(PB_RECORDS_PATH);
    if (rename("/spiffs/records.tmp", PB_RECORDS_PATH) != 0) {
        ESP_LOGE(TAG, "record rewrite rename failed");
        return false;
    }
    ESP_LOGI(TAG, "record file rewritten (%d lines)", (int)recs->count);
    return true;
}

void pb_storage_clear_all(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    if (s_spiffs_ok) {
        remove(PB_RECORDS_PATH);
    }
}

const char *pb_storage_ota_status(void)
{
    return s_ota_status;
}

void pb_storage_set_ota_status(const char *status)
{
    snprintf(s_ota_status, sizeof(s_ota_status), "%s", status ? status : "none");
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY_OTA, s_ota_status);
        nvs_commit(h);
        nvs_close(h);
    }
}

const char *pb_storage_app_version(void)
{
    const esp_app_desc_t *desc = esp_app_get_description();
    return desc ? desc->version : "unknown";
}

const char *pb_storage_running_partition(void)
{
    const esp_partition_t *p = esp_ota_get_running_partition();
    return p ? p->label : "unknown";
}
