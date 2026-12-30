#include "mp3pw/http_server.h"

#include <stdio.h>
#include <string.h>

#include "lwip/tcp.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"

#include "mp3pw/api_backend.h"
#include "mp3pw/http_req.h"

#define HTTP_PORT        80
#define HTTP_CONNS       3
#define HTTP_RESP_MAX    3072
#define HTTP_HEAD_MAX    192
#define HTTP_FORM_MAX    256   /* urlencoded POST body */
#define HTTP_IDLE_POLLS  10    /* tcp_poll every 2 slow ticks (2 x 500 ms = 1 s) -> 10 s */
#define HTTP_UPLOAD_POLLS 30   /* idle limit while an upload is open: 30 s */
#define HTTP_DRAIN_POLLS  30   /* total time to read off the rest of a rejected upload body: 30 s */
#define HTTP_DRAIN_MAX    (16u * 1024u * 1024u)   /* ... and at most 16 MB, then the connection is aborted */

typedef enum {
    PH_HEAD = 0,   /* reading the request head */
    PH_FORM,       /* collecting a POST body */
    PH_UPLOAD,     /* PUT body -> backend upload */
    PH_RESP        /* responding; further input is dropped */
} phase_t;

typedef struct {
    bool used;
    struct tcp_pcb *pcb;
    http_req_t req;
    phase_t phase;
    uint32_t body_left;         /* request body bytes still expected (form / upload) */
    bool uploading;             /* upload open in the backend */
    uint16_t form_len;
    char form[HTTP_FORM_MAX + 1];
    api_body_t body;            /* streamed response part; more == NULL once it returned 0 / < 0 */
    size_t off;                 /* resp[off, len) not yet handed to tcp_write */
    size_t len;
    const uint8_t *sbody;       /* const body in flash following the head (sent without copying), NULL = none */
    size_t soff, slen;
    uint32_t queued;            /* bytes handed to tcp_write */
    uint32_t acked;
    uint8_t idle;
    bool drain;                 /* error reply sent, rest of the upload body (body_left) is read and discarded */
    uint8_t drain_polls;
    uint32_t drain_bytes;
    char resp[HTTP_RESP_MAX];   /* head + body, head right-aligned in front of the body; later body refills */
} conn_t;

static conn_t s_conns[HTTP_CONNS];
static void (*s_view_fn)(api_view_t *v);
static const api_backend_t *s_backend;

static const char *status_text(int status)
{
    switch (status) {
    case 100: return "Continue";
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 431: return "Request Header Fields Too Large";
    case 507: return "Insufficient Storage";
    default:  return "Internal Server Error";
    }
}

/* Frees the slot; ends an open upload and a running body producer */
static void conn_release(conn_t *c)
{
    if (c->uploading && s_backend != NULL)
        s_backend->upload_abort(s_backend->ctx);
    c->uploading = false;
    if (c->body.more != NULL)
        api_backend_body_done(c->body.ctx);
    c->body.more = NULL;
    c->used = false;
    c->pcb = NULL;
}

/* Graceful close; abort if that fails. Returns ERR_ABRT if the pcb was aborted. */
static err_t conn_close(conn_t *c, struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
    tcp_err(pcb, NULL);
    conn_release(c);
    if (tcp_close(pcb) != ERR_OK) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return ERR_OK;
}

static err_t conn_abort(conn_t *c, struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    conn_release(c);
    tcp_abort(pcb);
    return ERR_ABRT;
}

/* Hands as much of the response to lwIP as the send buffer takes, refilling from body.more; closes when everything
 * is acknowledged. ERR_ABRT = connection aborted. */
