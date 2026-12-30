#include <stdio.h>
#include <string.h>

#include "mp3pw/radio.h"
#include "test_suites.h"
#include "unity.h"

/* ---- fakes ---- */

typedef struct {
    int resolves, connects, closes;
    char host[64];
    uint8_t ip[4];
    uint16_t port;
    char sent[1024];
    uint32_t sent_len;
    int resolve_rc, connect_rc;
    char sni[64];
    bool tls;
} fake_net_t;

typedef struct {
    int starts, stops;
    bool idle;
} fake_out_t;

static fake_net_t fn;
static fake_out_t fo;
static uint8_t ring_mem[64u * 1024u];
static ring_t ring;
static radio_t r;

static int f_resolve(void *ctx, const char *host)
{
    fake_net_t *f = ctx;
    f->resolves++;
    snprintf(f->host, sizeof f->host, "%s", host);
    return f->resolve_rc;
}

static int f_connect(void *ctx, const uint8_t ip[4], uint16_t port, const char *host, bool tls)
{
    fake_net_t *f = ctx;
    f->connects++;
    snprintf(f->sni, sizeof f->sni, "%s", host);
    f->tls = tls;
    memcpy(f->ip, ip, 4);
    f->port = port;
    f->sent_len = 0;
    f->sent[0] = 0;
    return f->connect_rc;
}

static int f_send(void *ctx, const uint8_t *p, uint32_t n)
{
    fake_net_t *f = ctx;
    if (f->sent_len + n < sizeof f->sent) {
        memcpy(f->sent + f->sent_len, p, n);
        f->sent_len += n;
        f->sent[f->sent_len] = 0;
    }
    return 0;
}

static void f_close(void *ctx)
{
    ((fake_net_t *)ctx)->closes++;
}

static bool o_start(void *ctx)
{
    fake_out_t *o = ctx;
    o->starts++;
    o->idle = false;
    return true;
}

static void o_stop(void *ctx)
{
    fake_out_t *o = ctx;
    o->stops++;
    o->idle = true;
}

static bool o_idle(void *ctx)
{
    return ((fake_out_t *)ctx)->idle;
}

static const uint8_t ip1[4] = { 10, 0, 0, 1 };

static void setup_tls(bool tls_ok)
{
    memset(&fn, 0, sizeof fn);
    memset(&fo, 0, sizeof fo);
    fo.idle = true;
    ring_init(&ring, ring_mem, sizeof ring_mem);
    radio_net_t net = { f_resolve, f_connect, f_send, f_close, &fn, tls_ok };
    radio_out_t out = { o_start, o_stop, o_idle, &fo };
    radio_init(&r, &net, &out, &ring);
}

static void setup(void)
{
    setup_tls(false);
}

static uint32_t feed_str(const char *s, uint32_t now)
{
    return radio_on_data(&r, (const uint8_t *)s, (uint32_t)strlen(s), now);
}

/* resolve + connect of the current attempt */
static void connect_ok(uint32_t now)
{
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
    radio_on_resolved(&r, radio_resolve_gen(&r), true, ip1, now);
    TEST_ASSERT_EQUAL(RADIO_CONNECTING, radio_state(&r));
    radio_on_connected(&r, true, now);
    TEST_ASSERT_EQUAL(RADIO_HEAD, radio_state(&r));
}

/* MPEG-1 Layer III 128 kbps 44.1 kHz frames (417 bytes each) */
static uint8_t mp3buf[8192];
static void make_mp3(void)
{
    memset(mp3buf, 0x55, sizeof mp3buf);
    for (uint32_t o = 0; o + 4 <= sizeof mp3buf; o += 417) {
        mp3buf[o] = 0xFF;
        mp3buf[o + 1] = 0xFB;
        mp3buf[o + 2] = 0x90;
        mp3buf[o + 3] = 0x00;
    }
}

static void feed_audio(uint32_t n, uint32_t now)
{
    make_mp3();
    while (n > 0) {
        uint32_t k = n < sizeof mp3buf ? n : (uint32_t)sizeof mp3buf;
        TEST_ASSERT_EQUAL_UINT32(k, radio_on_data(&r, mp3buf, k, now));
        n -= k;
    }
}

static const char *HEAD_MP3 = "ICY 200 OK\r\ncontent-type: audio/mpeg\r\n\r\n";

/* ---- tests ---- */

