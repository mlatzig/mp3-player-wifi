#ifndef MP3PW_RADIO_H
#define MP3PW_RADIO_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/radio_proto.h"
#include "mp3pw/ring.h"

/* Internet radio client state machine (no I/O): HTTP/1.0 GET over a narrow network interface, follows redirects
 * (301/302/303/307/308, absolute or relative Location) and m3u/pls playlists (together at most RADIO_MAX_HOPS new
 * connections per attempt), accepts MP3 only, strips ICY metadata, writes the audio into the shared ring, starts the
 * stream to the MP3 board after RADIO_PREBUF bytes and reconnects after 2, 5, 10, 30, 30 ... s on errors, a closed
 * connection or RADIO_STALL_MS without data.
 *
 * Network contract: resolve/connect start an operation whose result arrives through radio_on_resolved/
 * radio_on_connected; radio_on_data delivers received bytes and returns how many were consumed - the caller keeps the
 * rest (TCP back-pressure: delay tcp_recved) and offers it again later; radio_on_closed reports a remote close or
 * error. After radio calls net->close no more events of that connection may be delivered (connection events carry no
 * token; the glue guarantees this).
 * DNS cannot be cancelled, so resolve results carry a generation: radio increments it *before* calling
 * net->resolve, the glue reads radio_resolve_gen() inside or right after resolve() and passes that value back to
 * radio_on_resolved; results with an older generation (e.g. station A's answer after radio_play(B)) are ignored. */

#define RADIO_PREBUF (32u * 1024u)   /* bytes in the ring before the stream starts */
#define RADIO_MAX_HOPS 5u            /* redirects + playlist hops per connection attempt */
#define RADIO_STALL_MS 15000u        /* no data (and ring not full) -> reconnect */
#define RADIO_STABLE_MS 60000u       /* playing this long resets the reconnect delay sequence */
#define RADIO_SNIFF 4096u            /* unknown Content-Type: an MP3 frame must show up within these bytes */
#define RADIO_PLAYLIST_MAX 4096u     /* playlist body limit */

typedef struct {
    int (*resolve)(void *ctx, const char *host);                   /* starts DNS; 0 = started */
    /* 0 = started; host = server name (TLS SNI), tls = https (only offered when tls_ok) */
    int (*connect)(void *ctx, const uint8_t ip[4], uint16_t port, const char *host, bool tls);
    int (*send)(void *ctx, const uint8_t *p, uint32_t n);          /* 0 ok */
    void (*close)(void *ctx);
    void *ctx;
    bool tls_ok;   /* the glue can do https; otherwise https URLs give "https not supported" */
} radio_net_t;

typedef enum {
    RADIO_IDLE = 0,
    RADIO_RESOLVING,
    RADIO_CONNECTING,
    RADIO_HEAD,
    RADIO_PLAYLIST,
    RADIO_BUFFERING,
    RADIO_PLAYING,
    RADIO_RETRY,
    RADIO_ERROR
} radio_state_t;

typedef struct {
    bool (*start)(void *ctx); /* start the stream to the MP3 board from ring offset 0 (ring already filled) */
    void (*stop)(void *ctx);
    bool (*idle)(void *ctx);
    void *ctx;
} radio_out_t;

/* State (all fields private). home = URL given to radio_play (every reconnect starts there), cur = URL of the
 * current connection. streaming = out->start() succeeded and out->stop() not yet called; it stays true during a
 * reconnect until the ring runs empty (then stop + ring_reset, prebuffer again). */
typedef struct {
    radio_net_t net;
    radio_out_t out;
    ring_t *ring;
    radio_state_t st;
    rp_url_t home, cur;
    uint8_t hops;            /* new connections of this attempt (redirect / playlist) */
    uint8_t delay_idx;       /* next reconnect delay */
    bool conn_open;          /* net->connect succeeded, close needed */
    bool streaming;
    bool sniff;              /* unknown Content-Type: waiting for an MP3 frame in the first RADIO_SNIFF bytes */
    bool pls;                /* playlist is .pls (else m3u) */
    bool line_skip;          /* playlist line longer than the buffer */
    bool empty;              /* ring empty seen while PLAYING (underrun already counted) */
    uint32_t t_ms;           /* last progress (event or data); retry: time of the next attempt */
    uint32_t play_since_ms;  /* entered PLAYING */
    uint32_t body_start;     /* ring head when the audio body began (sniff window) */
    uint32_t pl_total;       /* playlist body bytes */
    uint32_t underruns;
    uint32_t gen;            /* resolve generation (see radio_resolve_gen) */
    rp_head_rx_t head;
    rp_icy_t icy;
    char line[512];          /* playlist line */
    uint16_t line_len;
    char title[64];
    char err[48];
    bool played;             /* reached PLAYING since radio_play: a later 4xx is retried, not final */
} radio_t;

void radio_init(radio_t *r, const radio_net_t *net, const radio_out_t *out, ring_t *ring);
/* 0 ok, -1 https without tls_ok, -2 bad url; url may be a playlist URL. Resets the ring (the caller guarantees the stream is
 * stopped) and starts resolving. */
int radio_play(radio_t *r, const char *url, uint32_t now_ms);
/* Closes, stops the stream, ring free for others; state IDLE. In IDLE or ERROR radio owns neither ring nor stream:
 * only the state is set (the ring may be in use by the audiobook player). */
void radio_stop(radio_t *r);
/* Timers (retry, stall), underrun count; PLAYING with the stream gone idle (MP3 board reset) -> BUFFERING again. */
void radio_poll(radio_t *r, uint32_t now_ms);
/* Stops the radio and sets ERROR with msg (e.g. "no network": the glue refuses play without WiFi stack). */
void radio_set_error(radio_t *r, const char *msg);
/* gen = radio_resolve_gen() of the resolve() call this result belongs to */
void radio_on_resolved(radio_t *r, uint32_t gen, bool ok, const uint8_t ip[4], uint32_t now_ms);
uint32_t radio_resolve_gen(const radio_t *r);
void radio_on_connected(radio_t *r, bool ok, uint32_t now_ms);
uint32_t radio_on_data(radio_t *r, const uint8_t *p, uint32_t n, uint32_t now_ms); /* returns bytes consumed */
void radio_on_closed(radio_t *r, uint32_t now_ms);
radio_state_t radio_state(const radio_t *r);
/* "idle","resolving","connecting","head","playlist","buffering","playing","retry","error" */
const char *radio_state_name(radio_state_t s);
const char *radio_title(const radio_t *r);
/* Reason of the last ERROR, or of the last retry (RETRY and the reconnect attempt after it) until the radio plays
 * again; "" after radio_play until then. */
const char *radio_error(const radio_t *r);
uint32_t radio_underruns(const radio_t *r);
uint32_t radio_buffered(const radio_t *r);   /* bytes in the ring */

#endif
