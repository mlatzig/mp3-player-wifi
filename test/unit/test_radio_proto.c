#include <stdio.h>
#include <string.h>

#include "mp3pw/radio_proto.h"
#include "test_suites.h"
#include "unity.h"

static void test_url(void)
{
    rp_url_t u;
    TEST_ASSERT_EQUAL_INT(RP_URL_OK, rp_parse_url("http://icecast.ndr.de:8000/ndr/stream.mp3?x=1", &u));
    TEST_ASSERT_EQUAL_STRING("icecast.ndr.de", u.host);
    TEST_ASSERT_EQUAL_UINT16(8000, u.port);
    TEST_ASSERT_EQUAL_STRING("/ndr/stream.mp3?x=1", u.path);
    TEST_ASSERT_EQUAL_INT(RP_URL_OK, rp_parse_url("HTTP://192.168.1.10", &u));
    TEST_ASSERT_EQUAL_STRING("192.168.1.10", u.host);
    TEST_ASSERT_EQUAL_UINT16(80, u.port);
    TEST_ASSERT_EQUAL_STRING("/", u.path);
    TEST_ASSERT_EQUAL_INT(RP_URL_OK, rp_parse_url("http://h:81", &u));
    TEST_ASSERT_EQUAL_UINT16(81, u.port);
    TEST_ASSERT_EQUAL_STRING("/", u.path);
    TEST_ASSERT_FALSE(u.tls);
    TEST_ASSERT_EQUAL_INT(RP_URL_OK, rp_parse_url("HTTPS://secure.example/x", &u));
    TEST_ASSERT_TRUE(u.tls);
    TEST_ASSERT_EQUAL_STRING("secure.example", u.host);
    TEST_ASSERT_EQUAL_UINT16(443, u.port);
    TEST_ASSERT_EQUAL_STRING("/x", u.path);
    TEST_ASSERT_EQUAL_INT(RP_URL_OK, rp_parse_url("https://h:8443", &u));
    TEST_ASSERT_EQUAL_UINT16(8443, u.port);
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("https://", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("ftp://x/", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http:///x", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h:/x", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h:0/x", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h:70000/x", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h:8a/x", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("nonsense", &u));
    char longhost[100] = "http://";
    memset(longhost + 7, 'a', 80);
    longhost[87] = 0;
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url(longhost, &u));
    char longpath[600] = "http://h/";
    memset(longpath + 9, 'p', 478);   /* path "/" + 478 = 479 bytes fits */
    longpath[487] = 0;
    TEST_ASSERT_EQUAL_INT(RP_URL_OK, rp_parse_url(longpath, &u));
    TEST_ASSERT_EQUAL_UINT32(479, strlen(u.path));
    memset(longpath + 9, 'p', 479);
    longpath[488] = 0;
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url(longpath, &u));
}

static bool pl(const char *s, bool pls, char *out, uint32_t n)
{
    return rp_playlist_url(s, (uint32_t)strlen(s), pls, out, n);
}

static void test_playlist(void)
{
    char o[100];
    TEST_ASSERT_TRUE(pl("\xEF\xBB\xBF#EXTM3U\r\n# comment\r\n\r\nhttp://a.example/s.mp3\r\nhttp://b/\r\n", false, o,
                        sizeof o));
    TEST_ASSERT_EQUAL_STRING("http://a.example/s.mp3", o);
    TEST_ASSERT_TRUE(pl("http://only/line", false, o, sizeof o));
    TEST_ASSERT_EQUAL_STRING("http://only/line", o);
    TEST_ASSERT_FALSE(pl("#EXTM3U\n#nothing\nrelative.mp3\n", false, o, sizeof o));
    TEST_ASSERT_FALSE(pl("", false, o, sizeof o));
    TEST_ASSERT_FALSE(pl("http://too/long/for/the/buffer", false, o, 10));
    TEST_ASSERT_TRUE(pl("[playlist]\r\nNumberOfEntries=2\r\nTitle1=x\r\nfile1=http://p.example:80/live\r\n"
                        "File2=http://q/\r\nLength1=-1\r\n", true, o, sizeof o));
    TEST_ASSERT_EQUAL_STRING("http://p.example:80/live", o);
    TEST_ASSERT_FALSE(pl("[playlist]\nFile2=http://q/\n", true, o, sizeof o));
    TEST_ASSERT_TRUE(pl("[playlist]\nFile1 = http://sp/\n", true, o, sizeof o));
    TEST_ASSERT_EQUAL_STRING("http://sp/", o);
}