static void test_names_and_bad_urls(void)
{
    setup();
    TEST_ASSERT_EQUAL_STRING("idle", radio_state_name(RADIO_IDLE));
    TEST_ASSERT_EQUAL_STRING("buffering", radio_state_name(RADIO_BUFFERING));
    TEST_ASSERT_EQUAL_STRING("error", radio_state_name(RADIO_ERROR));
    TEST_ASSERT_EQUAL(-1, radio_play(&r, "https://x/y", 0));
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("https not supported yet", radio_error(&r));
    TEST_ASSERT_EQUAL(-2, radio_play(&r, "ftp://x/y", 0));
    TEST_ASSERT_EQUAL(0, fn.resolves);
}

static void test_direct_stream_prebuffers_then_starts(void)
{
    setup();
    TEST_ASSERT_EQUAL(0, radio_play(&r, "http://radio.example/live", 100));
    TEST_ASSERT_EQUAL(1, fn.resolves);
    TEST_ASSERT_EQUAL_STRING("radio.example", fn.host);
    connect_ok(100);
    TEST_ASSERT_EQUAL_UINT16(80, fn.port);
    TEST_ASSERT_EQUAL_MEMORY(ip1, fn.ip, 4);
    TEST_ASSERT_EQUAL_STRING("GET /live HTTP/1.0\r\nHost: radio.example\r\nUser-Agent: mp3pw/1.0\r\n"
                             "Icy-MetaData: 1\r\n\r\n",
                             fn.sent);
    /* head + first body bytes in one piece */
    char buf[128];
    snprintf(buf, sizeof buf, "%sABCD", HEAD_MP3);
    TEST_ASSERT_EQUAL_UINT32(strlen(buf), feed_str(buf, 200));
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
    TEST_ASSERT_EQUAL_UINT32(4, radio_buffered(&r));
    uint8_t d[4];
    TEST_ASSERT_EQUAL_UINT32(4, ring_read(&ring, 0, d, 4));
    TEST_ASSERT_EQUAL_MEMORY("ABCD", d, 4);
    feed_audio(RADIO_PREBUF - 5, 300);
    TEST_ASSERT_EQUAL(0, fo.starts);
    feed_audio(1, 300);
    TEST_ASSERT_EQUAL(1, fo.starts);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
    feed_audio(1000, 400);
    TEST_ASSERT_EQUAL(1, fo.starts);
    TEST_ASSERT_EQUAL_UINT32(RADIO_PREBUF + 1000, radio_buffered(&r));
}

static void test_host_header_with_port(void)
{
    setup();
    radio_play(&r, "http://h.example:8000", 0);
    connect_ok(0);
    TEST_ASSERT_EQUAL_UINT16(8000, fn.port);
    TEST_ASSERT_EQUAL_STRING("GET / HTTP/1.0\r\nHost: h.example:8000\r\nUser-Agent: mp3pw/1.0\r\n"
                             "Icy-MetaData: 1\r\n\r\n",
                             fn.sent);
}

static void test_m3u_opens_second_connection(void)
{
    setup();
    radio_play(&r, "http://a.example/radio.m3u", 0);
    connect_ok(0);
    feed_str("HTTP/1.1 200 OK\r\nContent-Type: audio/x-mpegurl\r\n\r\n#EXTM3U\r\n#EXTINF:-1,X\r\n", 10);
    TEST_ASSERT_EQUAL(RADIO_PLAYLIST, radio_state(&r));
    feed_str("http://s2.exa", 10);
    TEST_ASSERT_EQUAL(RADIO_PLAYLIST, radio_state(&r));
    feed_str("mple:8000/stream\r\nhttp://other/\r\n", 10);
    TEST_ASSERT_EQUAL(1, fn.closes);
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("s2.example", fn.host);
    connect_ok(20);
    TEST_ASSERT_EQUAL_UINT16(8000, fn.port);
    TEST_ASSERT_EQUAL_STRING("GET /stream HTTP/1.0\r\nHost: s2.example:8000\r\nUser-Agent: mp3pw/1.0\r\n"
                             "Icy-MetaData: 1\r\n\r\n",
                             fn.sent);
    feed_str(HEAD_MP3, 30);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
}

static void test_pls_by_extension_last_line_at_close(void)
{
    setup();
    radio_play(&r, "http://a.example/x.pls", 0);
    connect_ok(0);
    feed_str("HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n[playlist]\nNumberOfEntries=1\nFile1=http://b/c", 10);
    TEST_ASSERT_EQUAL(RADIO_PLAYLIST, radio_state(&r));
    radio_on_closed(&r, 20);   /* last line without newline */
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("b", fn.host);
}

