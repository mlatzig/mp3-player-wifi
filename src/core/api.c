#include "mp3pw/api.h"

#include <stdio.h>
#include <string.h>

#include "mp3pw/json_out.h"
#include "mp3pw/web_assets.h"

static api_response_t text(int status, const char *type, char *out, size_t out_size, const char *body)
{
    api_response_t r = { .status = status, .content_type = type };
    if (out_size > 0) {
        snprintf(out, out_size, "%s", body);
        r.len = strlen(out);
    }
    return r;
}

static api_response_t status_json(const api_view_t *v, const api_backend_t *b, char *out, size_t out_size)
{
    api_response_t r = { .status = 200, .content_type = "application/json" };
    if (out_size == 0)
        return r;
    char ip[16];
    config_ip_text(v->ip, ip);
    json_out_t j;
    json_init(&j, out, out_size);
    json_obj_begin(&j, NULL);
    json_str(&j, "device", "mp3pw");
    json_str(&j, "version", MP3PW_VERSION);
    json_str(&j, "serial", v->serial);
    json_uint(&j, "uptime_s", v->uptime_s);
    json_str(&j, "host", v->cfg->hostname);
    json_obj_begin(&j, "wifi");
    json_str(&j, "state", net_state_name(v->net->state));
    json_str(&j, "ssid", v->cfg->ssid);
    json_str(&j, "mode", v->cfg->dhcp ? "dhcp" : "static");
    json_str(&j, "ip", ip);
    json_int(&j, "rssi", v->rssi);
    json_str(&j, "fail", net_conn_fail_text(v->net));
    json_uint(&j, "connects", v->net->connects);
    json_obj_end(&j);
    if (b != NULL && b->status_json != NULL)
        b->status_json(b->ctx, &j);
    json_obj_end(&j);
    if (!json_ok(&j))
        return text(500, "text/plain; charset=utf-8", out, out_size, "internal error\n");
    r.len = strlen(out);
    return r;
}

static api_response_t asset_reply(const web_asset_t *a)
{
    api_response_t r = { .status = 200, .content_type = a->content_type };
    r.static_body = a->data;
    r.len = a->len;
    r.cache_control = a->cacheable ? "max-age=3600" : NULL;
    return r;
}

/* Reply for a backend status code: 204 empty, other 2xx "ok", errors a short text. */
static api_response_t status_reply(int status, char *out, size_t out_size)
{
    const char *msg = "ok\n";
    if (status == 204)
        msg = "";
    else if (status >= 400)
        msg = status == 404 ? "not found\n" : status == 409 ? "conflict\n" : status == 507 ? "storage full\n" : "error\n";
    return text(status, "text/plain; charset=utf-8", out, out_size, msg);
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool api_url_decode(const char *src, char *dst, size_t dst_size, bool form)
{
    size_t n = 0;
    if (dst_size == 0)
        return false;
    for (; *src != '\0'; src++) {
        char c = *src;
        if (c == '+' && form) {
            c = ' ';
        } else if (c == '%') {
            int hi = hex_val(src[1]);
            int lo = hi < 0 ? -1 : hex_val(src[2]);
            if (hi < 0 || lo < 0 || (hi == 0 && lo == 0))
                return false;
            c = (char)((hi << 4) | lo);
            src += 2;
        }
        if (n + 1 >= dst_size)
            return false;
        dst[n++] = c;
    }
    dst[n] = '\0';
    return true;
}

bool api_form_get(const char *form, const char *key, char *dst, size_t dst_size)
{
    size_t kl = strlen(key);
    while (form != NULL && *form != '\0') {
        const char *end = strchr(form, '&');
        size_t fl = end != NULL ? (size_t)(end - form) : strlen(form);
        if (fl >= kl && memcmp(form, key, kl) == 0 && (fl == kl || form[kl] == '=')) {
            const char *val = form + kl + (fl > kl ? 1 : 0);
            size_t vl = fl - kl - (fl > kl ? 1 : 0);
            char tmp[128];
            if (vl >= sizeof tmp)
                return false;
            memcpy(tmp, val, vl);
            tmp[vl] = '\0';
            return api_url_decode(tmp, dst, dst_size, true);
        }
        form = end != NULL ? end + 1 : NULL;
    }
    return false;
}

#define FILES_PREFIX "/api/files/"

/* Decimal slot 0..65535 (digits only, at most 5). */
static bool parse_slot(const char *s, uint16_t *slot)
{
    if (*s == '\0')
        return false;
    uint32_t v = 0;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] < '0' || s[i] > '9' || i >= 5)
            return false;
        v = v * 10 + (uint32_t)(s[i] - '0');
    }
    if (v > 65535)
        return false;
    *slot = (uint16_t)v;
    return true;
}

