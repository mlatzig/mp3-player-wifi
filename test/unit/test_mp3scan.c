#include <string.h>

#include "mp3pw/mp3scan.h"
#include "test_suites.h"
#include "unity.h"

/* version: 1, 2, 25 */
static bool make_hdr(uint8_t h[4], int version, int kbps, int rate, bool mono, bool pad)
{
    static const uint16_t br1[14] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    static const uint16_t br2[14] = {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    static const uint32_t r1[3] = {44100, 48000, 32000};
    static const uint32_t r2[3] = {22050, 24000, 16000};
    static const uint32_t r25[3] = {11025, 12000, 8000};
    int bi = -1, ri = -1;
    for (int i = 0; i < 14; i++)
        if ((version == 1 ? br1[i] : br2[i]) == kbps)
            bi = i + 1;
    for (int i = 0; i < 3; i++)
        if ((version == 1 ? r1[i] : version == 2 ? r2[i] : r25[i]) == (uint32_t)rate)
            ri = i;
    if (bi < 0 || ri < 0)
        return false;
    int vb = version == 1 ? 3 : version == 2 ? 2 : 0;
    h[0] = 0xFF;
    h[1] = (uint8_t)(0xE0 | (vb << 3) | (1 << 1) | 1);
    h[2] = (uint8_t)((bi << 4) | (ri << 2) | (pad ? 2 : 0));
    h[3] = mono ? 0xC0 : 0x00;
    return true;
}

/* writes count frames of zero payload, returns total bytes */
static uint32_t make_frames(uint8_t *buf, int version, int kbps, int rate, bool mono, int count)
{
    uint32_t pos = 0;
    for (int i = 0; i < count; i++) {
        uint8_t h[4];
        mp3_hdr_t p;
        TEST_ASSERT_TRUE(make_hdr(h, version, kbps, rate, mono, false));
        TEST_ASSERT_TRUE(mp3_parse(h, &p));
        memset(buf + pos, 0, p.frame_len);
        memcpy(buf + pos, h, 4);
        pos += p.frame_len;
    }
    return pos;
}

static uint8_t big[40000];

void test_parse_mpeg1_128k_44k(void)
{
    uint8_t h[4];
    mp3_hdr_t p;
    make_hdr(h, 1, 128, 44100, false, false);
    TEST_ASSERT_TRUE(mp3_parse(h, &p));
    TEST_ASSERT_EQUAL(1, p.version);
    TEST_ASSERT_EQUAL(128, p.kbps);
    TEST_ASSERT_EQUAL(44100, p.rate_hz);
    TEST_ASSERT_EQUAL(2, p.channels);
    TEST_ASSERT_EQUAL(1152, p.samples);
    TEST_ASSERT_EQUAL(417, p.frame_len);
}

void test_parse_mpeg2_32k_22k_mono(void)
{
    uint8_t h[4];
    mp3_hdr_t p;
    make_hdr(h, 2, 32, 22050, true, false);
    TEST_ASSERT_TRUE(mp3_parse(h, &p));
    TEST_ASSERT_EQUAL(2, p.version);
    TEST_ASSERT_EQUAL(1, p.channels);
    TEST_ASSERT_EQUAL(576, p.samples);
    TEST_ASSERT_EQUAL(104, p.frame_len);   /* 72000*32/22050 */
}

void test_parse_mpeg25_8k(void)
{
    uint8_t h[4];
    mp3_hdr_t p;
    make_hdr(h, 25, 8, 8000, false, false);
    TEST_ASSERT_TRUE(mp3_parse(h, &p));
    TEST_ASSERT_EQUAL(25, p.version);
    TEST_ASSERT_EQUAL(8, p.kbps);
    TEST_ASSERT_EQUAL(8000, p.rate_hz);
    TEST_ASSERT_EQUAL(576, p.samples);
    TEST_ASSERT_EQUAL(72, p.frame_len);
}

void test_parse_rejects_layer2_and_bad_index(void)
{
    uint8_t h[4];
    mp3_hdr_t p;
    make_hdr(h, 1, 128, 44100, false, false);
    h[1] = (uint8_t)((h[1] & ~0x06) | (2 << 1));   /* Layer II */
    TEST_ASSERT_FALSE(mp3_parse(h, &p));
    make_hdr(h, 1, 128, 44100, false, false);
    h[2] &= 0x0F;                                   /* bitrate index 0 (free) */
    TEST_ASSERT_FALSE(mp3_parse(h, &p));
    make_hdr(h, 1, 128, 44100, false, false);
    h[2] |= 0xF0;                                   /* bitrate index 15 */
    TEST_ASSERT_FALSE(mp3_parse(h, &p));
    make_hdr(h, 1, 128, 44100, false, false);
    h[2] |= 0x0C;                                   /* rate index 3 */
    TEST_ASSERT_FALSE(mp3_parse(h, &p));
    make_hdr(h, 1, 128, 44100, false, false);
    h[1] = (uint8_t)((h[1] & ~0x18) | (1 << 3));   /* reserved version */
    TEST_ASSERT_FALSE(mp3_parse(h, &p));
    make_hdr(h, 1, 128, 44100, false, false);
    h[1] &= 0xDF;                                   /* broken sync */
    TEST_ASSERT_FALSE(mp3_parse(h, &p));
}

void test_frame_len_with_padding(void)
{
    uint8_t h[4];
    mp3_hdr_t p;
    make_hdr(h, 1, 128, 44100, false, true);
    TEST_ASSERT_TRUE(mp3_parse(h, &p));
    TEST_ASSERT_EQUAL(418, p.frame_len);
}

void test_find_frame_skips_garbage_and_needs_second_header(void)
{
    uint8_t h[4];
    uint32_t n;
    memset(big, 0x11, 100);
    /* a lone fake header in the garbage (no valid follower) must be skipped */
    make_hdr(h, 1, 128, 44100, false, false);
    memcpy(big + 20, h, 4);
    n = make_frames(big + 100, 1, 128, 44100, false, 5);
    TEST_ASSERT_EQUAL(100, mp3_find_frame(big, 100 + n));
    TEST_ASSERT_EQUAL(-1, mp3_find_frame(big, 100));
    /* follower with a different rate does not count */
    memset(big, 0, 1000);
    make_hdr(h, 1, 128, 44100, false, false);
    memcpy(big + 0, h, 4);
    make_hdr(h, 1, 128, 48000, false, false);
    memcpy(big + 417, h, 4);
    memset(big + 417 + 4, 0x11, 600);
    TEST_ASSERT_EQUAL(-1, mp3_find_frame(big, 1000));
}

void test_find_frame_last_frame(void)
{
    uint32_t n = make_frames(big + 50, 1, 128, 44100, false, 1);
    memset(big, 0x22, 50);
    TEST_ASSERT_EQUAL(50, mp3_find_frame(big, 50 + n));
    TEST_ASSERT_EQUAL(-1, mp3_find_frame(big, 50 + n - 1));
}

void test_id3v2_len_synchsafe_and_footer(void)
{
    uint8_t h[10] = {'I', 'D', '3', 4, 0, 0, 0, 0, 0x02, 0x01};
    TEST_ASSERT_EQUAL(10 + 257, mp3_id3v2_len(h));
    h[5] = 0x10;
    TEST_ASSERT_EQUAL(10 + 257 + 10, mp3_id3v2_len(h));
    h[0] = 'X';
    TEST_ASSERT_EQUAL(0, mp3_id3v2_len(h));
}

static void put_xing(uint8_t *f, const mp3_hdr_t *h, uint32_t frames, const char *tag)
{
    uint32_t off = 4 + (h->version == 1 ? (h->channels == 1 ? 17 : 32) : (h->channels == 1 ? 9 : 17));
    memcpy(f + off, tag, 4);
    f[off + 4] = f[off + 5] = f[off + 6] = 0;
    f[off + 7] = 1;
    f[off + 8] = (uint8_t)(frames >> 24);
    f[off + 9] = (uint8_t)(frames >> 16);
    f[off + 10] = (uint8_t)(frames >> 8);
    f[off + 11] = (uint8_t)frames;
}

void test_xing_frames_mpeg1_stereo_and_mpeg2_mono(void)
{
    mp3_hdr_t p;
    uint32_t n = make_frames(big, 1, 128, 44100, false, 1);
    mp3_parse(big, &p);
    TEST_ASSERT_EQUAL(0, mp3_xing_frames(big, n, &p));
    put_xing(big, &p, 1234, "Xing");
    TEST_ASSERT_EQUAL(1234, mp3_xing_frames(big, n, &p));
    put_xing(big, &p, 99, "Info");
    TEST_ASSERT_EQUAL(99, mp3_xing_frames(big, n, &p));
    n = make_frames(big, 2, 32, 22050, true, 1);
    mp3_parse(big, &p);
    put_xing(big, &p, 777, "Xing");
    TEST_ASSERT_EQUAL(777, mp3_xing_frames(big, n, &p));
    TEST_ASSERT_EQUAL(0, mp3_xing_frames(big, 20, &p));   /* too short */
}

void test_duration_cbr_and_xing(void)
{
    mp3_hdr_t p;
    uint8_t h[4];
    make_hdr(h, 1, 128, 44100, false, false);
    mp3_parse(h, &p);
    TEST_ASSERT_EQUAL(1000, mp3_duration_ms(&p, 0, 16000));        /* 128 kbit/s = 16000 B/s */
    TEST_ASSERT_EQUAL(26122, mp3_duration_ms(&p, 1000, 123456));   /* 1000*1152*1000/44100 */
    TEST_ASSERT_EQUAL_UINT32(250000000u, mp3_duration_ms(&p, 0, 4000000000u));   /* 64-bit intermediate */
}

typedef struct {
    uint8_t data[40000];
    uint32_t len;
    int fail_after;   /* calls before failing; <0 never */
    int calls;
} sink_t;

static int sink_out(void *ctx, const uint8_t *p, uint32_t n)
{
    sink_t *s = ctx;
    if (s->fail_after >= 0 && s->calls++ >= s->fail_after)
        return -1;
    memcpy(s->data + s->len, p, n);
    s->len += n;
    return 0;
}

static sink_t sink;

static void feed_pieces(mp3up_t *u, const uint8_t *d, uint32_t len, mp3up_rc_t expect)
{
    static const uint32_t steps[3] = {1, 7, 1460};
    uint32_t pos = 0, i = 0;
    while (pos < len) {
        uint32_t n = steps[i++ % 3];
        if (n > len - pos)
            n = len - pos;
        TEST_ASSERT_EQUAL(expect, mp3up_feed(u, d + pos, n));
        pos += n;
    }
}

void test_upload_strips_id3_in_pieces(void)
{
    static uint8_t body[40000];
    mp3up_t u;
    uint32_t n;
    memset(&sink, 0, sizeof sink);
    sink.fail_after = -1;
    memset(body, 0xAA, 3000);
    memcpy(body, "ID3\x03\x00\x00", 6);
    body[6] = 0;
    body[7] = 0;
    body[8] = (uint8_t)(2990 >> 7);
    body[9] = (uint8_t)(2990 & 0x7F);
    n = make_frames(body + 3000, 1, 128, 44100, false, 50);
    mp3up_init(&u, sink_out, &sink);
    feed_pieces(&u, body, 3000 + n, MP3UP_OK);
    TEST_ASSERT_EQUAL(MP3UP_OK, mp3up_finish(&u));
    TEST_ASSERT_EQUAL(n, sink.len);
    TEST_ASSERT_EQUAL_MEMORY(body + 3000, sink.data, n);
    TEST_ASSERT_EQUAL(n, u.stored);
}

void test_upload_rejects_non_mp3(void)
{
    mp3up_t u;
    static uint8_t junk[5000];
    memset(&sink, 0, sizeof sink);
    sink.fail_after = -1;
    memset(junk, 0x41, sizeof junk);
    mp3up_init(&u, sink_out, &sink);
    mp3up_rc_t rc = MP3UP_OK;
    for (uint32_t pos = 0; pos < sizeof junk && rc == MP3UP_OK; pos += 1000)
        rc = mp3up_feed(&u, junk + pos, 1000);
    TEST_ASSERT_EQUAL(MP3UP_BAD, rc);
    TEST_ASSERT_EQUAL(0, sink.len);
    /* short non-mp3 caught at finish */
    mp3up_init(&u, sink_out, &sink);
    TEST_ASSERT_EQUAL(MP3UP_OK, mp3up_feed(&u, junk, 100));
    TEST_ASSERT_EQUAL(MP3UP_BAD, mp3up_finish(&u));
    /* truncated ID3 tag */
    mp3up_init(&u, sink_out, &sink);
    memcpy(junk, "ID3\x03\x00\x00\x00\x00\x10\x00", 10);
    TEST_ASSERT_EQUAL(MP3UP_OK, mp3up_feed(&u, junk, 200));
    TEST_ASSERT_EQUAL(MP3UP_BAD, mp3up_finish(&u));
}

void test_upload_short_file_finish(void)
{
    mp3up_t u;
    static uint8_t b[2000];
    uint32_t n = make_frames(b + 30, 1, 128, 44100, false, 3);
    memset(b, 0x33, 30);
    memset(&sink, 0, sizeof sink);
    sink.fail_after = -1;
    mp3up_init(&u, sink_out, &sink);
    TEST_ASSERT_EQUAL(MP3UP_OK, mp3up_feed(&u, b, 30 + n));
    TEST_ASSERT_EQUAL(0, sink.len);   /* still probing */
    TEST_ASSERT_EQUAL(MP3UP_OK, mp3up_finish(&u));
    TEST_ASSERT_EQUAL(n, sink.len);
    TEST_ASSERT_EQUAL_MEMORY(b + 30, sink.data, n);
}

void test_upload_sink_error(void)
{
    mp3up_t u;
    static uint8_t b[6000];
    uint32_t n = make_frames(b, 1, 128, 44100, false, 14);
    memset(&sink, 0, sizeof sink);
    sink.fail_after = 0;
    mp3up_init(&u, sink_out, &sink);
    mp3up_rc_t rc = mp3up_feed(&u, b, n);
    if (rc == MP3UP_OK)
        rc = mp3up_finish(&u);
    TEST_ASSERT_EQUAL(MP3UP_SINK, rc);
}

void test_upload_meta_cbr(void)
{
    mp3up_t u;
    static uint8_t b[20000];
    uint16_t kbps;
    uint32_t rate, dur;
    uint32_t n = make_frames(b, 1, 128, 44100, false, 40);
    memset(&sink, 0, sizeof sink);
    sink.fail_after = -1;
    mp3up_init(&u, sink_out, &sink);
    feed_pieces(&u, b, n, MP3UP_OK);
    TEST_ASSERT_EQUAL(MP3UP_OK, mp3up_finish(&u));
    mp3up_meta(&u, &kbps, &rate, &dur);
    TEST_ASSERT_EQUAL(128, kbps);
    TEST_ASSERT_EQUAL(44100, rate);
    TEST_ASSERT_EQUAL(n * 8 / 128, dur);
}

static void test_playlist_name(void)
{
    TEST_ASSERT_TRUE(mp3up_is_playlist_name("radio.m3u"));
    TEST_ASSERT_TRUE(mp3up_is_playlist_name("Radio.M3U8"));
    TEST_ASSERT_TRUE(mp3up_is_playlist_name("x.PlS"));
    TEST_ASSERT_TRUE(mp3up_is_playlist_name(".m3u"));
    TEST_ASSERT_FALSE(mp3up_is_playlist_name("book.mp3"));
    TEST_ASSERT_FALSE(mp3up_is_playlist_name("m3u"));
    TEST_ASSERT_FALSE(mp3up_is_playlist_name("a.m3u.mp3"));
    TEST_ASSERT_FALSE(mp3up_is_playlist_name("a.m3"));
    TEST_ASSERT_FALSE(mp3up_is_playlist_name(""));
    TEST_ASSERT_FALSE(mp3up_is_playlist_name(NULL));
}

/* Feeds s in pieces of 1, 7, ... bytes; returns the finish result (or the first feed error) */
static mp3up_rc_t pl_check(const char *s, uint32_t n, bool pls)
{
    static const uint32_t steps[3] = {1, 7, 1460};
    mp3pl_t f;
    memset(&sink, 0, sizeof sink);
    sink.fail_after = -1;
    mp3pl_init(&f, pls, sink_out, &sink);
    uint32_t pos = 0, i = 0;
    while (pos < n) {
        uint32_t c = steps[i++ % 3];
        if (c > n - pos)
            c = n - pos;
        mp3up_rc_t rc = mp3pl_feed(&f, (const uint8_t *)s + pos, c);
        if (rc != MP3UP_OK)
            return rc;
        pos += c;
    }
    return mp3pl_finish(&f);
}

static void test_playlist_sink_accepts(void)
{
    static const char m3u[] = "#EXTM3U\r\n#EXTINF:-1,Radio\r\nhttp://radio.example/stream\r\n";
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(m3u, sizeof m3u - 1, false));
    TEST_ASSERT_EQUAL(sizeof m3u - 1, sink.len);
    TEST_ASSERT_EQUAL_MEMORY(m3u, sink.data, sizeof m3u - 1);   /* stored unchanged */

    static const char bom[] = "\xEF\xBB\xBF  HTTPS://x.y/z";   /* BOM, blanks, no final newline, https */
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(bom, sizeof bom - 1, false));
    TEST_ASSERT_EQUAL_MEMORY(bom, sink.data, sizeof bom - 1);

    static const char one[] = "http://a/b\n";
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(one, sizeof one - 1, false));

    static const char pls[] = "[playlist]\nNumberOfEntries=1\nFile1 = http://p.q:8000/x\nTitle1=X\n";
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(pls, sizeof pls - 1, true));
    TEST_ASSERT_EQUAL(sizeof pls - 1, sink.len);
}