static void test_playlist_without_url_is_error(void)
{
    setup();
    radio_play(&r, "http://a.example/x.m3u", 0);
    connect_ok(0);
    feed_str("HTTP/1.0 200 OK\r\nContent-Type: audio/mpegurl\r\n\r\n#EXTM3U\r\n", 10);
    radio_on_closed(&r, 20);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("no stream in playlist", radio_error(&r));
}

static void redirect(const char *loc, uint32_t now)
{
    char buf[700];
    snprintf(buf, sizeof buf, "HTTP/1.1 302 Found\r\nLocation: %s\r\n\r\n", loc);
    feed_str(buf, now);
}

static void test_redirect_absolute_and_relative(void)
{
    setup();
    radio_play(&r, "http://a.example/dir/live", 0);
    connect_ok(0);
    redirect("http://b.example:8080/x?y=1", 10);
    TEST_ASSERT_EQUAL(1, fn.closes);
    TEST_ASSERT_EQUAL_STRING("b.example", fn.host);
    connect_ok(20);
    TEST_ASSERT_EQUAL_UINT16(8080, fn.port);
    TEST_ASSERT_EQUAL_STRING("GET /x?y=1 HTTP/1.0\r\nHost: b.example:8080\r\nUser-Agent: mp3pw/1.0\r\n"
                             "Icy-MetaData: 1\r\n\r\n",
                             fn.sent);
    redirect("/abs/path", 30);   /* relative to the current host */
    TEST_ASSERT_EQUAL_STRING("b.example", fn.host);
    connect_ok(40);
    TEST_ASSERT_EQUAL_UINT16(8080, fn.port);
    TEST_ASSERT_EQUAL(0, strncmp(fn.sent, "GET /abs/path HTTP/1.0\r\n", 24));
    redirect("other", 50);       /* relative to the current directory */
    connect_ok(60);
    TEST_ASSERT_EQUAL(0, strncmp(fn.sent, "GET /abs/other HTTP/1.0\r\n", 25));
    feed_str(HEAD_MP3, 70);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
}

/* CDN-style redirect with a long token query (the NDR Location had 217 bytes) */
static void test_redirect_long_location(void)
{
    setup();
    radio_play(&r, "http://a.example/live.m3u", 0);
    connect_ok(0);
    static char loc[600], get[700];
    int n = snprintf(loc, sizeof loc, "http://cdn.example/stream.mp3?token=");
    memset(loc + n, 'k', 450 - (size_t)n);
    loc[450] = 0;
    redirect(loc, 10);
    TEST_ASSERT_EQUAL_STRING("cdn.example", fn.host);
    connect_ok(20);
    snprintf(get, sizeof get, "GET %s HTTP/1.0\r\n", loc + strlen("http://cdn.example"));
    TEST_ASSERT_EQUAL(0, strncmp(fn.sent, get, strlen(get)));
    feed_str(HEAD_MP3, 30);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
    /* a path over 479 bytes is a bad redirect (a Location over 511 bytes is already a bad response) */
    setup();
    radio_play(&r, "http://a.example/live", 0);
    connect_ok(0);
    n = snprintf(loc, sizeof loc, "http://cdn.example/");
    memset(loc + n, 'k', 490);   /* Location 509 bytes fits the head, the path (491) not the URL */
    loc[n + 490] = 0;
    redirect(loc, 10);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("bad redirect", radio_error(&r));
}

static void test_redirect_loop_is_error(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    for (int i = 0; i < 5; i++) {
        connect_ok(0);
        redirect("/again", 0);
    }
    connect_ok(0);
    redirect("/again", 0);   /* sixth */
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("too many redirects", radio_error(&r));
    radio_poll(&r, 100000);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));   /* no automatic retry */
}

static void test_https_location_is_error(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    redirect("https://secure.example/", 10);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("https not supported yet", radio_error(&r));
    TEST_ASSERT_EQUAL(1, fn.closes);
}