static api_response_t not_found(char *out, size_t out_size)
{
    return text(404, "text/plain; charset=utf-8", out, out_size, "not found\n");
}

static api_response_t method_not_allowed(char *out, size_t out_size)
{
    return text(405, "text/plain; charset=utf-8", out, out_size, "method not allowed\n");
}

static api_response_t handle_slot(const char *method, uint16_t slot, const char *form, const api_backend_t *b, char *out,
                                  size_t out_size)
{
    if (strcmp(method, "GET") == 0) {
        api_response_t r = { .status = 200, .content_type = "audio/mpeg" };
        uint32_t size = 0;
        int st = b->file_get(b->ctx, slot, &size, &r.body);
        if (st != 0) {
            memset(&r.body, 0, sizeof r.body);
            return status_reply(st, out, out_size);
        }
        r.len = size;
        return r;
    }
    if (strcmp(method, "DELETE") == 0)
        return status_reply(b->file_delete(b->ctx, slot), out, out_size);
    if (strcmp(method, "POST") == 0)
        return status_reply(b->file_update(b->ctx, slot, form), out, out_size);
    return method_not_allowed(out, out_size);
}

api_response_t api_handle(const char *method, const char *path, const char *form, const api_view_t *v,
                          const api_backend_t *b, char *out, size_t out_size)
{
    if (form == NULL)
        form = "";
    for (uint32_t i = 0; i < web_assets_count; i++) {
        if (strcmp(path, web_assets[i].path) == 0) {
            if (strcmp(method, "GET") != 0)
                return method_not_allowed(out, out_size);
            return asset_reply(&web_assets[i]);
        }
    }
    if (strcmp(path, "/api/status") == 0) {
        if (strcmp(method, "GET") != 0)
            return method_not_allowed(out, out_size);
        return status_json(v, b, out, out_size);
    }
    if (b == NULL)
        return not_found(out, out_size);
    if (strcmp(path, "/api/files") == 0) {
        if (strcmp(method, "GET") != 0)
            return method_not_allowed(out, out_size);
        api_response_t r = { .status = 200, .content_type = "application/json" };
        r.body = b->files_list(b->ctx);
        return r;
    }
    if (strcmp(path, "/api/groups") == 0) {
        if (b->groups_json == NULL || b->groups_update == NULL)
            return not_found(out, out_size);
        if (strcmp(method, "POST") == 0)
            return status_reply(b->groups_update(b->ctx, form), out, out_size);
        if (strcmp(method, "GET") != 0)
            return method_not_allowed(out, out_size);
        api_response_t r = { .status = 200, .content_type = "application/json" };
        if (out_size == 0)
            return r;
        json_out_t j;
        json_init(&j, out, out_size);
        b->groups_json(b->ctx, &j);
        if (!json_ok(&j))
            return text(500, "text/plain; charset=utf-8", out, out_size, "internal error\n");
        r.len = strlen(out);
        return r;
    }
    if (strcmp(path, "/api/player") == 0) {
        if (strcmp(method, "POST") != 0)
            return method_not_allowed(out, out_size);
        return status_reply(b->player_cmd(b->ctx, form), out, out_size);
    }
    if (strncmp(path, FILES_PREFIX, sizeof FILES_PREFIX - 1) == 0) {
        const char *seg = path + sizeof FILES_PREFIX - 1;
        if (strcmp(method, "PUT") == 0 && strchr(seg, '/') == NULL && *seg != '\0')
            return method_not_allowed(out, out_size);   /* uploads go through api_upload_* */
        uint16_t slot;
        if (!parse_slot(seg, &slot))
            return not_found(out, out_size);
        return handle_slot(method, slot, form, b, out, out_size);
    }
    return not_found(out, out_size);
}

#define NAME_MAX_BYTES 39

int api_upload_begin(const api_backend_t *b, const char *path, const http_req_t *r)
{
    if (b == NULL || strncmp(path, FILES_PREFIX, sizeof FILES_PREFIX - 1) != 0)
        return 404;
    if (!r->has_length)
        return 411;
    char name[NAME_MAX_BYTES + 1];
    if (!api_url_decode(path + sizeof FILES_PREFIX - 1, name, sizeof name, false) || name[0] == '\0')
        return 400;
    for (const char *p = name; *p != '\0'; p++)
        if (*p == '/' || (unsigned char)*p < 0x20 || *p == 0x7F)
            return 400;
    return b->upload_begin(b->ctx, name, r->content_length);
}