static const char head200[] =
    "HTTP/1.0 200 OK\r\nContent-Type: Audio/MPEG; charset=x\r\nicy-metaint:16000\r\nICY-NAME: Radio Test\r\n"
    "icy-br:128\r\nServer: Icecast\r\n\r\nBODY";

static void test_head_one_byte(void)
{
    rp_head_rx_t r;
    rp_head_init(&r);
    size_t n = strlen(head200) - 4;   /* without BODY */
    rp_head_state_t st = RP_HEAD_MORE;
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(RP_HEAD_MORE, st);
        st = rp_head_feed(&r, (const uint8_t *)head200 + i, 1);
    }
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, st);
    TEST_ASSERT_EQUAL_UINT32(1, r.consumed);
    TEST_ASSERT_EQUAL_INT(200, r.h.status);
    TEST_ASSERT_EQUAL_STRING("audio/mpeg", r.h.content_type);
    TEST_ASSERT_EQUAL_UINT32(16000, r.h.metaint);
    TEST_ASSERT_EQUAL_STRING("Radio Test", r.h.name);
    TEST_ASSERT_EQUAL_UINT16(128, r.h.kbps);
}

static void test_head_with_body(void)
{
    rp_head_rx_t r;
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)head200, (uint32_t)strlen(head200)));
    TEST_ASSERT_EQUAL_UINT32(strlen(head200) - 4, r.consumed);
    TEST_ASSERT_EQUAL_STRING("BODY", head200 + r.consumed);
    /* split in the middle */
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_MORE, rp_head_feed(&r, (const uint8_t *)head200, 30));
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE,
                          rp_head_feed(&r, (const uint8_t *)head200 + 30, (uint32_t)strlen(head200) - 30));
    TEST_ASSERT_EQUAL_UINT32(strlen(head200) - 4 - 30, r.consumed);
}

static void test_head_icy_and_redirect(void)
{
    rp_head_rx_t r;
    const char *icy = "ICY 200 OK\r\nicy-name:N\r\n\r\n";
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)icy, (uint32_t)strlen(icy)));
    TEST_ASSERT_EQUAL_INT(200, r.h.status);
    TEST_ASSERT_EQUAL_UINT32(0, r.h.metaint);
    TEST_ASSERT_EQUAL_UINT16(0, r.h.kbps);
    const char *red = "HTTP/1.1 302 Found\r\nLocation: http://x.example/s\r\n\r\n";
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)red, (uint32_t)strlen(red)));
    TEST_ASSERT_EQUAL_INT(302, r.h.status);
    TEST_ASSERT_EQUAL_STRING("http://x.example/s", r.h.location);
    const char *rel = "HTTP/1.1 301 Moved\r\nlocation: /new/path\r\n\r\n";
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)rel, (uint32_t)strlen(rel)));
    TEST_ASSERT_EQUAL_STRING("/new/path", r.h.location);
}

static void test_head_bad(void)
{
    rp_head_rx_t r;
    const char *bad = "SSH-2.0-OpenSSH\r\n\r\n";
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_BAD, rp_head_feed(&r, (const uint8_t *)bad, (uint32_t)strlen(bad)));
    TEST_ASSERT_EQUAL_INT(RP_HEAD_BAD, rp_head_feed(&r, (const uint8_t *)"x", 1));
    /* a header line longer than the buffer is BAD, never parsed cut */
    uint8_t big[800];
    memset(big, 'a', sizeof big);
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_MORE, rp_head_feed(&r, (const uint8_t *)"HTTP/1.0 200 OK\r\nSet-Cookie: ", 29));
    TEST_ASSERT_EQUAL_INT(RP_HEAD_MORE, rp_head_feed(&r, big, sizeof big));
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)"\r\n\r\n", 4));
    /* over-long lines of headers we use are BAD */
    static const char *const used[] = { "Location: ", "Content-Type: ", "icy-metaint: ", "icy-br: " };
    for (unsigned i = 0; i < 4; i++) {
        rp_head_init(&r);
        rp_head_feed(&r, (const uint8_t *)"HTTP/1.0 200 OK\r\n", 17);
        rp_head_feed(&r, (const uint8_t *)used[i], (uint32_t)strlen(used[i]));
        rp_head_feed(&r, big, 700);
        TEST_ASSERT_EQUAL_INT(RP_HEAD_BAD, rp_head_feed(&r, (const uint8_t *)"\r\n", 2));
    }
    /* over-long status line is BAD */
    rp_head_init(&r);
    rp_head_feed(&r, (const uint8_t *)"HTTP/1.0 200 ", 13);
    rp_head_feed(&r, big, 700);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_BAD, rp_head_feed(&r, (const uint8_t *)"\r\n", 2));
    /* 600-byte Set-Cookie between valid headers: other values intact */
    static uint8_t msg[900];
    int m = snprintf((char *)msg, sizeof msg, "HTTP/1.0 200 OK\r\nicy-br:96\r\nSet-Cookie: ");
    memset(msg + m, 'c', 600);
    m += 600;
    m += snprintf((char *)msg + m, sizeof msg - (size_t)m, "\r\nicy-metaint:8192\r\n\r\n");
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, msg, (uint32_t)m));
    TEST_ASSERT_EQUAL_UINT16(96, r.h.kbps);
    TEST_ASSERT_EQUAL_UINT32(8192, r.h.metaint);
}