static void test_https_direct_with_tls(void)
{
    setup_tls(true);
    TEST_ASSERT_EQUAL(0, radio_play(&r, "https://s.example/live.mp3", 0));
    TEST_ASSERT_EQUAL_STRING("s.example", fn.host);
    connect_ok(0);
    TEST_ASSERT_TRUE(fn.tls);
    TEST_ASSERT_EQUAL_UINT16(443, fn.port);
    TEST_ASSERT_EQUAL_STRING("s.example", fn.sni);
    TEST_ASSERT_NOT_NULL(strstr(fn.sent, "GET /live.mp3 HTTP/1.0\r\nHost: s.example\r\n"));
}

static void test_https_custom_port_in_host_header(void)
{
    setup_tls(true);
    radio_play(&r, "https://s.example:8443/x", 0);
    connect_ok(0);
    TEST_ASSERT_EQUAL_UINT16(8443, fn.port);
    TEST_ASSERT_NOT_NULL(strstr(fn.sent, "Host: s.example:8443\r\n"));
}

/* NDR-like: http station URL, 302 to an https CDN URL with a long token query */
static void test_redirect_http_to_https(void)
{
    setup_tls(true);
    radio_play(&r, "http://icecast.example/ndr/live.mp3", 0);
    connect_ok(0);
    TEST_ASSERT_FALSE(fn.tls);
    TEST_ASSERT_EQUAL_UINT16(80, fn.port);
    redirect("https://f141.cdn.example/ard/ndr/live.mp3?cid=01FBQ1T52FB81EDG99JE36KN5J&sid=3OBUwwLpwvDdMjFeYGAAjA0uZ9G"
             "&token=sz2QZRS64vHe2Oj4ZzbiQ2tS8oLPdImnUrdFALqFBTo&tvf=uu17KAAM9hhmMTQxLnJuZGZuay5jb20", 10);
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("f141.cdn.example", fn.host);
    connect_ok(20);
    TEST_ASSERT_TRUE(fn.tls);
    TEST_ASSERT_EQUAL_UINT16(443, fn.port);
    TEST_ASSERT_EQUAL_STRING("f141.cdn.example", fn.sni);
    TEST_ASSERT_NOT_NULL(strstr(fn.sent, "GET /ard/ndr/live.mp3?cid=01FBQ1T52FB81EDG99JE36KN5J&sid="));
    TEST_ASSERT_NOT_NULL(strstr(fn.sent, "Host: f141.cdn.example\r\n"));
    feed_str(HEAD_MP3, 30);
    feed_audio(RADIO_PREBUF, 30);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
}

static void test_https_relative_location_stays_https(void)
{
    setup_tls(true);
    radio_play(&r, "https://s.example/a/b", 0);
    connect_ok(0);
    redirect("/c", 10);
    connect_ok(20);
    TEST_ASSERT_TRUE(fn.tls);
    TEST_ASSERT_EQUAL_UINT16(443, fn.port);
    TEST_ASSERT_NOT_NULL(strstr(fn.sent, "GET /c HTTP/1.0\r\nHost: s.example\r\n"));
    redirect("d", 30);
    connect_ok(40);
    TEST_ASSERT_TRUE(fn.tls);
    TEST_ASSERT_NOT_NULL(strstr(fn.sent, "GET /d HTTP/1.0"));
    redirect("//other.example/e", 50);
    connect_ok(60);
    TEST_ASSERT_TRUE(fn.tls);
    TEST_ASSERT_EQUAL_STRING("other.example", fn.sni);
}

static void test_redirect_https_to_http(void)
{
    setup_tls(true);
    radio_play(&r, "https://s.example/", 0);
    connect_ok(0);
    redirect("http://plain.example:8000/live", 10);
    connect_ok(20);
    TEST_ASSERT_FALSE(fn.tls);
    TEST_ASSERT_EQUAL_UINT16(8000, fn.port);
}

static void test_aac_is_error(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str("ICY 200 OK\r\ncontent-type: audio/aacp\r\n\r\nxxxx", 10);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("format not supported (MP3 only)", radio_error(&r));
    TEST_ASSERT_EQUAL(1, fn.closes);
    TEST_ASSERT_EQUAL_UINT32(0, radio_buffered(&r));
}

static void test_http_status_errors(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str("HTTP/1.0 404 Not Found\r\n\r\n", 10);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("HTTP 404", radio_error(&r));
    radio_play(&r, "http://a.example/", 20);
    connect_ok(20);
    feed_str("HTTP/1.0 503 Busy\r\n\r\n", 30);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));   /* server busy: try again later */
    TEST_ASSERT_EQUAL_STRING("HTTP 503", radio_error(&r));
}

