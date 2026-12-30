#include "mp3pw/radio_proto.h"

#include <string.h>

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

/* case-insensitive: does s start with the lower-case prefix p? */
static bool starts_ci(const char *s, const char *p)
{
    while (*p != 0) {
        if (lower(*s) != *p)
            return false;
        s++;
        p++;
    }
    return true;
}

static bool is_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* ---- URL ---- */

rp_url_rc_t rp_parse_url(const char *url, rp_url_t *out)
{
    if (url == NULL)
        return RP_URL_BAD;
    bool tls = starts_ci(url, "https://");
    if (!tls && !starts_ci(url, "http://"))
        return RP_URL_BAD;
    for (const char *c = url; *c; c++)
        if ((uint8_t)*c <= 0x20 || *c == 0x7F)
            return RP_URL_BAD;   /* no request-line injection */
    const char *p = url + (tls ? 8 : 7);
    const char *h = p;
    while (*p != 0 && *p != ':' && *p != '/' && *p != '?') {
        if (*p == '@')
            return RP_URL_BAD;
        p++;
    }
    size_t hl = (size_t)(p - h);
    if (hl == 0 || hl >= sizeof out->host)
        return RP_URL_BAD;
    uint32_t port = tls ? 443 : 80;
    const char *q = p;
    if (*q == ':') {
        q++;
        if (*q < '0' || *q > '9')
            return RP_URL_BAD;
        port = 0;
        while (*q >= '0' && *q <= '9') {
            port = port * 10 + (uint32_t)(*q - '0');
            if (port > 65535)
                return RP_URL_BAD;
            q++;
        }
        if (port == 0 || (*q != 0 && *q != '/' && *q != '?'))
            return RP_URL_BAD;
    }
    char path[sizeof out->path];
    if (*q == 0) {
        strcpy(path, "/");
    } else {
        size_t rest = strlen(q);
        size_t pre = (*q == '?') ? 1 : 0;   /* "http://h?x" -> "/?x" */
        if (rest + pre >= sizeof path)
            return RP_URL_BAD;
        if (pre)
            path[0] = '/';
        memcpy(path + pre, q, rest + 1);
    }
    memcpy(out->host, h, hl);
    out->host[hl] = 0;
    out->port = (uint16_t)port;
    out->tls = tls;
    strcpy(out->path, path);
    return RP_URL_OK;
}

/* ---- playlists ---- */

static bool put_str(const char *s, size_t n, char *out, uint32_t out_size)
{
    if (n + 1 > out_size)
        return false;
    memcpy(out, s, n);
    out[n] = 0;
    return true;
}

/* First stream URL line: start + length, false if none */
static bool playlist_find(const char *body, uint32_t len, bool pls, const char **url, size_t *url_len)
{
    uint32_t pos = 0;
    if (len >= 3 && (uint8_t)body[0] == 0xEF && (uint8_t)body[1] == 0xBB && (uint8_t)body[2] == 0xBF)
        pos = 3;
    while (pos < len) {
        uint32_t e = pos;
        while (e < len && body[e] != '\n')
            e++;
        const char *s = body + pos;
        size_t n = e - pos;
        pos = e + 1;
        while (n > 0 && is_ws(*s)) {
            s++;
            n--;
        }
        while (n > 0 && is_ws(s[n - 1]))
            n--;
        if (n == 0)
            continue;
        if (pls) {
            if (n >= 5 && lower(s[0]) == 'f' && lower(s[1]) == 'i' && lower(s[2]) == 'l' && lower(s[3]) == 'e' &&
                s[4] == '1') {
                size_t k = 5;
                while (k < n && s[k] == ' ')
                    k++;
                if (k < n && s[k] == '=') {
                    k++;
                    while (k < n && is_ws(s[k]))
                        k++;
                    if (k < n) {
                        *url = s + k;
                        *url_len = n - k;
                        return true;
                    }
                }
            }
        } else if (s[0] != '#') {
            if (n >= 7 && (starts_ci(s, "http://") || (n >= 8 && starts_ci(s, "https://"))))
            {
                *url = s;
                *url_len = n;
                return true;
            }
        }
    }
    return false;
}

bool rp_playlist_url(const char *body, uint32_t len, bool pls, char *out, uint32_t out_size)
{
    const char *u;
    size_t n;
    return playlist_find(body, len, pls, &u, &n) && put_str(u, n, out, out_size);
}

uint32_t rp_playlist_url_len(const char *body, uint32_t len, bool pls)
{
    const char *u;
    size_t n;
    return playlist_find(body, len, pls, &u, &n) ? (uint32_t)n : 0u;
}

/* ---- HTTP / ICY head ---- */

