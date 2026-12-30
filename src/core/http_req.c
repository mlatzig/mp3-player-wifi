#include "mp3pw/http_req.h"

#include <stdbool.h>
#include <string.h>

void http_req_reset(http_req_t *r)
{
    memset(r, 0, sizeof *r);
    r->state = HTTP_REQ_MORE;
}

static bool parse_line(http_req_t *r, const char *line, size_t n)
{
    size_t i = 0;
    size_t m = 0;
    while (i < n && line[i] >= 'A' && line[i] <= 'Z') {
        if (m >= 7)
            return false;
        r->method[m++] = line[i++];
    }
    if (m == 0 || i >= n || line[i] != ' ')
        return false;
    r->method[m] = '\0';
    i++;
    if (i >= n || line[i] != '/')
        return false;
    size_t p = 0;
    bool query = false;
    while (i < n && line[i] != ' ') {
        if (line[i] == '?')
            query = true;
        if (!query) {
            if (p >= sizeof r->path - 1)
                return false;
            r->path[p++] = line[i];
        }
        i++;
    }
    r->path[p] = '\0';
    if (i >= n)
        return false;
    i++;
    size_t rest = n - i;
    return rest == 8 && (memcmp(line + i, "HTTP/1.0", 8) == 0 || memcmp(line + i, "HTTP/1.1", 8) == 0);
}

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

/* Scans the header lines after the request line for Content-Length. false = malformed value. */
static bool parse_headers(http_req_t *r, size_t head_len)
{
    static const char name[] = "content-length:";
    const char *p = memchr(r->buf, '\n', head_len);
    const char *end = r->buf + head_len;
    while (p != NULL && p + 1 < end) {
        p++;
        const char *eol = memchr(p, '\r', (size_t)(end - p));
        if (eol == NULL || eol == p)
            break;
        size_t k = 0;
        while (k < sizeof name - 1 && p + k < eol && lower(p[k]) == name[k])
            k++;
        if (k == sizeof name - 1) {
            const char *v = p + k;
            while (v < eol && (*v == ' ' || *v == '\t'))
                v++;
            uint64_t val = 0;
            const char *d = v;
            while (d < eol && *d >= '0' && *d <= '9') {
                val = val * 10 + (uint64_t)(*d - '0');
                if (val > 0xFFFFFFFFu)
                    return false;
                d++;
            }
            const char *t = d;
            while (t < eol && (*t == ' ' || *t == '\t'))
                t++;
            if (d == v || t != eol)
                return false;
            r->content_length = (uint32_t)val;
            r->has_length = true;
        }
        p = eol + 1;   /* at the LF */
    }
    return true;
}

http_req_state_t http_req_feed(http_req_t *r, const char *data, size_t n)
{
    r->consumed = n;
    if (r->state != HTTP_REQ_MORE)
        return r->state;
    for (size_t i = 0; i < n; i++) {
        if (r->len >= HTTP_REQ_MAX) {
            r->state = HTTP_REQ_TOO_BIG;
            r->consumed = n;
            return r->state;
        }
        if (data[i] == '\0') {
            r->state = HTTP_REQ_BAD;
            r->consumed = n;
            return r->state;
        }
        r->buf[r->len++] = data[i];
        r->buf[r->len] = '\0';
        if (r->len >= 4 && memcmp(r->buf + r->len - 4, "\r\n\r\n", 4) == 0) {
            const char *eol = memchr(r->buf, '\r', r->len);   /* head ends in CRLF CRLF, so one exists */
            r->state = parse_line(r, r->buf, (size_t)(eol - r->buf)) && parse_headers(r, r->len) ? HTTP_REQ_DONE
                                                                                                  : HTTP_REQ_BAD;
            if (r->state == HTTP_REQ_BAD) {
                r->method[0] = '\0';
                r->path[0] = '\0';
                r->has_length = false;
                r->content_length = 0;
            }
            r->consumed = i + 1;
            return r->state;
        }
    }
    r->consumed = n;
    return r->state;
}