/* once the station played, a 4xx (Icecast 404 while the source is gone, CDN 403) is retried */
static void test_4xx_after_play_retries(void)
{
    setup();
    radio_play(&r, "http://a.example/live", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    feed_audio(RADIO_PREBUF, 20);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
    radio_on_closed(&r, 100);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("connection lost", radio_error(&r));
    radio_poll(&r, 2100);
    connect_ok(2100);
    feed_str("HTTP/1.0 404 Not Found\r\n\r\n", 2110);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("HTTP 404", radio_error(&r));
    radio_poll(&r, 2110 + 5000);
    connect_ok(7110);
    TEST_ASSERT_EQUAL_STRING("HTTP 404", radio_error(&r));   /* reason stays during the next attempt */
    feed_str("HTTP/1.0 403 Forbidden\r\n\r\n", 7120);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    radio_poll(&r, 7120 + 10000);
    connect_ok(17120);
    feed_str(HEAD_MP3, 17130);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));   /* the old ring still plays: appended */
    TEST_ASSERT_EQUAL_STRING("", radio_error(&r));
    /* radio_play resets "played": a 4xx on the first connect is final again */
    radio_play(&r, "http://a.example/live", 20000);
    connect_ok(20000);
    feed_str("HTTP/1.0 404 Not Found\r\n\r\n", 20010);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
}

static void test_retry_reasons(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    radio_on_resolved(&r, radio_resolve_gen(&r), false, NULL, 10);
    TEST_ASSERT_EQUAL_STRING("dns failed", radio_error(&r));
    radio_poll(&r, 2010);
    radio_on_resolved(&r, radio_resolve_gen(&r), true, ip1, 2010);
    radio_on_connected(&r, false, 2010);
    TEST_ASSERT_EQUAL_STRING("connect failed", radio_error(&r));
    radio_poll(&r, 7010);
    connect_ok(7010);
    radio_poll(&r, 7010 + RADIO_STALL_MS);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("no data", radio_error(&r));
}

static void test_unknown_type_sniffs_mp3(void)
{
    setup();
    radio_play(&r, "http://a.example/live", 0);
    connect_ok(0);
    feed_str("HTTP/1.0 200 OK\r\n\r\n", 10);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
    feed_audio(RADIO_SNIFF, 20);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
    feed_audio(RADIO_PREBUF, 30);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));

    setup();
    radio_play(&r, "http://a.example/live", 0);
    connect_ok(0);
    feed_str("HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\n\r\n", 10);
    static uint8_t junk[RADIO_SNIFF];
    memset(junk, 'j', sizeof junk);
    radio_on_data(&r, junk, sizeof junk, 20);
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("format not supported (MP3 only)", radio_error(&r));
}

static void test_icy_metadata_stripped_and_title(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str("ICY 200 OK\r\ncontent-type: audio/mpeg\r\nicy-metaint: 8\r\n\r\n12345678", 10);
    /* metadata block: length byte 2 -> 32 bytes */
    uint8_t meta[1 + 32];
    memset(meta, 0, sizeof meta);
    meta[0] = 2;
    memcpy(meta + 1, "StreamTitle='Song A';", 21);
    TEST_ASSERT_EQUAL_UINT32(sizeof meta, radio_on_data(&r, meta, sizeof meta, 20));
    feed_str("abcdefgh", 30);
    TEST_ASSERT_EQUAL_STRING("Song A", radio_title(&r));
    TEST_ASSERT_EQUAL_UINT32(16, radio_buffered(&r));
    uint8_t d[16];
    ring_read(&ring, 0, d, 16);
    TEST_ASSERT_EQUAL_MEMORY("12345678abcdefgh", d, 16);
}

static void test_ring_full_consumes_less(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    static uint8_t big[70000];
    memset(big, 0x11, sizeof big);
    TEST_ASSERT_EQUAL_UINT32(sizeof ring_mem, radio_on_data(&r, big, sizeof big, 20));
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
    TEST_ASSERT_EQUAL_UINT32(0, radio_on_data(&r, big, 100, 30));
    /* the consumer frees 100 bytes */
    ring_release(&ring, 100);
    TEST_ASSERT_EQUAL_UINT32(100, radio_on_data(&r, big, 500, 40));
    /* a full ring is not a stall */
    radio_poll(&r, 40 + RADIO_STALL_MS + 1000);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
}

