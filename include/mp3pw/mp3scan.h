#ifndef MP3PW_MP3SCAN_H
#define MP3PW_MP3SCAN_H

#include <stdbool.h>
#include <stdint.h>

/* MPEG audio Layer III frame headers (MPEG-1, 2, 2.5), Xing/Info header, duration, frame search, and the upload
 * filter that strips a leading ID3v2 tag and checks that the data is Layer III. */

typedef struct {
    uint8_t version;      /* 1 = MPEG-1, 2 = MPEG-2, 25 = MPEG-2.5 */
    uint16_t kbps;
    uint32_t rate_hz;
    uint8_t channels;     /* 1 or 2 */
    uint16_t samples;     /* per frame: 1152 (MPEG-1) or 576 */
    uint32_t frame_len;   /* bytes incl. header and padding */
} mp3_hdr_t;

/* Parses the 4 header bytes; false unless sync (11 bits), Layer III, bitrate index 1..14, rate index 0..2. */
bool mp3_parse(const uint8_t h[4], mp3_hdr_t *out);
/* First offset o in buf[0..len) with a valid header at o whose next header (o + frame_len) is valid with the same
 * version/rate, or a valid header at o that ends exactly at len (last frame); -1 if none. */
int32_t mp3_find_frame(const uint8_t *buf, uint32_t len);
/* ID3v2 tag length incl. the 10-byte header (and footer if flagged) if buf starts with "ID3", else 0. */
uint32_t mp3_id3v2_len(const uint8_t h[10]);
/* Xing/Info frame count of the first frame (frame starts at buf[0]); 0 if none. */
uint32_t mp3_xing_frames(const uint8_t *buf, uint32_t len, const mp3_hdr_t *h);
/* Duration in ms: Xing frames if > 0, else CBR (audio_bytes * 8 / kbps). */
uint32_t mp3_duration_ms(const mp3_hdr_t *first, uint32_t xing_frames, uint32_t audio_bytes);

/* Upload filter: feed the HTTP body in arbitrary pieces; it emits the bytes to store through out() (in order). */
#define MP3UP_PROBE 2048u
typedef enum { MP3UP_OK = 0, MP3UP_BAD = -1, MP3UP_SINK = -2 } mp3up_rc_t;
typedef struct {
    int (*out)(void *ctx, const uint8_t *p, uint32_t n);   /* 0 ok, else sink error */
    void *ctx;
    uint8_t probe[MP3UP_PROBE];
    uint32_t probe_len;
    uint8_t id3_head[10];
    uint32_t seen;           /* body bytes fed */
    uint32_t skip_left;      /* ID3v2 bytes still to drop */
    bool head_done, probe_done, failed;
    mp3_hdr_t first;
    uint32_t xing_frames;
    uint32_t stored;         /* bytes emitted */
} mp3up_t;

void mp3up_init(mp3up_t *u, int (*out)(void *ctx, const uint8_t *p, uint32_t n), void *ctx);
/* MP3UP_BAD: no Layer III frame within the first MP3UP_PROBE bytes after the tag (the caller aborts the upload). */
mp3up_rc_t mp3up_feed(mp3up_t *u, const uint8_t *p, uint32_t n);
/* End of body: flushes a short probe (file shorter than MP3UP_PROBE) and checks it; then meta is valid.
 * A truncated ID3v2 tag (size beyond the fed data) is MP3UP_BAD. */
mp3up_rc_t mp3up_finish(mp3up_t *u);
/* kbps, rate, duration of the stored data (after finish). */
void mp3up_meta(const mp3up_t *u, uint16_t *kbps, uint32_t *rate_hz, uint32_t *dur_ms);

/* Station files (.m3u/.m3u8/.pls, case-insensitive) are stored as uploaded, without the MP3 checks. */
bool mp3up_is_playlist_name(const char *name);

/* Playlist upload check: emits the bytes unchanged through out(); finish() requires a stream URL line with the rules
 * of rp_playlist_url: m3u = a line (after an optional UTF-8 BOM and blanks, not a '#' comment) starting with
 * http:// or https://; pls = a line "File1 = http(s)://...". More than MP3PL_MAX bytes or a URL line with more than
 * MP3PL_URL_MAX bytes of URL is MP3UP_BAD (the upload refuses a larger Content-Length up front). kbps/dur = 0. */
#define MP3PL_MAX 2048u   /* = PL_PAGE: the player searches only the first 2 KB of a station file */
#define MP3PL_LINE 24u   /* line start kept for the check ("file1 = https://" fits) */
#define MP3PL_URL_MAX 255u   /* longest stream URL (the player's URL buffer PL_URL_MAX - 1); longer = MP3UP_BAD */
typedef struct {
    int (*out)(void *ctx, const uint8_t *p, uint32_t n);
    void *ctx;
    bool pls, found, failed;
    uint32_t seen;
    char line[MP3PL_LINE];   /* start of the current line after leading blanks */
    uint8_t line_len;
    uint16_t line_total;     /* bytes of the current line after leading blanks */
    uint16_t trail;          /* trailing blanks of the current line */
} mp3pl_t;

void mp3pl_init(mp3pl_t *f, bool pls, int (*out)(void *ctx, const uint8_t *p, uint32_t n), void *ctx);
mp3up_rc_t mp3pl_feed(mp3pl_t *f, const uint8_t *p, uint32_t n);
mp3up_rc_t mp3pl_finish(mp3pl_t *f);

#endif
