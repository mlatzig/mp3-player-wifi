#include "mp3pw/mp3scan.h"

#include <string.h>

static const uint16_t kbps_v1[14] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
static const uint16_t kbps_v2[14] = {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
static const uint32_t rate_v1[3] = {44100, 48000, 32000};
static const uint32_t rate_v2[3] = {22050, 24000, 16000};
static const uint32_t rate_v25[3] = {11025, 12000, 8000};

bool mp3_parse(const uint8_t h[4], mp3_hdr_t *out)
{
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0)
        return false;
    uint32_t vb = (h[1] >> 3) & 3u;
    if (vb == 1 || ((h[1] >> 1) & 3u) != 1)   /* reserved version, not Layer III */
        return false;
    uint32_t bi = h[2] >> 4;
    uint32_t ri = (h[2] >> 2) & 3u;
    if (bi < 1 || bi > 14 || ri > 2)
        return false;
    bool v1 = vb == 3;
    out->version = v1 ? 1 : (vb == 2 ? 2 : 25);
    out->kbps = v1 ? kbps_v1[bi - 1] : kbps_v2[bi - 1];
    out->rate_hz = v1 ? rate_v1[ri] : (vb == 2 ? rate_v2[ri] : rate_v25[ri]);
    out->channels = (h[3] >> 6) == 3 ? 1 : 2;
    out->samples = v1 ? 1152 : 576;
    out->frame_len = (v1 ? 144000u : 72000u) * out->kbps / out->rate_hz + ((h[2] >> 1) & 1u);
    return true;
}

int32_t mp3_find_frame(const uint8_t *buf, uint32_t len)
{
    for (uint32_t o = 0; o + 4 <= len; o++) {
        mp3_hdr_t a, b;
        if (!mp3_parse(buf + o, &a))
            continue;
        uint32_t next = o + a.frame_len;
        if (next == len)
            return (int32_t)o;
        if (next + 4 <= len && mp3_parse(buf + next, &b) && b.version == a.version && b.rate_hz == a.rate_hz)
            return (int32_t)o;
    }
    return -1;
}

uint32_t mp3_id3v2_len(const uint8_t h[10])
{
    if (h[0] != 'I' || h[1] != 'D' || h[2] != '3')
        return 0;
    uint32_t sz = ((uint32_t)(h[6] & 0x7F) << 21) | ((uint32_t)(h[7] & 0x7F) << 14) |
                  ((uint32_t)(h[8] & 0x7F) << 7) | (uint32_t)(h[9] & 0x7F);
    return sz + 10u + ((h[5] & 0x10) ? 10u : 0u);
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

uint32_t mp3_xing_frames(const uint8_t *buf, uint32_t len, const mp3_hdr_t *h)
{
    uint32_t off = 4 + (h->version == 1 ? (h->channels == 1 ? 17u : 32u) : (h->channels == 1 ? 9u : 17u));
    if (len < off + 12)
        return 0;
    if (memcmp(buf + off, "Xing", 4) != 0 && memcmp(buf + off, "Info", 4) != 0)
        return 0;
    if (!(be32(buf + off + 4) & 1u))
        return 0;
    return be32(buf + off + 8);
}

uint32_t mp3_duration_ms(const mp3_hdr_t *first, uint32_t xing_frames, uint32_t audio_bytes)
{
    uint64_t ms;
    if (xing_frames > 0)
        ms = (uint64_t)xing_frames * first->samples * 1000u / first->rate_hz;
    else
        ms = first->kbps ? (uint64_t)audio_bytes * 8u / first->kbps : 0;
    return ms > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)ms;
}

void mp3up_init(mp3up_t *u, int (*out)(void *ctx, const uint8_t *p, uint32_t n), void *ctx)
{
    memset(u, 0, sizeof *u);
    u->out = out;
    u->ctx = ctx;
}

static mp3up_rc_t emit(mp3up_t *u, const uint8_t *p, uint32_t n)
{
    if (n == 0)
        return MP3UP_OK;
    if (u->out(u->ctx, p, n) != 0) {
        u->failed = true;
        return MP3UP_SINK;
    }
    u->stored += n;
    return MP3UP_OK;
}

/* Searches the collected probe for the first frame and flushes it from there. */
static mp3up_rc_t probe_check(mp3up_t *u)
{
    int32_t o = mp3_find_frame(u->probe, u->probe_len);
    if (o < 0) {
        u->failed = true;
        return MP3UP_BAD;
    }
    mp3_parse(u->probe + o, &u->first);
    u->xing_frames = mp3_xing_frames(u->probe + o, u->probe_len - (uint32_t)o, &u->first);
    u->probe_done = true;
    return emit(u, u->probe + o, u->probe_len - (uint32_t)o);
}

static void probe_add(mp3up_t *u, const uint8_t *p, uint32_t n)
{
    memcpy(u->probe + u->probe_len, p, n);
    u->probe_len += n;
}

mp3up_rc_t mp3up_feed(mp3up_t *u, const uint8_t *p, uint32_t n)
{
    if (u->failed)
        return MP3UP_BAD;
    uint32_t head_have = u->seen < 10 ? u->seen : 10;
    u->seen += n;
    if (!u->head_done) {
        while (n > 0 && head_have < 10) {
            u->id3_head[head_have++] = *p++;
            n--;
        }
        if (head_have < 10)
            return MP3UP_OK;
        u->head_done = true;
        uint32_t tag = mp3_id3v2_len(u->id3_head);
        if (tag > 0)
            u->skip_left = tag - 10;
        else
            probe_add(u, u->id3_head, 10);
    }
    if (u->skip_left > 0) {
        uint32_t d = n < u->skip_left ? n : u->skip_left;
        u->skip_left -= d;
        p += d;
        n -= d;
    }
    while (n > 0 && !u->probe_done) {
        uint32_t room = MP3UP_PROBE - u->probe_len;
        uint32_t c = n < room ? n : room;
        probe_add(u, p, c);
        p += c;
        n -= c;
        if (u->probe_len == MP3UP_PROBE) {
            mp3up_rc_t rc = probe_check(u);
            if (rc != MP3UP_OK)
                return rc;
        }
    }
    return n > 0 ? emit(u, p, n) : MP3UP_OK;
}