static void test_ring_full_with_icy(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str("ICY 200 OK\r\ncontent-type: audio/mpeg\r\nicy-metaint: 1000\r\n\r\n", 10);
    static uint8_t big[70000];
    memset(big, 0x22, sizeof big);
    for (uint32_t o = 1000; o < sizeof big; o += 1001)
        big[o] = 0;   /* empty metadata blocks */
    uint32_t c = radio_on_data(&r, big, sizeof big, 20);
    TEST_ASSERT_TRUE(c < sizeof big);
    TEST_ASSERT_EQUAL_UINT32(0, ring_free(&ring));
    /* continue exactly where it stopped once space is free: still in sync with the metadata layout */
    ring_release(&ring, ring_head(&ring));
    uint32_t c2 = radio_on_data(&r, big + c, sizeof big - c, 30);
    TEST_ASSERT_EQUAL_UINT32(sizeof big - c, c2);
    TEST_ASSERT_EQUAL_UINT32(sizeof big - 69, ring_head(&ring));   /* 69 metadata length bytes removed */
}

static void test_closed_retries_with_delays(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    radio_on_closed(&r, 1000);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    TEST_ASSERT_EQUAL(1, fn.resolves);
    static const uint32_t delays[] = { 2000, 5000, 10000, 30000, 30000 };
    uint32_t t = 1000;
    for (int i = 0; i < 5; i++) {
        radio_poll(&r, t + delays[i] - 1);
        TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
        radio_poll(&r, t + delays[i]);
        TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
        TEST_ASSERT_EQUAL(2 + i, fn.resolves);
        t += delays[i];
        radio_on_resolved(&r, radio_resolve_gen(&r), false, NULL, t);   /* DNS fails */
        TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    }
    /* connect failure also retries */
    radio_poll(&r, t + 30000);
    radio_on_resolved(&r, radio_resolve_gen(&r), true, ip1, t + 30000);
    radio_on_connected(&r, false, t + 30000);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
}

static void test_retry_restarts_at_playlist_url(void)
{
    setup();
    radio_play(&r, "http://a.example/x.m3u", 0);
    connect_ok(0);
    feed_str("HTTP/1.0 200 OK\r\nContent-Type: audio/x-mpegurl\r\n\r\nhttp://b.example/s\n", 10);
    connect_ok(20);
    feed_str(HEAD_MP3, 30);
    radio_on_closed(&r, 40);
    radio_poll(&r, 2040);
    TEST_ASSERT_EQUAL_STRING("a.example", fn.host);
}

static void test_stall_reconnects(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    radio_poll(&r, 10 + RADIO_STALL_MS - 1);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
    radio_poll(&r, 10 + RADIO_STALL_MS);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    TEST_ASSERT_EQUAL(1, fn.closes);
    /* also while connecting */
    radio_poll(&r, 10 + RADIO_STALL_MS + 2000);
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
    radio_poll(&r, 10 + 2 * RADIO_STALL_MS + 2000);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
}

static void test_reconnect_while_playing_drains_then_restarts(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    feed_audio(RADIO_PREBUF, 20);
    TEST_ASSERT_EQUAL(1, fo.starts);
    radio_on_closed(&r, 30);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    radio_poll(&r, 40);
    TEST_ASSERT_EQUAL(0, fo.stops);          /* the ring still plays */
    ring_release(&ring, ring_head(&ring));   /* consumer drained it */
    radio_poll(&r, 50);
    TEST_ASSERT_EQUAL(1, fo.stops);
    TEST_ASSERT_EQUAL_UINT32(0, ring_head(&ring));
    radio_poll(&r, 2030);
    connect_ok(2030);
    feed_str(HEAD_MP3, 2040);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
    feed_audio(RADIO_PREBUF, 2050);
    TEST_ASSERT_EQUAL(2, fo.starts);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
}

static void test_reconnect_before_drained_continues(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    feed_audio(RADIO_PREBUF, 20);
    radio_on_closed(&r, 30);
    radio_poll(&r, 2030);
    connect_ok(2030);
    feed_str(HEAD_MP3, 2040);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));   /* stream never stopped: append */
    feed_audio(100, 2050);
    TEST_ASSERT_EQUAL(1, fo.starts);
    TEST_ASSERT_EQUAL(0, fo.stops);
    TEST_ASSERT_EQUAL_UINT32(RADIO_PREBUF + 100, radio_buffered(&r));
}