static void test_head_limits(void)
{
    rp_head_rx_t r;
    uint8_t big[600];
    memset(big, 'x', sizeof big);
    /* exactly 511 bytes is fine */
    rp_head_init(&r);
    const char *h = "HTTP/1.0 302 F\r\nLocation: ";
    TEST_ASSERT_EQUAL_INT(RP_HEAD_MORE, rp_head_feed(&r, (const uint8_t *)h, (uint32_t)strlen(h)));
    TEST_ASSERT_EQUAL_INT(RP_HEAD_MORE, rp_head_feed(&r, big, 511));
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)"\r\n\r\n", 4));
    TEST_ASSERT_EQUAL_UINT32(511, strlen(r.h.location));
    /* 512 bytes -> BAD */
    rp_head_init(&r);
    rp_head_feed(&r, (const uint8_t *)h, (uint32_t)strlen(h));
    rp_head_feed(&r, big, 512);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_BAD, rp_head_feed(&r, (const uint8_t *)"\r\n\r\n", 4));
    /* icy-name cut at a UTF-8 boundary: 62 x 'a' + 2-byte char + more */
    char nm[200] = "HTTP/1.0 200 OK\r\nicy-name: ";
    size_t o = strlen(nm);
    memset(nm + o, 'a', 62);
    o += 62;
    nm[o++] = (char)0xC3;
    nm[o++] = (char)0xA4;
    nm[o++] = 'z';
    memcpy(nm + o, "\r\n\r\n", 5);
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)nm, (uint32_t)(o + 4)));
    TEST_ASSERT_EQUAL_UINT32(62, strlen(r.h.name));
    /* total head over 4 KB -> BAD */
    rp_head_init(&r);
    rp_head_feed(&r, (const uint8_t *)"HTTP/1.0 200 OK\r\n", 17);
    rp_head_state_t st = RP_HEAD_MORE;
    for (int i = 0; i < 100 && st == RP_HEAD_MORE; i++)
        st = rp_head_feed(&r, (const uint8_t *)"X-Pad: 0123456789012345678901234567890123456789\r\n", 50);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_BAD, st);
}

static void test_head_consumed_split(void)
{
    rp_head_rx_t r;
    const char *a = "HTTP/1.0 200 OK\r\nicy-br:64\r\n\r";
    rp_head_init(&r);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_MORE, rp_head_feed(&r, (const uint8_t *)a, (uint32_t)strlen(a)));
    TEST_ASSERT_EQUAL_UINT32(strlen(a), r.consumed);
    TEST_ASSERT_EQUAL_INT(RP_HEAD_DONE, rp_head_feed(&r, (const uint8_t *)"\nDATA", 5));
    TEST_ASSERT_EQUAL_UINT32(1, r.consumed);
    TEST_ASSERT_EQUAL_UINT16(64, r.h.kbps);
}

static void test_url_inject(void)
{
    rp_url_t u;
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h/a b", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h/a\r\nX: y", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h/a\x7f", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://h\x01/a", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_BAD, rp_parse_url("http://user@h/a", &u));
    TEST_ASSERT_EQUAL_INT(RP_URL_OK, rp_parse_url("http://h/a@b", &u));   /* '@' in the path is fine */
}