static void test_playlist_sink_rejects(void)
{
    static const char none[] = "#EXTM3U\n#EXTINF:-1,Radio\nradio.example/stream\n";
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(none, sizeof none - 1, false));
    static const char comment[] = "# http://in.a/comment\n";
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(comment, sizeof comment - 1, false));
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check("", 0, false));
    /* m3u rules: File1= is not a URL line; pls rules: a bare URL line is not File1= */
    static const char pls[] = "[playlist]\nFile1=http://p.q/x\n";
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(pls, sizeof pls - 1, false));
    static const char bare[] = "http://p.q/x\n";
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(bare, sizeof bare - 1, true));
    static const char mp3[] = "\xFF\xFB\x94\x00http://a/b";
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(mp3, sizeof mp3 - 1, false));
    /* over MP3PL_MAX (2 KB), even with a URL in front */
    static char big[MP3PL_MAX + 2];
    memset(big, ' ', sizeof big);
    memcpy(big, "http://a/b\n", 11);
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(big, MP3PL_MAX, false));
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(big, MP3PL_MAX + 1, false));
}

static void test_playlist_url_too_long(void)
{
    static char m3u[600];
    /* URL of exactly MP3PL_URL_MAX bytes (+ CRLF) is fine */
    int n = snprintf(m3u, sizeof m3u, "#EXTM3U\nhttp://cdn.example/s?t=");
    memset(m3u + n, 'k', MP3PL_URL_MAX - (size_t)(n - 8));
    n = 8 + (int)MP3PL_URL_MAX;
    memcpy(m3u + n, "\r\n", 3);
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(m3u, (uint32_t)n + 2, false));
    /* one byte more: BAD (also without a final newline) */
    m3u[n] = 'k';
    memcpy(m3u + n + 1, "\n", 2);
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(m3u, (uint32_t)n + 2, false));
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(m3u, (uint32_t)n + 1, false));
    /* pls: the URL after "File1=" counts */
    static char pls[600];
    n = snprintf(pls, sizeof pls, "[playlist]\nFile1 = http://");
    int u0 = n - 7;
    memset(pls + n, 'p', MP3PL_URL_MAX - 7);
    n = u0 + (int)MP3PL_URL_MAX;
    memcpy(pls + n, "\n", 2);
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(pls, (uint32_t)n + 1, true));
    pls[n] = 'p';
    memcpy(pls + n + 1, "\n", 2);
    TEST_ASSERT_EQUAL(MP3UP_BAD, pl_check(pls, (uint32_t)n + 2, true));
    /* a long comment line is fine */
    static char cm[600];
    cm[0] = '#';
    memset(cm + 1, 'c', 400);
    memcpy(cm + 401, "\nhttp://a/b\n", 13);
    TEST_ASSERT_EQUAL(MP3UP_OK, pl_check(cm, 401 + 12, false));
}