void rp_head_init(rp_head_rx_t *r)
{
    memset(r, 0, sizeof *r);
    r->st = RP_HEAD_MORE;
    r->first = true;
}

static void copy_trunc(char *dst, size_t dsz, const char *s)
{
    size_t n = strlen(s);
    if (n >= dsz) {
        n = dsz - 1;
        while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80)   /* cut at a UTF-8 boundary */
            n--;
    }
    memcpy(dst, s, n);
    dst[n] = 0;
}

static uint32_t parse_u32(const char *s)
{
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (uint32_t)(*s - '0');
        s++;
    }
    return v;
}

static bool parse_status(rp_head_rx_t *r)
{
    const char *l = r->line;
    if (starts_ci(l, "http/1.")) {
        l += 7;
        if (*l == 0)
            return false;
        l++;
    } else if (starts_ci(l, "icy")) {
        l += 3;
    } else {
        return false;
    }
    if (*l != ' ')
        return false;
    while (*l == ' ')
        l++;
    if (l[0] < '0' || l[0] > '9' || l[1] < '0' || l[1] > '9' || l[2] < '0' || l[2] > '9')
        return false;
    r->h.status = (l[0] - '0') * 100 + (l[1] - '0') * 10 + (l[2] - '0');
    return true;
}

static void parse_header(rp_head_rx_t *r)
{
    char *l = r->line;
    char *colon = strchr(l, ':');
    if (colon == NULL)
        return;
    *colon = 0;
    char *v = colon + 1;
    while (*v == ' ' || *v == '\t')
        v++;
    size_t vl = strlen(v);
    while (vl > 0 && (v[vl - 1] == ' ' || v[vl - 1] == '\t'))
        v[--vl] = 0;
    for (char *c = l; *c; c++)
        *c = lower(*c);
    if (strcmp(l, "location") == 0) {
        if (vl >= sizeof r->h.location)
            r->st = RP_HEAD_BAD;   /* never hand out a cut URL */
        else
            copy_trunc(r->h.location, sizeof r->h.location, v);
    } else if (strcmp(l, "content-type") == 0) {
        size_t n = 0;
        while (v[n] != 0 && v[n] != ';' && n < sizeof r->h.content_type - 1) {
            r->h.content_type[n] = lower(v[n]);
            n++;
        }
        while (n > 0 && r->h.content_type[n - 1] == ' ')
            n--;
        r->h.content_type[n] = 0;
    } else if (strcmp(l, "icy-metaint") == 0) {
        r->h.metaint = parse_u32(v);
    } else if (strcmp(l, "icy-name") == 0) {
        copy_trunc(r->h.name, sizeof r->h.name, v);
    } else if (strcmp(l, "icy-br") == 0) {
        uint32_t b = parse_u32(v);
        r->h.kbps = b > 65535 ? 0 : (uint16_t)b;
    }
}

rp_head_state_t rp_head_feed(rp_head_rx_t *r, const uint8_t *p, uint32_t n)
{
    r->consumed = 0;
    if (r->st != RP_HEAD_MORE)
        return r->st;
    for (uint32_t i = 0; i < n; i++) {
        char c = (char)p[i];
        if (++r->total > RP_HEAD_MAX) {
            r->st = RP_HEAD_BAD;
            return r->st;
        }
        if (c != '\n') {
            if (r->len < sizeof r->line - 1) {
                r->line[r->len++] = c;
            } else {
                r->skip = true;   /* line longer than the buffer: judged at its end by the stored prefix */
            }
            continue;
        }
        if (r->skip) {
            r->skip = false;
            r->line[r->len] = 0;
            r->len = 0;
            if (r->first) {
                r->st = RP_HEAD_BAD;
                return r->st;
            }
            char *colon = strchr(r->line, ':');
            if (colon != NULL) {
                *colon = 0;
                for (char *q = r->line; *q; q++)
                    *q = lower(*q);
                if (strcmp(r->line, "location") == 0 || strcmp(r->line, "content-type") == 0 ||
                    strcmp(r->line, "icy-metaint") == 0 || strcmp(r->line, "icy-br") == 0) {
                    r->st = RP_HEAD_BAD;
                    return r->st;
                }
                if (strcmp(r->line, "icy-name") == 0) {
                    *colon = ':';
                    r->line[0] = 'i';   /* restored lower-case name is fine for parse_header */
                    parse_header(r);
                }
            }
            continue;
        }
        if (r->len > 0 && r->line[r->len - 1] == '\r')
            r->len--;
        r->line[r->len] = 0;
        bool empty = r->len == 0;
        r->len = 0;
        if (r->first) {
            if (empty || !parse_status(r)) {
                r->st = RP_HEAD_BAD;
                return r->st;
            }
            r->first = false;
        } else if (empty) {
            r->consumed = i + 1;
            r->st = RP_HEAD_DONE;
            return r->st;
        } else {
            parse_header(r);
            if (r->st == RP_HEAD_BAD)
                return r->st;
        }
    }
    r->consumed = n;
    return r->st;
}

