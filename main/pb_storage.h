/*
 * Persistent storage for the device.
 *
 *   - configuration: one JSON blob in NVS (namespace "pbcfg")
 *   - match records: newline delimited JSON in SPIFFS (/spiffs/records.ndjson)
 *   - OTA bookkeeping: NVS key with the running version
 *
 * The record file is append only and compacted when it grows past
 * PB_RECORDS_FILE_SOFT_LIMIT bytes, keeping the newest records.
 */
#ifndef PB_STORAGE_H
#define PB_STORAGE_H

#include <stdbool.h>
#include <stddef.h>

#include "pb/config.h"
#include "pb/records.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PB_RECORDS_PATH "/spiffs/records.ndjson"
#define PB_RECORDS_FILE_SOFT_LIMIT (96 * 1024)

/* Longest record line in bytes, terminator included.
 *
 * Worst case: PB_RECORD_PLAYERS seats, every name PB_RECORD_NAME-1 bytes of
 * '"' or '\\' (each escaped to two), plus the score/robot/place fields and the
 * header — about 830 bytes. The flash append, load and rewrite paths all use
 * this size, so a record that fits in RAM can never be dropped on the way to
 * disk. */
#define PB_RECORD_LINE_MAX 1024

/* Mount SPIFFS and open NVS. Returns false when SPIFFS could not be mounted
 * (the game still works, records simply are not persisted). */
bool pb_storage_init(void);

bool pb_storage_load_config(pb_config_t *cfg);
bool pb_storage_save_config(const pb_config_t *cfg);

/* Append one finished match. Also compacts the file when it grew too large. */
bool pb_storage_append_record(const pb_record_t *rec);

/* Load up to PB_RECORD_CAPACITY newest records into `recs`. Returns the number
 * of records read (0 when the file does not exist). */
int pb_storage_load_records(pb_records_t *recs);

/* Replace the whole record file with the contents of `recs` (oldest first).
 * Used after the ring was edited in RAM (e.g. one player's history cleared),
 * because the file is append only. Returns false when SPIFFS is unavailable. */
bool pb_storage_rewrite_records(const pb_records_t *recs);

/* Factory reset helper: wipe the config and the record file. */
void pb_storage_clear_all(void);

/* Last OTA result string ("ok", "aborted", "invalid image", ...). */
const char *pb_storage_ota_status(void);
void pb_storage_set_ota_status(const char *status);
/* Version string of the running image (esp_app_get_description). */
const char *pb_storage_app_version(void);
/* Factory partition label of the running image ("ota_0"/"ota_1"/"factory"). */
const char *pb_storage_running_partition(void);

#ifdef __cplusplus
}
#endif

#endif /* PB_STORAGE_H */