static void test_underrun_counted_once_per_empty_period(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    feed_audio(RADIO_PREBUF, 20);
    ring_release(&ring, ring_head(&ring));
    radio_poll(&r, 30);
    radio_poll(&r, 40);
    TEST_ASSERT_EQUAL_UINT32(1, radio_underruns(&r));
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
    feed_audio(10, 50);
    radio_poll(&r, 60);
    ring_release(&ring, ring_head(&ring));
    radio_poll(&r, 70);
    TEST_ASSERT_EQUAL_UINT32(2, radio_underruns(&r));
}

static void test_delay_sequence_resets_after_stable_play(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 0);
    radio_on_closed(&r, 10);                 /* delay 2 s used */
    radio_poll(&r, 2010);
    connect_ok(2010);
    feed_str(HEAD_MP3, 2010);
    feed_audio(RADIO_PREBUF, 2020);
    uint32_t t = 2020;
    for (; t <= 2020 + RADIO_STABLE_MS; t += 5000) {
        feed_audio(1, t);
        ring_release(&ring, ring_head(&ring) - 1);
        radio_poll(&r, t);
    }
    radio_on_closed(&r, t);
    radio_poll(&r, t + 1999);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    radio_poll(&r, t + 2000);                /* back to 2 s, not 5 s */
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
}

static void test_stream_idle_while_playing_rebuffers(void)
{
    setup();
    TEST_ASSERT_EQUAL(0, radio_play(&r, "http://radio.example/live", 0));
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    feed_audio(RADIO_PREBUF, 20);
    TEST_ASSERT_EQUAL(1, fo.starts);
    radio_poll(&r, 30);   /* right after the start: idle() is false, no trigger */
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
    fo.idle = true;       /* MP3 board reset */
    radio_poll(&r, 40);
    TEST_ASSERT_EQUAL(RADIO_BUFFERING, radio_state(&r));
    TEST_ASSERT_EQUAL(1, fo.stops);
    TEST_ASSERT_EQUAL_UINT32(0, radio_buffered(&r));
    TEST_ASSERT_EQUAL(0, fn.closes);   /* the same connection goes on */
    feed_audio(RADIO_PREBUF - 1, 50);
    TEST_ASSERT_EQUAL(1, fo.starts);
    feed_audio(1, 60);
    TEST_ASSERT_EQUAL(2, fo.starts);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
    radio_poll(&r, 70);
    TEST_ASSERT_EQUAL(RADIO_PLAYING, radio_state(&r));
}

static void test_set_error(void)
{
    setup();
    radio_set_error(&r, "no network");
    TEST_ASSERT_EQUAL(RADIO_ERROR, radio_state(&r));
    TEST_ASSERT_EQUAL_STRING("no network", radio_error(&r));
    TEST_ASSERT_EQUAL(0, fo.stops);   /* owned nothing */
    TEST_ASSERT_EQUAL(0, radio_play(&r, "http://radio.example/live", 0));
    TEST_ASSERT_EQUAL_STRING("", radio_error(&r));
}

static void test_stop(void)
{
    setup();
    radio_play(&r, "http://a.example/", 0);
    connect_ok(0);
    feed_str(HEAD_MP3, 10);
    feed_audio(RADIO_PREBUF, 20);
    radio_stop(&r);
    TEST_ASSERT_EQUAL(RADIO_IDLE, radio_state(&r));
    TEST_ASSERT_EQUAL(1, fn.closes);
    TEST_ASSERT_EQUAL(1, fo.stops);
    TEST_ASSERT_EQUAL_UINT32(0, radio_buffered(&r));
    radio_poll(&r, 100000);
    TEST_ASSERT_EQUAL(RADIO_IDLE, radio_state(&r));
    /* stop during resolving: nothing to close */
    radio_play(&r, "http://a.example/", 0);
    radio_stop(&r);
    TEST_ASSERT_EQUAL(1, fn.closes);
}

static void test_stop_when_idle_leaves_ring_alone(void)
{
    setup();
    ring_write(&ring, (const uint8_t *)"audiobook", 9);   /* ring in use by the player */
    ring_release(&ring, 3);
    radio_stop(&r);
    TEST_ASSERT_EQUAL(RADIO_IDLE, radio_state(&r));
    TEST_ASSERT_EQUAL_UINT32(9, ring_head(&ring));
    TEST_ASSERT_EQUAL_UINT32(3, ring_tail(&ring));
    TEST_ASSERT_EQUAL(0, fo.stops);
    TEST_ASSERT_EQUAL(0, fn.closes);
    /* same after an ERROR (bad URL) */
    TEST_ASSERT_EQUAL(-2, radio_play(&r, "nonsense", 0));
    TEST_ASSERT_EQUAL_UINT32(9, ring_head(&ring));
    radio_stop(&r);
    TEST_ASSERT_EQUAL(RADIO_IDLE, radio_state(&r));
    TEST_ASSERT_EQUAL_UINT32(9, ring_head(&ring));
    TEST_ASSERT_EQUAL_UINT32(3, ring_tail(&ring));
    TEST_ASSERT_EQUAL(0, fo.stops);
}