/* ---- ICY metadata ---- */

void rp_icy_init(rp_icy_t *d, uint32_t metaint)
{
    memset(d, 0, sizeof *d);
    d->metaint = metaint;
    d->until_meta = metaint;
}

/* Length of s[0, len) as UTF-8; -1 if the bytes are not UTF-8 (then the title is taken as Latin-1). cut = the data
 * was cut off by the meta buffer: an incomplete sequence at the end is then dropped instead of failing. Lenient:
 * overlong 3/4-byte forms are not checked. */
static int utf8_len(const char *s, size_t len, bool cut)
{
    size_t i = 0;
    while (i < len) {
        uint8_t c = (uint8_t)s[i];
        size_t k;
        if (c < 0x80)
            k = 0;
        else if (c >= 0xC2 && c <= 0xDF)
            k = 1;
        else if (c >= 0xE0 && c <= 0xEF)
            k = 2;
        else if (c >= 0xF0 && c <= 0xF4)
            k = 3;
        else
            return -1;
        size_t avail = len - i - 1 < k ? len - i - 1 : k;
        for (size_t j = 1; j <= avail; j++)
            if (((uint8_t)s[i + j] & 0xC0) != 0x80)
                return -1;
        if (avail < k)
            return cut ? (int)i : -1;   /* incomplete at the end */
        i += k + 1;
    }
    return (int)i;
}

static void icy_parse(rp_icy_t *d)
{
    d->meta[d->meta_len] = 0;
    const char *key = "StreamTitle='";
    char *s = strstr(d->meta, key);
    if (s == NULL)
        return;
    s += strlen(key);
    /* the title ends at the first "';" followed by the end of the block or by another Key=' field;
     * fallback: the last quote, else the end */
    char *end = NULL;
    for (char *c = s; *c && end == NULL; c++) {
        if (c[0] != '\'' || c[1] != ';')
            continue;
        const char *k = c + 2;
        if (*k == 0) {
            end = c;
            continue;
        }
        const char *q = k;
        while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z'))
            q++;
        if (q > k && q[0] == '=' && q[1] == '\'')
            end = c;
    }
    if (end == NULL) {
        for (char *c = s; *c; c++)
            if (*c == '\'')
                end = c;
    }
    if (end == NULL)
        end = s + strlen(s);
    char all[sizeof d->meta];
    size_t len = 0;
    for (const char *c = s; c < end; c++)
        if ((uint8_t)*c >= 0x20)
            all[len++] = *c;
    all[len] = 0;
    char t[sizeof d->title];
    size_t n = 0;
    int ul = utf8_len(all, len, d->meta_len >= sizeof d->meta - 1);   /* meta buffer full: maybe cut off */
    if (ul >= 0) {   /* UTF-8: unchanged, cut at a character boundary */
        len = (size_t)ul;
        n = len < sizeof t - 1 ? len : sizeof t - 1;
        while (n > 0 && n < len && ((uint8_t)all[n] & 0xC0) == 0x80)
            n--;
        memcpy(t, all, n);
    } else {         /* Latin-1 -> UTF-8, only whole characters */
        for (size_t i = 0; i < len; i++) {
            uint8_t b = (uint8_t)all[i];
            if (n + (b < 0x80 ? 1u : 2u) > sizeof t - 1)
                break;
            if (b < 0x80) {
                t[n++] = (char)b;
            } else {
                t[n++] = (char)(0xC0 | (b >> 6));
                t[n++] = (char)(0x80 | (b & 0x3F));
            }
        }
    }
    t[n] = 0;
    if (strcmp(t, d->title) != 0) {
        memcpy(d->title, t, n + 1);
        d->title_new = true;
    }
}

uint32_t rp_icy_feed(rp_icy_t *d, uint8_t *p, uint32_t n)
{
    if (d->metaint == 0)
        return n;
    uint32_t out = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (d->meta_left > 0) {
            if (d->meta_len < sizeof d->meta - 1)
                d->meta[d->meta_len++] = (char)c;
            if (--d->meta_left == 0) {
                icy_parse(d);
                d->until_meta = d->metaint;
            }
        } else if (d->until_meta == 0) {
            if (c == 0) {
                d->until_meta = d->metaint;
            } else {
                d->meta_left = (uint16_t)(c * 16u);
                d->meta_len = 0;
            }
        } else {
            p[out++] = c;
            d->until_meta--;
        }
    }
    return out;
}