/* Builds a stream: metaint audio bytes, then a block each. Audio byte values are index based. */
static uint32_t build_stream(uint8_t *s, uint32_t metaint, const char *const *metas, int nmeta)
{
    uint32_t n = 0, a = 0;
    for (int m = 0; m < nmeta; m++) {
        for (uint32_t i = 0; i < metaint; i++)
            s[n++] = (uint8_t)(a++ * 7 + 1);
        size_t len = metas[m] ? strlen(metas[m]) : 0;
        uint8_t blocks = (uint8_t)((len + 15) / 16);
        s[n++] = blocks;
        memset(s + n, 0, (size_t)blocks * 16);
        if (len)
            memcpy(s + n, metas[m], len);
        n += (uint32_t)blocks * 16;
    }
    for (uint32_t i = 0; i < 10; i++)
        s[n++] = (uint8_t)(a++ * 7 + 1);
    return n;
}

static void run_icy(const uint8_t *stream, uint32_t n, uint32_t metaint, uint32_t chunk, uint8_t *audio,
                    uint32_t *audio_n, rp_icy_t *d)
{
    uint8_t buf[512];
    rp_icy_init(d, metaint);
    *audio_n = 0;
    for (uint32_t pos = 0; pos < n;) {
        uint32_t c = n - pos < chunk ? n - pos : chunk;
        memcpy(buf, stream + pos, c);
        uint32_t a = rp_icy_feed(d, buf, c);
        memcpy(audio + *audio_n, buf, a);
        *audio_n += a;
        pos += c;
    }
}

static void test_icy(void)
{
    static uint8_t stream[4096], audio[4096];
    {
        const char *m0[] = { "StreamTitle='Rock 'n' Roll';StreamUrl='';" };
        rp_icy_t d0;
        uint32_t a0;
        run_icy(stream, build_stream(stream, 100, m0, 1), 100, 5, audio, &a0, &d0);
        TEST_ASSERT_EQUAL_STRING("Rock 'n' Roll", d0.title);
    }
    const char *metas[] = { "StreamTitle='Rock 'n' Roll';StreamUrl='';", NULL, "StreamTitle='Zweiter\x01 Titel \xE4';" };
    uint32_t n = build_stream(stream, 100, metas, 3);
    static const uint32_t chunks[] = { 1, 2, 7, 16, 17, 100, 101, 333, 4096 };
    for (unsigned c = 0; c < sizeof chunks / sizeof chunks[0]; c++) {
        rp_icy_t d;
        uint32_t an;
        run_icy(stream, n, 100, chunks[c], audio, &an, &d);
        TEST_ASSERT_EQUAL_UINT32(310, an);
        for (uint32_t i = 0; i < an; i++)
            TEST_ASSERT_EQUAL_UINT8((uint8_t)(i * 7 + 1), audio[i]);
        TEST_ASSERT_EQUAL_STRING("Zweiter Titel \xC3\xA4", d.title);   /* Latin-1 a-umlaut -> UTF-8 */
        TEST_ASSERT_TRUE(d.title_new);
    }
}

static void test_icy_end_and_utf8(void)
{
    static uint8_t stream[2048], audio[2048];
    rp_icy_t d;
    uint32_t an;
    const char *m1[] = { "StreamTitle='A';StreamUrl='';" };
    uint32_t n = build_stream(stream, 20, m1, 1);
    run_icy(stream, n, 20, 1, audio, &an, &d);
    TEST_ASSERT_EQUAL_STRING("A", d.title);
    const char *m2[] = { "StreamTitle='Rock 'n' Roll';StreamUrl='http://x';" };
    n = build_stream(stream, 20, m2, 1);
    run_icy(stream, n, 20, 9, audio, &an, &d);
    TEST_ASSERT_EQUAL_STRING("Rock 'n' Roll", d.title);
    /* title with "'; " inside is not an end: only before a Key=' field or the block end */
    const char *m3[] = { "StreamTitle='a'; b';" };
    n = build_stream(stream, 20, m3, 1);
    run_icy(stream, n, 20, 9, audio, &an, &d);
    TEST_ASSERT_EQUAL_STRING("a'; b", d.title);
    /* 63-byte cut at a UTF-8 boundary: 62 x 'a' + a-umlaut (2 bytes) */
    char lm[200] = "StreamTitle='";
    memset(lm + 13, 'a', 62);
    lm[75] = (char)0xC3;
    lm[76] = (char)0xA4;
    strcpy(lm + 77, "';");
    const char *m4[] = { lm };
    n = build_stream(stream, 20, m4, 1);
    run_icy(stream, n, 20, 9, audio, &an, &d);
    TEST_ASSERT_EQUAL_UINT32(62, strlen(d.title));
}