static err_t pump(conn_t *c, struct tcp_pcb *pcb)
{
    for (;;) {
        if (c->off >= c->len && c->soff < c->slen) {
            size_t room = tcp_sndbuf(pcb);
            size_t n = c->slen - c->soff;
            if (n > room)
                n = room;
            if (n > TCP_MSS)
                n = TCP_MSS;
            if (n == 0)
                break;
            err_t e = tcp_write(pcb, c->sbody + c->soff, (u16_t)n, 0);   /* const flash data: no copy */
            if (e == ERR_MEM)
                break;
            if (e != ERR_OK)
                return conn_abort(c, pcb);
            c->soff += n;
            c->queued += (uint32_t)n;
            continue;
        }
        if (c->off >= c->len) {
            if (c->body.more == NULL)
                break;
            int32_t r = c->body.more(c->body.ctx, c->resp, HTTP_RESP_MAX);
            if (r <= 0) {
                c->body.more = NULL;   /* the producer has freed its context */
                if (r < 0)
                    return conn_abort(c, pcb);   /* truncated body: reset, so the client sees the error */
                break;
            }
            c->off = 0;
            c->len = (size_t)r;
        }
        size_t room = tcp_sndbuf(pcb);
        size_t n = c->len - c->off;
        if (n > room)
            n = room;
        if (n > TCP_MSS)
            n = TCP_MSS;
        if (n == 0)
            break;
        err_t e = tcp_write(pcb, c->resp + c->off, (u16_t)n, TCP_WRITE_FLAG_COPY);
        if (e == ERR_MEM)
            break;          /* queue full: continue from the sent/poll callback */
        if (e != ERR_OK)
            return conn_abort(c, pcb);
        c->off += n;
        c->queued += (uint32_t)n;
    }
    tcp_output(pcb);
    if (!c->drain && c->body.more == NULL && c->off >= c->len && c->soff >= c->slen && c->acked >= c->queued)
        return conn_close(c, pcb);
    return ERR_OK;
}

/* Puts the head right-aligned in front of resp[HTTP_HEAD_MAX] (body of blen bytes there, or a streamed body) */
static void start_response(conn_t *c, int status, const char *ctype, size_t blen, bool known_len, const char *cache)
{
    char head[HTTP_HEAD_MAX];
    int hl;
    if (known_len)
        hl = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\n"
                      "Cache-Control: %s\r\nConnection: close\r\n\r\n", status, status_text(status), ctype,
                      (unsigned long)blen, cache != NULL ? cache : "no-store");
    else
        hl = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nCache-Control: no-store\r\n"
                      "Connection: close\r\n\r\n", status, status_text(status), ctype);
    if (hl <= 0 || hl >= (int)sizeof head) {
        hl = snprintf(head, sizeof head, "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n"
                      "Connection: close\r\n\r\n");
        blen = 0;
        if (c->body.more != NULL)
            api_backend_body_done(c->body.ctx);
        c->body.more = NULL;
    }
    memcpy(c->resp + HTTP_HEAD_MAX - hl, head, (size_t)hl);
    c->off = HTTP_HEAD_MAX - (size_t)hl;
    c->len = c->body.more != NULL ? HTTP_HEAD_MAX : HTTP_HEAD_MAX + blen;
    c->phase = PH_RESP;
}

/* Short text reply for a status code (204: empty) */
static void respond_status(conn_t *c, int status)
{
    char *body = c->resp + HTTP_HEAD_MAX;
    size_t blen = 0;
    if (status != 204)
        blen = (size_t)snprintf(body, HTTP_RESP_MAX - HTTP_HEAD_MAX, "%s\n", status == 201 ? "created" :
                                status_text(status));
    start_response(c, status, "text/plain; charset=utf-8", blen, true, NULL);
}

static void respond_api(conn_t *c)
{
    char *body = c->resp + HTTP_HEAD_MAX;
    size_t bsize = HTTP_RESP_MAX - HTTP_HEAD_MAX;
    api_view_t v;
    memset(&v, 0, sizeof v);
    s_view_fn(&v);
    c->form[c->form_len] = '\0';
    api_response_t r = api_handle(c->req.method, c->req.path, c->form, &v, s_backend, body, bsize);
    if (r.static_body != NULL) {
        start_response(c, r.status, r.content_type, r.len, true, r.cache_control);
        c->len = HTTP_HEAD_MAX;   /* head only; the body follows straight from flash */
        c->sbody = r.static_body;
        c->soff = 0;
        c->slen = r.len;
        return;
    }
    if (r.body.more != NULL) {
        c->body = r.body;
        start_response(c, r.status, r.content_type, r.len, r.len > 0, r.cache_control);
        return;
    }
    if (r.len >= bsize) {
        respond_status(c, 500);
        return;
    }
    start_response(c, r.status, r.content_type, r.len, true, r.cache_control);
}