mp3up_rc_t mp3up_finish(mp3up_t *u)
{
    if (u->failed)
        return MP3UP_BAD;
    if (!u->head_done) {
        /* fewer than 10 bytes in total: an ID3 start is truncated, anything else is probed as is */
        if (u->seen >= 3 && memcmp(u->id3_head, "ID3", 3) == 0) {
            u->failed = true;
            return MP3UP_BAD;
        }
        probe_add(u, u->id3_head, u->seen);
        u->head_done = true;
    }
    if (u->skip_left > 0) {
        u->failed = true;
        return MP3UP_BAD;
    }
    if (!u->probe_done)
        return probe_check(u);
    return MP3UP_OK;
}

void mp3up_meta(const mp3up_t *u, uint16_t *kbps, uint32_t *rate_hz, uint32_t *dur_ms)
{
    uint32_t dur = mp3_duration_ms(&u->first, u->xing_frames, u->stored);
    if (u->xing_frames > 0 && dur > 0)
        *kbps = (uint16_t)((uint64_t)u->stored * 8u / dur);
    else
        *kbps = u->first.kbps;
    *rate_hz = u->first.rate_hz;
    *dur_ms = dur;
}

/* ---- station files ---- */

static char lower_c(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool ends_ci(const char *s, size_t n, const char *suf)
{
    size_t k = strlen(suf);
    if (n < k)
        return false;
    for (size_t i = 0; i < k; i++)
        if (lower_c(s[n - k + i]) != suf[i])
            return false;
    return true;
}

bool mp3up_is_playlist_name(const char *name)
{
    if (!name)
        return false;
    size_t n = strlen(name);
    return ends_ci(name, n, ".m3u") || ends_ci(name, n, ".m3u8") || ends_ci(name, n, ".pls");
}

void mp3pl_init(mp3pl_t *f, bool pls, int (*out)(void *ctx, const uint8_t *p, uint32_t n), void *ctx)
{
    *f = (mp3pl_t){0};
    f->out = out;
    f->ctx = ctx;
    f->pls = pls;
}

static bool starts_ci(const char *s, size_t n, const char *pre)
{
    size_t k = strlen(pre);
    if (n < k)
        return false;
    for (size_t i = 0; i < k; i++)
        if (lower_c(s[i]) != pre[i])
            return false;
    return true;
}

static bool is_url(const char *s, size_t n)
{
    return starts_ci(s, n, "http://") || starts_ci(s, n, "https://");
}

/* Checks the kept start of a line (leading blanks already dropped): offset of the URL, -1 if no URL line */
static int url_at(const mp3pl_t *f)
{
    const char *s = f->line;
    size_t n = f->line_len;
    if (!f->pls)
        return is_url(s, n) ? 0 : -1;
    if (!starts_ci(s, n, "file1"))
        return -1;
    size_t k = 5;
    while (k < n && s[k] == ' ')
        k++;
    if (k >= n || s[k] != '=')
        return -1;
    k++;
    while (k < n && (s[k] == ' ' || s[k] == '\t'))
        k++;
    return is_url(s + k, n - k) ? (int)k : -1;
}

/* End of a line: a URL line counts as found, one with a URL over MP3PL_URL_MAX bytes fails the check */
static void line_end(mp3pl_t *f)
{
    int k = url_at(f);
    if (k >= 0) {
        if ((uint32_t)(f->line_total - f->trail) - (uint32_t)k > MP3PL_URL_MAX)
            f->failed = true;
        else
            f->found = true;
    }
    f->line_len = 0;
    f->line_total = 0;
    f->trail = 0;
}

mp3up_rc_t mp3pl_feed(mp3pl_t *f, const uint8_t *p, uint32_t n)
{
    if (f->failed)
        return MP3UP_BAD;
    if (n > MP3PL_MAX - f->seen) {
        f->failed = true;
        return MP3UP_BAD;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t at = f->seen + i;
        char c = (char)p[i];
        if (at < 3 && p[i] == (uint8_t)"\xEF\xBB\xBF"[at] && f->line_len == 0)
            continue;   /* UTF-8 BOM */
        if (c == '\n') {
            line_end(f);
        } else if (f->line_len == 0 && (c == ' ' || c == '\t' || c == '\r')) {
            /* leading blank */
        } else {
            if (f->line_len < MP3PL_LINE)
                f->line[f->line_len++] = c;
            f->line_total++;
            f->trail = (c == ' ' || c == '\t' || c == '\r') ? (uint16_t)(f->trail + 1u) : 0u;
        }
    }
    f->seen += n;
    if (f->failed)
        return MP3UP_BAD;
    if (n > 0 && f->out(f->ctx, p, n) != 0) {
        f->failed = true;
        return MP3UP_SINK;
    }
    return MP3UP_OK;
}

mp3up_rc_t mp3pl_finish(mp3pl_t *f)
{
    if (f->failed)
        return MP3UP_BAD;
    line_end(f);   /* last line without a newline */
    if (f->failed)
        return MP3UP_BAD;
    if (!f->found) {
        f->failed = true;
        return MP3UP_BAD;
    }
    return MP3UP_OK;
}
