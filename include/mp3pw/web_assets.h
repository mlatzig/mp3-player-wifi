#ifndef MP3PW_WEB_ASSETS_H
#define MP3PW_WEB_ASSETS_H

#include <stdbool.h>
#include <stdint.h>

/* Embedded web files, generated from web/ by cmake/web_assets.cmake (const data, lives in flash). */
typedef struct {
    const char *path;          /* "/", "/admin", "/style.css", "/app.js" */
    const char *content_type;  /* "text/html; charset=utf-8", "text/css", "application/javascript" */
    const uint8_t *data;
    uint32_t len;
    bool cacheable;            /* CSS/JS: max-age=3600, HTML: no-store */
} web_asset_t;

extern const web_asset_t web_assets[];
extern const uint32_t web_assets_count;

#endif