/* "Expect: 100-continue" anywhere in the head (case-insensitive) */
static bool wants_continue(const http_req_t *r)
{
    static const char key[] = "100-continue";
    const size_t kl = sizeof key - 1;
    for (size_t i = 0; i + kl <= r->len; i++) {
        size_t k = 0;
        while (k < kl && (r->buf[i + k] | 0x20) == key[k])
            k++;
        if (k == kl)
            return true;
    }
    return false;
}

static void upload_finish(conn_t *c)
{
    int st = s_backend->upload_end(s_backend->ctx);
    c->uploading = false;   /* upload_end always ends the upload (committed or aborted) */
    respond_status(c, st);
}

/* Error reply while the client may still be sending: keep the connection and discard the rest of the body, so the
 * browser can read the reply instead of seeing a reset */
static void reply_and_drain(conn_t *c, int status)
{
    respond_status(c, status);
    c->drain = c->body_left > 0;
    c->drain_polls = 0;
    c->drain_bytes = 0;
}

static void upload_error(conn_t *c, int status)
{
    s_backend->upload_abort(s_backend->ctx);
    c->uploading = false;
    reply_and_drain(c, status);
}

/* Head complete: decides how the body is handled */
static void head_done(conn_t *c, struct tcp_pcb *pcb)
{
    if (strcmp(c->req.method, "PUT") == 0 && strncmp(c->req.path, "/api/files/", 11) == 0) {
        int st = api_upload_begin(s_backend, c->req.path, &c->req);
        if (st != 0) {
            c->body_left = c->req.has_length && !wants_continue(&c->req) ? c->req.content_length : 0;
            reply_and_drain(c, st);   /* with "Expect: 100-continue" the client does not send the body */
            return;
        }
        c->uploading = true;
        c->body_left = c->req.content_length;
        c->phase = PH_UPLOAD;
        if (wants_continue(&c->req)) {
            static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
            if (tcp_write(pcb, cont, sizeof cont - 1, TCP_WRITE_FLAG_COPY) == ERR_OK) {
                c->queued += sizeof cont - 1;
                tcp_output(pcb);
            }
        }
        if (c->body_left == 0)
            upload_finish(c);
        return;
    }
    if (strcmp(c->req.method, "POST") == 0 && c->req.has_length && c->req.content_length > 0) {
        if (c->req.content_length > HTTP_FORM_MAX) {
            respond_status(c, 413);
            return;
        }
        c->body_left = c->req.content_length;
        c->form_len = 0;
        c->phase = PH_FORM;
        return;
    }
    respond_api(c);   /* no body (other methods: a body is ignored) */
}

