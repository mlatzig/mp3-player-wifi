#include <stdio.h>
#include <string.h>

#include "mp3pw/mp3scan.h"
#include "mp3pw/radio.h"

/* Reconnect delays; the last one repeats. */
static const uint32_t delays_ms[] = { 2000u, 5000u, 10000u, 30000u };
#define N_DELAYS (sizeof delays_ms / sizeof delays_ms[0])

/* One radio, not re-entrant: shared scratch (kept off the lwIP callback stack) for the request, a redirect URL and a
   playlist URL - never two in use at once (follow() parses the URL into r->cur before anything else runs). */
static char s_buf[sizeof ((rp_url_t *)0)->path + sizeof ((rp_url_t *)0)->host + 96];

static bool due(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static uint32_t buffered(const radio_t *r)
{
    return ring_head(r->ring) - ring_tail(r->ring);
}

static void close_conn(radio_t *r)
{
    if (r->conn_open) {
        r->conn_open = false;
        r->net.close(r->net.ctx);
    }
}

/* Stops the stream to the MP3 board (if radio started it) and empties the ring. */
static void stream_off(radio_t *r)
{
    if (r->streaming) {
        r->streaming = false;
        r->out.stop(r->out.ctx);
    }
    ring_reset(r->ring);
}

/* Final error: no automatic retry. */
static void fail(radio_t *r, const char *msg)
{
    close_conn(r);
    stream_off(r);
    snprintf(r->err, sizeof r->err, "%s", msg);
    r->st = RADIO_ERROR;
}

/* Transient error: reconnect later from the home URL; a running stream keeps playing the ring (see radio_poll).
   why = reason, shown by radio_error() until the radio plays again. */
static void retry(radio_t *r, uint32_t now, const char *why)
{
    close_conn(r);
    snprintf(r->err, sizeof r->err, "%s", why);
    r->st = RADIO_RETRY;
    r->t_ms = now + delays_ms[r->delay_idx];
    if (r->delay_idx + 1u < N_DELAYS)
        r->delay_idx++;
}

/* New connection to r->cur. State is set before the call: the callback may arrive from inside resolve(). */
static void begin(radio_t *r, uint32_t now)
{
    r->st = RADIO_RESOLVING;
    r->t_ms = now;
    r->gen++;
    if (r->net.resolve(r->net.ctx, r->cur.host) != 0)
        retry(r, now, "dns failed");
}

/* Redirect or playlist hop to r->cur. */
static void hop(radio_t *r, uint32_t now)
{
    close_conn(r);
    if (++r->hops > RADIO_MAX_HOPS) {
        fail(r, "too many redirects");
        return;
    }
    begin(r, now);
}

/* Absolute URL -> r->cur and hop. */
static void follow(radio_t *r, const char *url, const char *bad_msg, uint32_t now)
{
    rp_url_t u;
    if (rp_parse_url(url, &u) != RP_URL_OK) {
        fail(r, bad_msg);
        return;
    }
    if (u.tls && !r->net.tls_ok) {
        fail(r, "https not supported yet");
        return;
    }
    r->cur = u;
    hop(r, now);
}

/* Location: absolute, "//host/...", "/path" (current host) or relative to the current path's directory. */
static void redirect(radio_t *r, const char *loc, uint32_t now)
{
    char *url = s_buf;
    const char *scheme = r->cur.tls ? "https" : "http";   /* relative Locations keep the current scheme */
    int n;
    if (strncmp(loc, "//", 2) == 0) {
        n = snprintf(url, sizeof s_buf, "%s:%s", scheme, loc);
    } else if (strstr(loc, "://") != NULL) {
        n = snprintf(url, sizeof s_buf, "%s", loc);
    } else if (loc[0] == '/') {
        n = snprintf(url, sizeof s_buf, "%s://%s:%u%s", scheme, r->cur.host, (unsigned)r->cur.port, loc);
    } else {
        size_t dir = strcspn(r->cur.path, "?");
        while (dir > 0 && r->cur.path[dir - 1] != '/')
            dir--;
        n = snprintf(url, sizeof s_buf, "%s://%s:%u%.*s%s", scheme, r->cur.host, (unsigned)r->cur.port, (int)dir,
                     r->cur.path, loc);
    }
    if (n < 0 || (size_t)n >= sizeof s_buf) {
        fail(r, "bad redirect");
        return;
    }
    follow(r, url, "bad redirect", now);
}

static bool ends_ci(const char *path, const char *ext)
{
    size_t n = strcspn(path, "?#");
    size_t e = strlen(ext);
    if (n < e)
        return false;
    for (size_t i = 0; i < e; i++) {
        char c = path[n - e + i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != ext[i])
            return false;
    }
    return true;
}

static bool is_one_of(const char *s, const char *const *list)
{
    for (; *list != NULL; list++)
        if (strcmp(s, *list) == 0)
            return true;
    return false;
}

static const char *const types_mp3[] = { "audio/mpeg", "audio/mp3", NULL };
static const char *const types_m3u[] = { "audio/x-mpegurl", "audio/mpegurl", "application/vnd.apple.mpegurl", NULL };
static const char *const types_bad[] = { "audio/aac", "audio/aacp", "audio/ogg", "application/ogg", NULL };

/* Response head complete: redirect, error, playlist or audio body. */
static void on_head(radio_t *r, uint32_t now)
{
    const rp_head_t *h = &r->head.h;
    int s = h->status;
    if (s == 301 || s == 302 || s == 303 || s == 307 || s == 308) {
        if (h->location[0] == 0)
            fail(r, "bad redirect");
        else
            redirect(r, h->location, now);
        return;
    }
    if (s != 200) {
        char msg[16];
        snprintf(msg, sizeof msg, "HTTP %d", s);
        /* 5xx: busy. 4xx after the station played once: Icecast answers 404 while its source is gone (server
           restart), CDNs give transient 403s - keep trying. A 4xx on the first connect is final. */
        if ((s >= 500 && s <= 599) || (r->played && s >= 400 && s <= 499))
            retry(r, now, msg);
        else
            fail(r, msg);
        return;
    }
    const char *ct = h->content_type;
    bool playlist = false, sniff = false;
    if (is_one_of(ct, types_m3u)) {
        playlist = true;
        r->pls = false;
    } else if (strcmp(ct, "audio/x-scpls") == 0) {
        playlist = true;
        r->pls = true;
    } else if (is_one_of(ct, types_mp3)) {
        /* audio */
    } else if (is_one_of(ct, types_bad)) {
        fail(r, "format not supported (MP3 only)");
        return;
    } else if (ends_ci(r->cur.path, ".m3u") || ends_ci(r->cur.path, ".m3u8")) {
        playlist = true;
        r->pls = false;
    } else if (ends_ci(r->cur.path, ".pls")) {
        playlist = true;
        r->pls = true;
    } else {
        sniff = true;
    }
    if (playlist) {
        r->st = RADIO_PLAYLIST;
        r->line_len = 0;
        r->line_skip = false;
        r->pl_total = 0;
        return;
    }
    /* sniffing needs the body at ring offset 0 (contiguous): a stream still draining is cut short */
    if (sniff && r->streaming)
        stream_off(r);
    r->sniff = sniff;
    rp_icy_init(&r->icy, h->metaint);
    if (r->streaming) {
        r->st = RADIO_PLAYING;   /* the old ring is still playing: append seamlessly */
        r->err[0] = 0;
        r->play_since_ms = now;
        r->empty = false;
    } else {
        ring_reset(r->ring);
        r->st = RADIO_BUFFERING;
    }
    r->body_start = ring_head(r->ring);
}

/* One complete playlist line; true if it gave a URL (then the radio has moved on). */
static bool playlist_line(radio_t *r, uint32_t now)
{
    if (r->line_skip || r->line_len == 0 || !rp_playlist_url(r->line, r->line_len, r->pls, s_buf, sizeof s_buf))
        return false;
    follow(r, s_buf, "bad url in playlist", now);
    return true;
}

static void playlist_feed(radio_t *r, const uint8_t *p, uint32_t n, uint32_t now)
{
    for (uint32_t i = 0; i < n; i++) {
        if (++r->pl_total > RADIO_PLAYLIST_MAX) {
            fail(r, "playlist too large");
            return;
        }
        char c = (char)p[i];
        if (c == '\n') {
            if (playlist_line(r, now))
                return;
            r->line_len = 0;
            r->line_skip = false;
        } else if (r->line_len < sizeof r->line) {
            r->line[r->line_len++] = c;
        } else {
            r->line_skip = true;
        }
    }
}

/* Audio body: ICY demux into the ring, never more input than the ring can take (audio <= input). */
static uint32_t audio_feed(radio_t *r, const uint8_t *p, uint32_t n, uint32_t now)
{
    static uint8_t tmp[512];   /* one radio, not re-entrant: off the (lwIP callback) stack */
    uint32_t i = 0;
    while (i < n) {
        uint32_t k = ring_free(r->ring);
        if (k == 0)
            break;
        if (k > n - i)
            k = n - i;
        if (k > sizeof tmp)
            k = sizeof tmp;
        memcpy(tmp, p + i, k);
        uint32_t a = rp_icy_feed(&r->icy, tmp, k);
        ring_write(r->ring, tmp, a);
        i += k;
    }
    if (r->icy.title_new) {
        r->icy.title_new = false;
        memcpy(r->title, r->icy.title, sizeof r->title);
    }
    if (r->sniff && ring_head(r->ring) - r->body_start >= RADIO_SNIFF) {
        const uint8_t *b = r->ring->buf + (r->body_start & (r->ring->size - 1u));
        if (mp3_find_frame(b, RADIO_SNIFF) < 0) {
            fail(r, "format not supported (MP3 only)");
            return n;
        }
        r->sniff = false;
    }
    if (r->st == RADIO_BUFFERING && !r->sniff && buffered(r) >= RADIO_PREBUF) {
        if (!r->out.start(r->out.ctx)) {
            fail(r, "stream start failed");
            return n;
        }
        r->streaming = true;
        r->st = RADIO_PLAYING;
        r->played = true;
        r->err[0] = 0;
        r->play_since_ms = now;
        r->empty = false;
    }
    return i;
}

void radio_init(radio_t *r, const radio_net_t *net, const radio_out_t *out, ring_t *ring)
{
    memset(r, 0, sizeof *r);
    r->net = *net;
    r->out = *out;
    r->ring = ring;
    r->st = RADIO_IDLE;
}

int radio_play(radio_t *r, const char *url, uint32_t now_ms)
{
    radio_stop(r);
    r->err[0] = 0;
    r->title[0] = 0;
    r->underruns = 0;
    r->played = false;
    rp_url_t u;
    int rc = rp_parse_url(url, &u) != RP_URL_OK ? -2 : (u.tls && !r->net.tls_ok) ? -1 : 0;
    if (rc != 0) {   /* nothing started: leave ring and stream alone */
        snprintf(r->err, sizeof r->err, "%s", rc == -1 ? "https not supported yet" : "bad url");
        r->st = RADIO_ERROR;
        return rc;
    }
    ring_reset(r->ring);   /* the caller guarantees the stream is stopped */
    r->home = u;
    r->cur = u;
    r->hops = 0;
    r->delay_idx = 0;
    begin(r, now_ms);
    return 0;
}

void radio_stop(radio_t *r)
{
    if (r->st == RADIO_IDLE || r->st == RADIO_ERROR) {   /* ring/stream not ours (ERROR already reset) */
        r->st = RADIO_IDLE;
        return;
    }
    close_conn(r);
    stream_off(r);
    r->st = RADIO_IDLE;
}

void radio_poll(radio_t *r, uint32_t now_ms)
{
    switch (r->st) {
    case RADIO_RETRY:
        if (due(now_ms, r->t_ms)) {
            r->hops = 0;
            r->cur = r->home;
            begin(r, now_ms);
        }
        break;
    case RADIO_RESOLVING:
    case RADIO_CONNECTING:
    case RADIO_HEAD:
    case RADIO_PLAYLIST:
    case RADIO_BUFFERING:
    case RADIO_PLAYING:
        if ((r->st == RADIO_BUFFERING || r->st == RADIO_PLAYING) && ring_free(r->ring) == 0)
            r->t_ms = now_ms;   /* back-pressure, not a stall */
        if (now_ms - r->t_ms >= RADIO_STALL_MS) {
            retry(r, now_ms, "no data");
            break;
        }
        if (r->st == RADIO_PLAYING && r->streaming && r->out.idle(r->out.ctx)) {
            /* the stream ended under us (MP3 board reset, start refused by the device): prebuffer and start again.
               No false trigger after a start: out->start leaves idle() false until the device has answered. */
            stream_off(r);
            r->st = RADIO_BUFFERING;
            r->body_start = ring_head(r->ring);
            r->empty = false;
            break;
        }
        if (r->st == RADIO_PLAYING) {
            if (buffered(r) == 0) {
                if (!r->empty)
                    r->underruns++;
                r->empty = true;
            } else {
                r->empty = false;
            }
            if (now_ms - r->play_since_ms >= RADIO_STABLE_MS)
                r->delay_idx = 0;
        }
        break;
    default:
        break;
    }
    /* reconnecting while the stream still plays the old ring: stop it once the ring ran empty */
    if (r->streaming && r->st != RADIO_PLAYING && (buffered(r) == 0 || r->out.idle(r->out.ctx)))
        stream_off(r);
}

void radio_set_error(radio_t *r, const char *msg)
{
    radio_stop(r);
    snprintf(r->err, sizeof r->err, "%s", msg);
    r->st = RADIO_ERROR;
}

uint32_t radio_resolve_gen(const radio_t *r)
{
    return r->gen;
}

void radio_on_resolved(radio_t *r, uint32_t gen, bool ok, const uint8_t ip[4], uint32_t now_ms)
{
    if (r->st != RADIO_RESOLVING || gen != r->gen)
        return;
    if (!ok) {
        retry(r, now_ms, "dns failed");
        return;
    }
    r->st = RADIO_CONNECTING;
    r->t_ms = now_ms;
    r->conn_open = true;
    if (r->net.connect(r->net.ctx, ip, r->cur.port, r->cur.host, r->cur.tls) != 0) {
        r->conn_open = false;
        retry(r, now_ms, "connect failed");
    }
}

void radio_on_connected(radio_t *r, bool ok, uint32_t now_ms)
{
    if (r->st != RADIO_CONNECTING)
        return;
    if (!ok) {
        r->conn_open = false;   /* failed connection is gone already */
        retry(r, now_ms, "connect failed");
        return;
    }
    char *req = s_buf;
    char port[8] = "";
    if (r->cur.port != (r->cur.tls ? 443 : 80))
        snprintf(port, sizeof port, ":%u", (unsigned)r->cur.port);
    int n = snprintf(req, sizeof s_buf,
                     "GET %s HTTP/1.0\r\nHost: %s%s\r\nUser-Agent: mp3pw/1.0\r\nIcy-MetaData: 1\r\n\r\n", r->cur.path,
                     r->cur.host, port);
    r->st = RADIO_HEAD;
    r->t_ms = now_ms;
    rp_head_init(&r->head);
    if (n < 0 || (size_t)n >= sizeof s_buf || r->net.send(r->net.ctx, (const uint8_t *)req, (uint32_t)n) != 0)
        retry(r, now_ms, "send failed");
}

uint32_t radio_on_data(radio_t *r, const uint8_t *p, uint32_t n, uint32_t now_ms)
{
    uint32_t i = 0;
    r->t_ms = now_ms;
    if (r->st == RADIO_HEAD) {
        rp_head_state_t hs = rp_head_feed(&r->head, p, n);
        if (hs == RP_HEAD_MORE)
            return n;
        if (hs == RP_HEAD_BAD) {
            fail(r, "bad response");
            return n;
        }
        i = r->head.consumed;
        on_head(r, now_ms);
    }
    if (r->st == RADIO_PLAYLIST) {
        playlist_feed(r, p + i, n - i, now_ms);
        return n;
    }
    if (r->st == RADIO_BUFFERING || r->st == RADIO_PLAYING)
        return i + audio_feed(r, p + i, n - i, now_ms);
    return n;   /* not expecting data (moved on or stopped): drop it */
}

void radio_on_closed(radio_t *r, uint32_t now_ms)
{
    r->conn_open = false;
    switch (r->st) {
    case RADIO_PLAYLIST:
        if (!playlist_line(r, now_ms))   /* last line may lack the newline */
            fail(r, "no stream in playlist");
        break;
    case RADIO_RESOLVING:
    case RADIO_CONNECTING:
    case RADIO_HEAD:
    case RADIO_BUFFERING:
    case RADIO_PLAYING:
        retry(r, now_ms, "connection lost");
        break;
    default:
        break;
    }
}

radio_state_t radio_state(const radio_t *r)
{
    return r->st;
}

const char *radio_state_name(radio_state_t s)
{
    static const char *const names[] = { "idle",      "resolving", "connecting", "head", "playlist",
                                         "buffering", "playing",   "retry",      "error" };
    return (unsigned)s < sizeof names / sizeof names[0] ? names[s] : "?";
}

const char *radio_title(const radio_t *r)
{
    return r->title;
}

const char *radio_error(const radio_t *r)
{
    return r->err;
}

uint32_t radio_underruns(const radio_t *r)
{
    return r->underruns;
}

uint32_t radio_buffered(const radio_t *r)
{
    return buffered(r);
}