static void icy_title(const char *meta, rp_icy_t *d)
{
    static uint8_t stream[2048], audio[2048];
    const char *m[] = { meta };
    uint32_t an;
    run_icy(stream, build_stream(stream, 20, m, 1), 20, 7, audio, &an, d);
}

static void test_icy_latin1_to_utf8(void)
{
    rp_icy_t d;
    icy_title("StreamTitle='Mot\xF6rhead - Ace';", &d);
    TEST_ASSERT_EQUAL_STRING("Mot\xC3\xB6rhead - Ace", d.title);
    icy_title("StreamTitle='Mot\xC3\xB6rhead \xE2\x82\xAC';", &d);   /* valid UTF-8 stays */
    TEST_ASSERT_EQUAL_STRING("Mot\xC3\xB6rhead \xE2\x82\xAC", d.title);
    /* converted title cut at a character boundary: 62 x 'a' + Latin-1 a-umlaut does not fit, 61 x 'a' + it does */
    char lm[120] = "StreamTitle='";
    memset(lm + 13, 'a', 62);
    strcpy(lm + 75, "\xE4';");
    icy_title(lm, &d);
    TEST_ASSERT_EQUAL_UINT32(62, strlen(d.title));
    memset(lm + 13, 'a', 61);
    strcpy(lm + 74, "\xE4';");
    icy_title(lm, &d);
    TEST_ASSERT_EQUAL_UINT32(63, strlen(d.title));
    TEST_ASSERT_EQUAL_UINT8(0xC3, (uint8_t)d.title[61]);
    TEST_ASSERT_EQUAL_UINT8(0xA4, (uint8_t)d.title[62]);
}

static void test_icy_title_and_zero(void)
{
    static uint8_t stream[2048], audio[2048];
    const char *metas[] = { "StreamTitle='Rock 'n' Roll';" };
    uint32_t n = build_stream(stream, 50, metas, 1);
    rp_icy_t d;
    uint32_t an;
    run_icy(stream, n, 50, 3, audio, &an, &d);
    TEST_ASSERT_EQUAL_STRING("Rock 'n' Roll", d.title);
    TEST_ASSERT_TRUE(d.title_new);
    /* only zero-length blocks: no title */
    const char *none[] = { NULL, NULL };
    n = build_stream(stream, 20, none, 2);
    run_icy(stream, n, 20, 5, audio, &an, &d);
    TEST_ASSERT_EQUAL_UINT32(50, an);
    TEST_ASSERT_FALSE(d.title_new);
    TEST_ASSERT_EQUAL_STRING("", d.title);
    /* metaint 0 = pass through */
    uint8_t raw[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    rp_icy_init(&d, 0);
    TEST_ASSERT_EQUAL_UINT32(10, rp_icy_feed(&d, raw, 10));
    TEST_ASSERT_EQUAL_UINT8(10, raw[9]);
    /* long title is cut to 63 bytes */
    char longmeta[300] = "StreamTitle='";
    memset(longmeta + 13, 'T', 100);
    strcpy(longmeta + 113, "';");
    const char *lm[] = { longmeta };
    n = build_stream(stream, 10, lm, 1);
    run_icy(stream, n, 10, 64, audio, &an, &d);
    TEST_ASSERT_EQUAL_UINT32(63, strlen(d.title));
}

void run_radio_proto_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_url);
    RUN_TEST(test_playlist);
    RUN_TEST(test_head_one_byte);
    RUN_TEST(test_head_with_body);
    RUN_TEST(test_head_icy_and_redirect);
    RUN_TEST(test_head_bad);
    RUN_TEST(test_head_limits);
    RUN_TEST(test_head_consumed_split);
    RUN_TEST(test_url_inject);
    RUN_TEST(test_icy_end_and_utf8);
    RUN_TEST(test_icy);
    RUN_TEST(test_icy_title_and_zero);
    RUN_TEST(test_icy_latin1_to_utf8);
}