static void test_stale_dns_result_ignored(void)
{
    static const uint8_t ip_a[4] = { 1, 1, 1, 1 }, ip_b[4] = { 2, 2, 2, 2 };
    setup();
    radio_play(&r, "http://a.example/", 0);
    uint32_t gen_a = radio_resolve_gen(&r);
    radio_play(&r, "http://b.example/", 10);
    uint32_t gen_b = radio_resolve_gen(&r);
    TEST_ASSERT_TRUE(gen_a != gen_b);
    TEST_ASSERT_EQUAL_STRING("b.example", fn.host);
    radio_on_resolved(&r, gen_a, true, ip_a, 20);   /* A's late answer */
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
    TEST_ASSERT_EQUAL(0, fn.connects);
    radio_on_resolved(&r, gen_b, true, ip_b, 30);
    TEST_ASSERT_EQUAL(RADIO_CONNECTING, radio_state(&r));
    TEST_ASSERT_EQUAL(1, fn.connects);
    TEST_ASSERT_EQUAL_MEMORY(ip_b, fn.ip, 4);
}

static void test_wraps_32_bit_time(void)
{
    setup();
    uint32_t t0 = 0xFFFFF000u;
    radio_play(&r, "http://a.example/", t0);
    connect_ok(t0);
    feed_str(HEAD_MP3, t0);
    radio_on_closed(&r, t0);
    radio_poll(&r, t0 + 1999);
    TEST_ASSERT_EQUAL(RADIO_RETRY, radio_state(&r));
    radio_poll(&r, t0 + 2000);   /* wrapped past 0 */
    TEST_ASSERT_EQUAL(RADIO_RESOLVING, radio_state(&r));
}

void run_radio_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_names_and_bad_urls);
    RUN_TEST(test_direct_stream_prebuffers_then_starts);
    RUN_TEST(test_host_header_with_port);
    RUN_TEST(test_m3u_opens_second_connection);
    RUN_TEST(test_pls_by_extension_last_line_at_close);
    RUN_TEST(test_playlist_without_url_is_error);
    RUN_TEST(test_redirect_absolute_and_relative);
    RUN_TEST(test_redirect_loop_is_error);
    RUN_TEST(test_https_location_is_error);
    RUN_TEST(test_redirect_long_location);
    RUN_TEST(test_aac_is_error);
    RUN_TEST(test_http_status_errors);
    RUN_TEST(test_4xx_after_play_retries);
    RUN_TEST(test_retry_reasons);
    RUN_TEST(test_unknown_type_sniffs_mp3);
    RUN_TEST(test_icy_metadata_stripped_and_title);
    RUN_TEST(test_ring_full_consumes_less);
    RUN_TEST(test_ring_full_with_icy);
    RUN_TEST(test_closed_retries_with_delays);
    RUN_TEST(test_retry_restarts_at_playlist_url);
    RUN_TEST(test_stall_reconnects);
    RUN_TEST(test_reconnect_while_playing_drains_then_restarts);
    RUN_TEST(test_reconnect_before_drained_continues);
    RUN_TEST(test_underrun_counted_once_per_empty_period);
    RUN_TEST(test_delay_sequence_resets_after_stable_play);
    RUN_TEST(test_stream_idle_while_playing_rebuffers);
    RUN_TEST(test_set_error);
    RUN_TEST(test_stop);
    RUN_TEST(test_stop_when_idle_leaves_ring_alone);
    RUN_TEST(test_stale_dns_result_ignored);
    RUN_TEST(test_wraps_32_bit_time);
    RUN_TEST(test_https_direct_with_tls);
    RUN_TEST(test_https_custom_port_in_host_header);
    RUN_TEST(test_redirect_http_to_https);
    RUN_TEST(test_https_relative_location_stays_https);
    RUN_TEST(test_redirect_https_to_http);
}