static void test_playlist_sink_error(void)
{
    mp3pl_t f;
    memset(&sink, 0, sizeof sink);
    sink.fail_after = 0;
    mp3pl_init(&f, false, sink_out, &sink);
    TEST_ASSERT_EQUAL(MP3UP_SINK, mp3pl_feed(&f, (const uint8_t *)"http://a/b", 10));
    TEST_ASSERT_EQUAL(MP3UP_BAD, mp3pl_finish(&f));
}

void run_mp3scan_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_parse_mpeg1_128k_44k);
    RUN_TEST(test_parse_mpeg2_32k_22k_mono);
    RUN_TEST(test_parse_mpeg25_8k);
    RUN_TEST(test_parse_rejects_layer2_and_bad_index);
    RUN_TEST(test_frame_len_with_padding);
    RUN_TEST(test_find_frame_skips_garbage_and_needs_second_header);
    RUN_TEST(test_find_frame_last_frame);
    RUN_TEST(test_id3v2_len_synchsafe_and_footer);
    RUN_TEST(test_xing_frames_mpeg1_stereo_and_mpeg2_mono);
    RUN_TEST(test_duration_cbr_and_xing);
    RUN_TEST(test_upload_strips_id3_in_pieces);
    RUN_TEST(test_upload_rejects_non_mp3);
    RUN_TEST(test_upload_short_file_finish);
    RUN_TEST(test_upload_sink_error);
    RUN_TEST(test_upload_meta_cbr);
    RUN_TEST(test_playlist_name);
    RUN_TEST(test_playlist_sink_accepts);
    RUN_TEST(test_playlist_sink_rejects);
    RUN_TEST(test_playlist_url_too_long);
    RUN_TEST(test_playlist_sink_error);
}