/* Body bytes of the current request (beyond the expected length: ignored) */
static void body_feed(conn_t *c, const uint8_t *d, size_t n)
{
    if (n > c->body_left)
        n = c->body_left;
    if (n == 0)
        return;
    c->body_left -= (uint32_t)n;
    if (c->phase == PH_FORM) {
        memcpy(c->form + c->form_len, d, n);
        c->form_len = (uint16_t)(c->form_len + n);
        if (c->body_left == 0)
            respond_api(c);
        return;
    }
    int st = s_backend->upload_data(s_backend->ctx, d, (uint32_t)n);
    if (st != 0) {
        upload_error(c, st);
        return;
    }
    if (c->body_left == 0)
        upload_finish(c);
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    conn_t *c = arg;
    if (p == NULL) {
        if (c->phase == PH_RESP) {
            c->drain = false;        /* the client is done sending: finish the reply, then close */
            return pump(c, pcb);
        }
        return conn_close(c, pcb);   /* peer closed before the request was complete (an upload is aborted) */
    }
    if (err != ERR_OK) {
        pbuf_free(p);
        return conn_abort(c, pcb);
    }
    c->idle = 0;
    u16_t total = p->tot_len;
    for (struct pbuf *q = p; q != NULL; q = q->next) {
        const uint8_t *d = q->payload;
        size_t n = q->len;
        if (c->phase == PH_HEAD) {
            http_req_state_t st = http_req_feed(&c->req, (const char *)d, n);
            if (st == HTTP_REQ_MORE)
                continue;
            if (st == HTTP_REQ_BAD || st == HTTP_REQ_TOO_BIG) {
                respond_status(c, st == HTTP_REQ_BAD ? 400 : 431);
                break;
            }
            d += c->req.consumed;
            n -= c->req.consumed;
            head_done(c, pcb);
        }
        if (c->phase == PH_FORM || c->phase == PH_UPLOAD) {
            body_feed(c, d, n);
        } else if (c->phase == PH_RESP && c->drain) {
            if (n > c->body_left)
                n = c->body_left;
            c->body_left -= (uint32_t)n;
            c->drain_bytes += (uint32_t)n;
            if (c->body_left == 0)
                c->drain = false;
        }
    }
    pbuf_free(p);
    if (c->drain && c->drain_bytes > HTTP_DRAIN_MAX)
        return conn_abort(c, pcb);
    tcp_recved(pcb, total);   /* only now: the window opens as fast as the NAND takes the data */
    if (c->phase == PH_RESP)
        return pump(c, pcb);
    return ERR_OK;
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    conn_t *c = arg;
    c->idle = 0;
    c->acked += len;
    if (c->phase == PH_RESP)
        return pump(c, pcb);
    return ERR_OK;
}

static err_t on_poll(void *arg, struct tcp_pcb *pcb)
{
    conn_t *c = arg;
    if (c->drain && ++c->drain_polls >= HTTP_DRAIN_POLLS)
        return conn_abort(c, pcb);
    uint8_t limit = c->phase == PH_UPLOAD ? HTTP_UPLOAD_POLLS : HTTP_IDLE_POLLS;
    if (++c->idle >= limit)
        return conn_close(c, pcb);
    if (c->phase == PH_RESP)
        return pump(c, pcb);
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    (void)err;
    if (arg != NULL)
        conn_release(arg);   /* the pcb is already freed by lwIP */
}

static err_t on_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || newpcb == NULL)
        return ERR_VAL;
    conn_t *c = NULL;
    for (int i = 0; i < HTTP_CONNS; i++) {
        if (!s_conns[i].used) {
            c = &s_conns[i];
            break;
        }
    }
    if (c == NULL) {
        tcp_abort(newpcb);
        return ERR_ABRT;
    }
    c->used = true;
    c->pcb = newpcb;
    c->phase = PH_HEAD;
    c->body_left = 0;
    c->uploading = false;
    c->form_len = 0;
    c->body.more = NULL;
    c->body.ctx = NULL;
    c->off = c->len = 0;
    c->sbody = NULL;
    c->soff = c->slen = 0;
    c->queued = c->acked = 0;
    c->idle = 0;
    c->drain = false;
    http_req_reset(&c->req);
    tcp_backlog_accepted(newpcb);
    tcp_arg(newpcb, c);
    tcp_recv(newpcb, on_recv);
    tcp_sent(newpcb, on_sent);
    tcp_poll(newpcb, on_poll, 2);
    tcp_err(newpcb, on_err);
    return ERR_OK;
}

void http_server_start(void (*view_fn)(api_view_t *v), const api_backend_t *backend)
{
    s_view_fn = view_fn;
    s_backend = backend;
    cyw43_arch_lwip_begin();
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (pcb == NULL || tcp_bind(pcb, IP_ANY_TYPE, HTTP_PORT) != ERR_OK) {
        printf("http: bind failed\r\n");
        if (pcb)
            tcp_close(pcb);
        cyw43_arch_lwip_end();
        return;
    }
    struct tcp_pcb *l = tcp_listen_with_backlog(pcb, HTTP_CONNS);
    if (l == NULL) {
        printf("http: listen failed\r\n");
        tcp_close(pcb);
    } else {
        tcp_accept(l, on_accept);
    }
    cyw43_arch_lwip_end();
}
