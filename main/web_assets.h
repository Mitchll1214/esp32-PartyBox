/*
 * Embedded web client assets.
 *
 * The files under main/web are turned into this table by
 * tools/build_web_assets.js. web_assets.c is committed, so a plain idf.py build
 * works without Node installed; run `node tools/build_web_assets.js` after
 * editing the web client.
 */
#ifndef PB_WEB_ASSETS_H
#define PB_WEB_ASSETS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;        /* "/", "index.html", "app.css", ... */
    const uint8_t *data;     /* file bytes, gzipped when gzip != 0 */
    size_t len;
    const char *mime;
    int gzip;                /* 1 = data is a gzip stream */
    int cache;               /* 0 = no-store (HTML), 1 = cacheable */
} pb_web_asset_t;

const pb_web_asset_t *pb_web_asset_find(const char *name);
size_t pb_web_asset_count(void);

#ifdef __cplusplus
}
#endif

#endif /* PB_WEB_ASSETS_H */
