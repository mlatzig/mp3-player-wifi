#ifndef MP3PW_RADIO_PROTO_H
#define MP3PW_RADIO_PROTO_H

#include <stdbool.h>
#include <stdint.h>

/* Internet radio protocol helpers (no I/O): URL parsing, m3u/pls playlists, HTTP/ICY response head parser and ICY
 * metadata demultiplexer. */

typedef struct {
    char host[64];
    uint16_t port;
    char path[480];   /* CDN redirects carry long token query strings */
    bool tls;         /* https:// */
} rp_url_t;

typedef enum { RP_URL_OK = 0, RP_URL_BAD } rp_url_rc_t;

/* http(s)://host[:port][/path], default port 80 (https: 443), path "/"; out untouched on RP_URL_BAD. */
rp_url_rc_t rp_parse_url(const char *url, rp_url_t *out);

/* First stream URL of an m3u/m3u8 or pls body (len bytes, not NUL-terminated); false if none. */
bool rp_playlist_url(const char *body, uint32_t len, bool pls, char *out, uint32_t out_size);
/* Length of that first stream URL (0 = none), e.g. to tell "too long for out" from "no URL". */
uint32_t rp_playlist_url_len(const char *body, uint32_t len, bool pls);

typedef struct {
    int status;            /* e.g. 200, 302 */
    char location[512];    /* Location for 3xx (may be relative) */
    char content_type[48]; /* lower-case, parameters cut */
    uint32_t metaint;      /* icy-metaint, 0 = none */
    char name[64];         /* icy-name */
    uint16_t kbps;         /* icy-br, 0 = unknown */
} rp_head_t;

/* Head parser over arbitrary pieces; DONE when the empty line arrived; consumed = bytes of the last call that
 * belong to the head (body starts after them); with RP_HEAD_MORE consumed = n (everything was absorbed). Accepts "HTTP/1.x" and "ICY 200 OK" status lines. */
/* A head over RP_HEAD_MAX bytes, a Location over 511 bytes, or an over-long (> 639 bytes) status line or
 * Location/Content-Type/icy-metaint/icy-br line gives RP_HEAD_BAD; other over-long lines are ignored. */
#define RP_HEAD_MAX 4096u
typedef enum { RP_HEAD_MORE = 0, RP_HEAD_DONE, RP_HEAD_BAD } rp_head_state_t;
typedef struct {
    char line[640];   /* a Location line with a 511-byte URL fits */
    uint16_t len;
    rp_head_t h;
    rp_head_state_t st;
    uint32_t consumed;
    bool first;
    uint32_t total;   /* head bytes so far, limit RP_HEAD_MAX */
    bool skip;        /* current line exceeds the buffer */
} rp_head_rx_t;

void rp_head_init(rp_head_rx_t *r);
rp_head_state_t rp_head_feed(rp_head_rx_t *r, const uint8_t *p, uint32_t n);

/* ICY demux: splits audio from metadata blocks (every metaint audio bytes one length byte L, then L*16 bytes). */
typedef struct {
    uint32_t metaint, until_meta;
    uint16_t meta_left;
    char meta[256];
    uint16_t meta_len;
    char title[64];   /* StreamTitle, control chars removed, UTF-8 (Latin-1 input converted), <= 63 bytes */
    bool title_new;   /* set when the title changed; the consumer clears it */
} rp_icy_t;

void rp_icy_init(rp_icy_t *d, uint32_t metaint);
/* Processes n input bytes in place: audio bytes are compacted to the front of p; returns the audio byte count. */
uint32_t rp_icy_feed(rp_icy_t *d, uint8_t *p, uint32_t n);

#endif
