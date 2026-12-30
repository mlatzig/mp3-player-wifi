#ifndef MP3PW_API_H
#define MP3PW_API_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mp3pw/config.h"
#include "mp3pw/http_req.h"
#include "mp3pw/json_out.h"
#include "mp3pw/net_conn.h"

typedef struct {
    const mp3pw_config_t *cfg;
    const net_conn_t *net;
    const char *serial;     /* 16 hex */
    uint32_t uptime_s;
    uint8_t ip[4];          /* current address (0.0.0.0 if none) */
    int32_t rssi;           /* dBm, 0 if unknown */
} api_view_t;

typedef struct {
    /* body producer for long responses: fills up to n bytes, returns bytes written, 0 = end, < 0 = abort */
    int32_t (*more)(void *ctx, char *dst, uint32_t n);
    void *ctx;
} api_body_t;

typedef struct {
    int status;                 /* 200 201 204 400 404 405 409 411 413 415 500 507 */
    const char *content_type;
    size_t len;                 /* fixed body in out (body.more == NULL); with body.more: Content-Length, 0 = unknown */
    api_body_t body;            /* streamed body (Content-Length unknown -> connection close ends it) */
    const uint8_t *static_body; /* if non-NULL: fixed const body of len bytes instead of out (embedded web files) */
    const char *cache_control;  /* NULL = "no-store" */
} api_response_t;

typedef struct {   /* implemented in src/hw/api_backend.c (nandfs + player + posstore), faked in tests */
    void (*status_json)(void *ctx, json_out_t *j);          /* player/storage fields inside /api/status */
    api_body_t (*files_list)(void *ctx);                     /* JSON array */
    int (*file_get)(void *ctx, uint16_t slot, uint32_t *size, api_body_t *body);   /* 0 ok, 404 */
    int (*file_delete)(void *ctx, uint16_t slot);            /* HTTP status */
    int (*file_update)(void *ctx, uint16_t slot, const char *form); /* group=, name=, pos= (url-encoded); status */
    int (*upload_begin)(void *ctx, const char *name, uint32_t length); /* status: 0 = go on, else error status */
    int (*upload_data)(void *ctx, const uint8_t *p, uint32_t n);       /* 0 ok, else error status (abort) */
    int (*upload_end)(void *ctx);                                       /* status (201) */
    void (*upload_abort)(void *ctx);
    void (*groups_json)(void *ctx, json_out_t *j);          /* {"rewind_s":5,"groups":[{"id":1,"name":"..","color":"#rrggbb"},..]} (ids 1-4) */
    int (*groups_update)(void *ctx, const char *form);      /* id=&name=&color=#rrggbb | rewind=0..30; status 200/400 */
    int (*player_cmd)(void *ctx, const char *form);         /* cmd=play|pause|stop|next|prev|skip&n=|seek&s=|vol&db=|group&g=; status */
    void *ctx;
} api_backend_t;

/* Routes: GET of an embedded web file (web_assets: "/", "/admin", "/style.css", "/app.js"; static_body, also
   without backend), GET "/api/status" (JSON; the backend adds its fields inside the top-level object),
   GET /api/files, GET|DELETE|POST /api/files/<slot>, POST /api/player, GET|POST /api/groups (404 while a groups
   hook is NULL). Without a backend (NULL) only the web files and "/api/status" exist, everything else is 404. Unknown path 404 ("not found\n"), known path with another method 405.
   PUT /api/files/<name> is not handled here (405): the server uses api_upload_*. form = urlencoded POST body
   (NULL = ""). Small bodies are written to out (NUL-terminated). */
api_response_t api_handle(const char *method, const char *path, const char *form, const api_view_t *v,
                          const api_backend_t *b, char *out, size_t out_size);
/* Upload (PUT /api/files/<name>): the server calls api_upload_begin after the head, then b->upload_data for every
   body piece, b->upload_end when content_length bytes are in, b->upload_abort on close/error.
   Returns 0 or an error status (404 no backend/route, 411 no length, 400 bad name, else the backend's status). */
int api_upload_begin(const api_backend_t *b, const char *path, const http_req_t *r);
/* Percent-decoding. form = true (form values): "+" = space; false (path segments): "+" stays literal. false on invalid escape, "%00" or overflow. */
bool api_url_decode(const char *src, char *dst, size_t dst_size, bool form);
/* Looks up key (case-sensitive) in an urlencoded form and decodes its value; false if absent or undecodable. */
bool api_form_get(const char *form, const char *key, char *dst, size_t dst_size);

#endif
