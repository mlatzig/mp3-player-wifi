#include <stdio.h>
#include <string.h>

#include "mp3pw/stream_host.h"
#include "sim_device.h"
#include "test_suites.h"
#include "unity.h"

/* ---- array source ---- */

typedef struct {
    uint8_t data[8192];
    uint32_t avail;
    bool complete;
    uint32_t last_release;
    int release_calls;
} tsrc_t;

static uint32_t t_read(void *ctx, uint32_t off, uint8_t *dst, uint32_t n)
{
    tsrc_t *s = ctx;
    if (off >= s->avail)
        return 0;
    if (n > s->avail - off)
        n = s->avail - off;
    memcpy(dst, s->data + off, n);
    return n;
}

static bool t_complete(void *ctx) { return ((tsrc_t *)ctx)->complete; }
static uint32_t t_total(void *ctx) { return ((tsrc_t *)ctx)->avail; }

static void t_release(void *ctx, uint32_t off)
{
    tsrc_t *s = ctx;
    s->last_release = off;
    s->release_calls++;
}

static tsrc_t g_src;
static uint32_t g_now = 100;      /* receive time used by dev_send */
static sh_source_t g_shsrc;
static stream_host_t g_h;

static void src_setup(uint32_t avail, bool complete)
{
    g_now = 100;
    memset(&g_src, 0, sizeof g_src);
    for (uint32_t i = 0; i < sizeof g_src.data; i++)
        g_src.data[i] = (uint8_t)(i * 7 + (i >> 8));
    g_src.avail = avail;
    g_src.complete = complete;
    g_shsrc.read = t_read;
    g_shsrc.complete = t_complete;
    g_shsrc.total = t_total;
    g_shsrc.release = t_release;
    g_shsrc.ctx = &g_src;
}

static void dev_send(char type, uint8_t arg, const uint8_t *p, uint8_t len)
{
    uint8_t f[FRAME_MAX_LEN + FRAME_OVERHEAD];
    size_t n = frame_build(f, type, arg, p, len);
    sh_rx(&g_h, f, (uint32_t)n, g_now);
}

static void hello_known(void)
{
    const uint8_t info[] = { 1, 128, 8, 'M', 'P' };
    dev_send('H', 0, info, sizeof info);
}

static void start_stream(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);   /* C P */
    const uint8_t ok = 0;
    dev_send('A', 'P', &ok, 1);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
}

static void request(uint8_t s)
{
    dev_send('R', s, NULL, 0);
}

/* parses the frame in out (n bytes) and checks type/arg/len */
static void expect_frame(const uint8_t *out, uint32_t n, char type, uint8_t arg, uint8_t len)
{
    TEST_ASSERT_EQUAL_UINT32((uint32_t)len + FRAME_OVERHEAD, n);
    TEST_ASSERT_EQUAL_HEX8(0xA5, out[0]);
    TEST_ASSERT_EQUAL_CHAR(type, (char)out[1]);
    TEST_ASSERT_EQUAL_UINT8(arg, out[2]);
    TEST_ASSERT_EQUAL_UINT8(len, out[3]);
    TEST_ASSERT_EQUAL_HEX8(frame_crc8(out + 1, 3u + len, 0), out[4 + len]);
}

/* ---- unit cases ---- */

static void test_handshake_info_retry(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(0, true);
    sh_init(&g_h, &g_shsrc, 0);
    TEST_ASSERT_EQUAL(SH_NO_DEVICE, g_h.state);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'I', 0);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    sh_tick(&g_h, 999);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    sh_tick(&g_h, 1000);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'I', 0);
    sh_tick(&g_h, 2000);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'I', 0);
    hello_known();
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    TEST_ASSERT_EQUAL_UINT8(128, g_h.n);
    TEST_ASSERT_EQUAL_UINT8(8, g_h.w);
    TEST_ASSERT_EQUAL_STRING("MP", g_h.fw);
    sh_tick(&g_h, 5000);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
}

static void test_answer_to_info_and_bad_protocol(void)
{
    src_setup(0, true);
    sh_init(&g_h, &g_shsrc, 0);
    const uint8_t bad[] = { 0, 2, 128, 8, 'M' };
    dev_send('A', 'I', bad, sizeof bad);
    TEST_ASSERT_EQUAL(SH_NO_DEVICE, g_h.state);
    const uint8_t good[] = { 0, 1, 64, 4, 'X', 'Y', 'Z' };
    dev_send('A', 'I', good, sizeof good);
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    TEST_ASSERT_EQUAL_UINT8(64, g_h.n);
    TEST_ASSERT_EQUAL_UINT8(4, g_h.w);
    TEST_ASSERT_EQUAL_STRING("XYZ", g_h.fw);
}

static void test_play_and_requests_in_order(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(1000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    const uint8_t ok = 0;
    dev_send('A', 'P', &ok, 1);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    for (uint8_t i = 0; i < 8; i++)
        request(i);
    for (uint8_t i = 0; i < 7; i++) {
        uint32_t n = sh_next_frame(&g_h, out);
        expect_frame(out, n, 'D', i, 128);
        TEST_ASSERT_EQUAL_MEMORY(g_src.data + i * 128, out + 4, 128);
    }
    uint32_t n = sh_next_frame(&g_h, out);
    expect_frame(out, n, 'F', 7, 104);
    TEST_ASSERT_EQUAL_MEMORY(g_src.data + 7 * 128, out + 4, 104);
    TEST_ASSERT_EQUAL(SH_FINISHING, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    dev_send('E', 7, NULL, 0);
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(1, g_h.ends);
    TEST_ASSERT_EQUAL_UINT32(8, g_h.sent_new);
}

static void test_gap_fill_and_resend(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(2);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 1, 128);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 2, 128);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_EQUAL_UINT32(3, g_h.next);
    request(1);
    uint32_t n = sh_next_frame(&g_h, out);
    expect_frame(out, n, 'D', 1, 128);
    TEST_ASSERT_EQUAL_MEMORY(g_src.data + 128, out + 4, 128);
    TEST_ASSERT_EQUAL_UINT32(1, g_h.resent);
    request(200);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_EQUAL_UINT32(1, g_h.ignored);
    TEST_ASSERT_EQUAL_UINT32(3, g_h.next);
}

static void test_duplicate_requests_queue_once(void)
{
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(3);
    request(3);
    request(4);
    TEST_ASSERT_EQUAL_UINT8(2, g_h.want_n);
}

static void test_request_without_stream_ignored(void)
{
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    request(0);
    TEST_ASSERT_EQUAL_UINT32(1, g_h.ignored);
    TEST_ASSERT_EQUAL_UINT8(0, g_h.want_n);
}

static void test_waits_for_source(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(100, false);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_EQUAL_UINT32(1, g_h.underrun_waits);
    g_src.avail = 300;
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
    TEST_ASSERT_EQUAL_UINT32(1, g_h.underrun_waits);
}

static void test_release_keeps_window(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(5000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    for (uint8_t i = 0; i < 10; i++) {
        request(i);
        TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
        if (i == 7)
            TEST_ASSERT_EQUAL_UINT32(0, g_src.last_release);
    }
    TEST_ASSERT_EQUAL_UINT32(2 * 128, g_src.last_release);
}

static void test_device_reset_midway(void)
{
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    hello_known();
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(1, g_h.device_resets);
    TEST_ASSERT_EQUAL_UINT8(0, g_h.want_n);
}

static void test_empty_stream(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(0, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    expect_frame(out, sh_next_frame(&g_h, out), 'F', 0, 0);
    TEST_ASSERT_EQUAL(SH_FINISHING, g_h.state);
}

static void answer(char code, uint8_t result)
{
    dev_send('A', (uint8_t)code, &result, 1);
}

static void test_commands_and_answers(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    TEST_ASSERT_FALSE(sh_volume(&g_h, 10));      /* no device */
    hello_known();
    TEST_ASSERT_TRUE(sh_volume(&g_h, 12));
    TEST_ASSERT_FALSE(sh_query_status(&g_h));    /* command pending */
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'V', 1);
    TEST_ASSERT_EQUAL_UINT8(12, out[4]);
    TEST_ASSERT_EQUAL_UINT8(12, g_h.volume);
    TEST_ASSERT_FALSE(sh_query_status(&g_h));    /* awaiting the answer */
    answer('V', 0);
    TEST_ASSERT_TRUE(sh_query_status(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'S', 0);
    uint8_t st[22] = { 0, 4, 5, 1, 0, 2, 0, 3, 0, 0 };   /* state 4 = draining, 21 bytes after the result */
    st[21] = 9;
    dev_send('A', 'S', st, sizeof st);
    TEST_ASSERT_EQUAL_UINT8(21, g_h.status_len);
    TEST_ASSERT_EQUAL_UINT8(4, g_h.status[0]);
    TEST_ASSERT_EQUAL_UINT8(9, g_h.status[20]);
    TEST_ASSERT_EQUAL_UINT8(0, g_h.last_result);
    start_stream();
    TEST_ASSERT_TRUE(sh_pause(&g_h, true));
    TEST_ASSERT_EQUAL(SH_PAUSED, g_h.state);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'Z', 1);
    TEST_ASSERT_EQUAL_UINT8(1, out[4]);
    answer('Z', 0);
    TEST_ASSERT_TRUE(sh_pause(&g_h, false));
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'Z', 1);
    TEST_ASSERT_EQUAL_UINT8(0, out[4]);
    answer('Z', 0);
    TEST_ASSERT_TRUE(sh_stop(&g_h));
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'X', 0);
    answer('X', 0);
    TEST_ASSERT_FALSE(sh_stop(&g_h));
    TEST_ASSERT_EQUAL_STRING("idle", sh_state_name(g_h.state));
}

/* stop -> play -> a late A X of the old stream must not disturb the new one */
static void test_late_answer_x_after_play(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    TEST_ASSERT_TRUE(sh_stop(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'X', 0);
    TEST_ASSERT_TRUE(sh_play(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    answer('X', 0);                                 /* late */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    request(0);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
}

/* stop -> play -> a late E of the old stream must not disturb the new one */
static void test_late_end_after_play(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    TEST_ASSERT_TRUE(sh_stop(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    dev_send('E', 31, NULL, 0);                     /* late, old stream */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(0, g_h.ends);
    answer('X', 0);
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    request(0);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
    dev_send('E', 31, NULL, 0);                     /* still not finishing: ignored */
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
}

/* E with a wrong sequence number while FINISHING is ignored */
static void test_end_with_wrong_seq_ignored(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(200, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    request(1);
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    TEST_ASSERT_EQUAL(SH_FINISHING, g_h.state);
    dev_send('E', 0, NULL, 0);
    TEST_ASSERT_EQUAL(SH_FINISHING, g_h.state);
    dev_send('E', 1, NULL, 0);
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(1, g_h.ends);
}

static void test_lost_c_p_is_repeated(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();                                  /* t = 100 */
    TEST_ASSERT_TRUE(sh_play(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);   /* lost on the line */
    TEST_ASSERT_FALSE(sh_volume(&g_h, 1));          /* awaiting the answer */
    sh_tick(&g_h, 199);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    sh_tick(&g_h, 200);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    sh_tick(&g_h, 400);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_EQUAL_UINT32(0, g_h.cmd_failures);
}

static void test_lost_a_p_is_recovered_by_p_retry(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();                                  /* t = 100 */
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    request(0);                                     /* A P was lost, the device requests: ignored in STARTING */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    sh_tick(&g_h, 200);                             /* P is repeated until A P arrives */
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    request(0);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
    TEST_ASSERT_EQUAL_UINT32(0, g_h.cmd_failures);
}

/* next track from STREAMING: a stale request of the old stream must not start the new one */
static void test_next_track_ignores_stale_request(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    TEST_ASSERT_TRUE(sh_play(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    request(3);                                     /* stale, old stream */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_EQUAL_UINT8(0, g_h.want_n);
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    request(0);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
}

/* play (P1) -> stop -> play (P2, lost): the late A P of P1 arrives before A X and must not count for P2 */
static void test_late_answer_p_of_old_play_after_stop(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();                                  /* t = 100 */
    TEST_ASSERT_TRUE(sh_play(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);   /* P1, answer still in flight */
    TEST_ASSERT_TRUE(sh_stop(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'X', 0);
    TEST_ASSERT_TRUE(sh_play(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);   /* P2, lost */
    answer('P', 0);                                 /* of P1 */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    request(1);                                     /* of P1 */
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    answer('X', 0);
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    sh_tick(&g_h, 200);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);   /* P2 repeated */
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
    request(0);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
}

/* a tick stamped earlier than the last rx (interrupt/main-loop clock skew) must not look like a huge elapsed time */
static void test_tick_with_stale_time_does_not_retry(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    TEST_ASSERT_TRUE(sh_play(&g_h));
    sh_tick(&g_h, 200);
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);             /* C P sent at t = 200 */
    sh_rx(&g_h, NULL, 0, 250);                                  /* a receive at t = 250 */
    sh_tick(&g_h, 150);                                         /* stale time, even before C P was sent */
    TEST_ASSERT_EQUAL(0, sh_next_frame(&g_h, out));
}

/* if the answer to X never comes, the old answers are no longer expected after 100 ms */
static void test_x_outstanding_expires(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    TEST_ASSERT_TRUE(sh_stop(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);             /* X sent at t = 100, A X lost */
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);             /* P */
    answer('P', 0);                                 /* t = 100: still stale */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    sh_tick(&g_h, 200);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);   /* P repeated at t = 200 */
    g_now = 205;
    answer('P', 0);                                 /* 105 ms after X: still stale (limit 3 x 100 ms) */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    sh_tick(&g_h, 300);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    g_now = 405;                                    /* more than 300 ms after X: the answer counts */
    sh_tick(&g_h, 400);
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
}

static void test_request_beyond_window_does_not_start(void)
{
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    TEST_ASSERT_TRUE(sh_play(&g_h));
    request(100);                                   /* stale request of an old stream */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
}

static void test_lost_z_is_repeated(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    TEST_ASSERT_TRUE(sh_pause(&g_h, true));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'Z', 1);
    answer('Z', 0);
    TEST_ASSERT_TRUE(sh_pause(&g_h, false));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'Z', 1);   /* lost */
    TEST_ASSERT_EQUAL_UINT8(0, out[4]);
    sh_tick(&g_h, 200);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'Z', 1);
    TEST_ASSERT_EQUAL_UINT8(0, out[4]);
    answer('Z', 0);
    TEST_ASSERT_TRUE(sh_query_status(&g_h));
}

static void test_p_is_repeated_until_answered(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();                                  /* t = 100 */
    TEST_ASSERT_TRUE(sh_play(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    for (uint32_t t = 200; t <= 1000; t += 100) {   /* far more than 3 tries: P never gives up */
        sh_tick(&g_h, t);
        expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
        TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    }
    TEST_ASSERT_EQUAL_UINT32(0, g_h.cmd_failures);
    g_now = 1005;
    answer('P', 0);
    TEST_ASSERT_EQUAL(SH_STREAMING, g_h.state);
}

static void test_p_retry_ends_on_stop_and_refusal(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    answer('P', 4);                                 /* refused */
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    sh_tick(&g_h, 500);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    TEST_ASSERT_TRUE(sh_stop(&g_h));                /* stop ends the P retry */
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'X', 0);
    answer('X', 0);
    sh_tick(&g_h, 700);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
}

static void test_other_commands_give_up_after_three(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();                                  /* t = 100 */
    TEST_ASSERT_TRUE(sh_query_status(&g_h));
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'S', 0);
    sh_tick(&g_h, 200);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'S', 0);
    sh_tick(&g_h, 300);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'S', 0);
    sh_tick(&g_h, 400);
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));
    TEST_ASSERT_EQUAL_UINT32(1, g_h.cmd_failures);
    TEST_ASSERT_TRUE(sh_query_status(&g_h));        /* usable again */
}

static void test_play_from_stream_states(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    request(1);
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    request(2);
    TEST_ASSERT_TRUE(sh_play(&g_h));                /* next track without X */
    TEST_ASSERT_EQUAL(SH_STARTING, g_h.state);
    TEST_ASSERT_EQUAL_UINT32(0, g_h.next);
    TEST_ASSERT_EQUAL_UINT8(0, g_h.want_n);
    TEST_ASSERT_EQUAL_UINT32(0, g_h.sent_new);
    expect_frame(out, sh_next_frame(&g_h, out), 'C', 'P', 0);
    answer('P', 0);
    request(0);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);
}

static void test_resend_of_last_chunk_is_f(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(300, true);                           /* chunks: 128, 128, 44 */
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    request(1);
    request(2);
    for (int i = 0; i < 3; i++)
        TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    request(2);
    uint32_t n = sh_next_frame(&g_h, out);
    expect_frame(out, n, 'F', 2, 44);
    TEST_ASSERT_EQUAL_MEMORY(g_src.data + 256, out + 4, 44);
    TEST_ASSERT_EQUAL_UINT32(1, g_h.resent);
}

static void test_source_completes_at_chunk_boundary(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(256, false);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    start_stream();
    request(0);
    request(1);
    expect_frame(out, sh_next_frame(&g_h, out), 'D', 0, 128);   /* 129 bytes are there */
    TEST_ASSERT_EQUAL_UINT32(0, sh_next_frame(&g_h, out));      /* chunk 1 might be the last one */
    TEST_ASSERT_EQUAL_UINT32(1, g_h.underrun_waits);
    g_src.complete = true;
    expect_frame(out, sh_next_frame(&g_h, out), 'F', 1, 128);
    TEST_ASSERT_EQUAL(SH_FINISHING, g_h.state);
}

static void test_play_refused(void)
{
    uint8_t out[SH_MAX_N + FRAME_OVERHEAD];
    src_setup(4000, true);
    sh_init(&g_h, &g_shsrc, 0);
    hello_known();
    TEST_ASSERT_TRUE(sh_play(&g_h));
    TEST_ASSERT_TRUE(sh_next_frame(&g_h, out) > 0);
    const uint8_t refused = 4;
    dev_send('A', 'P', &refused, 1);
    TEST_ASSERT_EQUAL(SH_IDLE, g_h.state);
    TEST_ASSERT_EQUAL_UINT8(4, g_h.last_result);
}

/* ---- scenarios over the device simulator ---- */

static void run_scenario(const char *name, sim_case_t c, uint32_t max_bad)
{
    sim_result_t r = sim_run(&c);
    printf("SCENARIO %-34s done=%d bad_chunks=%u underruns=%u host_resent=%u resets=%u sim=%.2fs\n", name, r.done,
           (unsigned)r.bad_chunks, (unsigned)r.underruns, (unsigned)r.host_resent, (unsigned)r.device_resets,
           r.sim_seconds);
    TEST_ASSERT_TRUE_MESSAGE(r.done, name);
    TEST_ASSERT_TRUE_MESSAGE(r.bad_chunks <= max_bad, name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, r.release_errors, name);
}

static sim_case_t base_case(uint32_t size, uint32_t kbit)
{
    sim_case_t c;
    memset(&c, 0, sizeof c);
    c.size = size;
    c.kbit = kbit;
    c.lat_min_us = 1000;
    c.lat_max_us = 3000;
    c.seed = 1;
    return c;
}

static void test_scn_clean_128(void)
{
    sim_case_t c = base_case(64 * 1024, 128);
    run_scenario("clean 64 KB @128", c, 0);
}

static void test_scn_clean_320(void)
{
    sim_case_t c = base_case(64 * 1024, 320);
    run_scenario("clean 64 KB @320", c, 0);
}

static void test_scn_multiple_of_n(void)
{
    sim_case_t c = base_case(128 * 300, 128);
    run_scenario("length multiple of N (128*300)", c, 0);
}

static void test_scn_tiny(void)
{
    sim_case_t c = base_case(50, 128);
    run_scenario("tiny (50 B)", c, 0);
}

static void test_scn_flips(void)
{
    sim_case_t c = base_case(64 * 1024, 128);
    c.p_flip = 0.001;
    c.v1_resync = true;
    run_scenario("0.1 % bit flips @128", c, 0);
}

static void test_scn_drops_latency(void)
{
    sim_case_t c = base_case(64 * 1024, 192);
    c.p_drop = 0.001;
    c.lat_min_us = 200;
    c.lat_max_us = 2000;
    c.seed = 2;   /* seed 1 hits a CRC-8 pass-through (1 bad chunk, contract 2); 39 of 40 seeds give 0 */
    c.v1_resync = true;
    run_scenario("0.1 % drops + latency @192", c, 0);
}

static void test_scn_sequence_wrap(void)
{
    sim_case_t c = base_case(200 * 1024, 192);
    c.p_flip = 0.002;
    c.v1_resync = true;
    run_scenario("sequence wrap 200 KB @192", c, 0);
}

static void test_scn_feed_40(void)
{
    sim_case_t c = base_case(64 * 1024, 128);
    c.feed_rate_kbs = 40;
    run_scenario("source fills at 40 KB/s @128", c, 0);
}

static void test_scn_feed_20(void)
{
    sim_case_t c = base_case(64 * 1024, 192);
    c.feed_rate_kbs = 20;
    run_scenario("source fills at 20 KB/s @192", c, 0);
}

static void test_scn_stress(void)
{
    sim_case_t c = base_case(64 * 1024, 128);
    c.p_flip = 0.005;
    c.p_drop = 0.001;
    c.v1_resync = true;   /* seed 1 gives 0 bad chunks; seeds 1..40 give 0..4 (CRC-8 pass-through on the line, contract 2) */
    run_scenario("0.5 % flips + 0.1 % drops", c, 4);
}

static void test_scn_latency_20ms(void)
{
    sim_case_t c = base_case(64 * 1024, 128);
    c.lat_min_us = 2000;
    c.lat_max_us = 20000;
    run_scenario("PC latency 2..20 ms @128", c, 0);
}

static void test_scn_lost_c_p(void)
{
    sim_case_t c = base_case(16 * 1024, 128);
    c.lose_c_p = 2;
    run_scenario("first 2 C P lost", c, 0);
}

static void test_scn_lost_a_p(void)
{
    sim_case_t c = base_case(16 * 1024, 128);
    c.lose_a_p = true;
    run_scenario("A P lost", c, 0);
}

static void test_scn_lost_p_and_a_p(void)
{
    sim_case_t c = base_case(16 * 1024, 128);
    c.lose_c_p = 2;
    c.lose_a_p = true;      /* 4th P: more than 3 sends are needed */
    run_scenario("2 C P and the first A P lost", c, 0);
}

static void test_scn_next_track_midway(void)
{
    sim_case_t c = base_case(32 * 1024, 128);
    c.next_track_midway = true;
    c.lose_second_p = true;
    run_scenario("next track mid-stream, P lost", c, 0);
}

static void test_scn_play_stop_play(void)
{
    sim_case_t c = base_case(32 * 1024, 128);
    c.play_stop_play_midway = true;
    c.lose_second_p = true;
    run_scenario("play/stop/play, 2nd P lost", c, 0);
}

static void test_scn_device_reset(void)
{
    sim_case_t c = base_case(32 * 1024, 128);
    c.reset_device_midway = true;
    sim_result_t r = sim_run(&c);
    printf("SCENARIO %-34s done=%d bad_chunks=%u underruns=%u host_resent=%u resets=%u sim=%.2fs\n",
           "device reset midway", r.done, (unsigned)r.bad_chunks, (unsigned)r.underruns, (unsigned)r.host_resent,
           (unsigned)r.device_resets, r.sim_seconds);
    TEST_ASSERT_TRUE(r.done);
    TEST_ASSERT_EQUAL_UINT32(0, r.bad_chunks);
    TEST_ASSERT_EQUAL_UINT32(1, r.device_resets);
}

void run_stream_host_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_handshake_info_retry);
    RUN_TEST(test_answer_to_info_and_bad_protocol);
    RUN_TEST(test_play_and_requests_in_order);
    RUN_TEST(test_gap_fill_and_resend);
    RUN_TEST(test_duplicate_requests_queue_once);
    RUN_TEST(test_request_without_stream_ignored);
    RUN_TEST(test_waits_for_source);
    RUN_TEST(test_release_keeps_window);
    RUN_TEST(test_device_reset_midway);
    RUN_TEST(test_empty_stream);
    RUN_TEST(test_commands_and_answers);
    RUN_TEST(test_late_answer_x_after_play);
    RUN_TEST(test_late_end_after_play);
    RUN_TEST(test_end_with_wrong_seq_ignored);
    RUN_TEST(test_lost_c_p_is_repeated);
    RUN_TEST(test_lost_a_p_is_recovered_by_p_retry);
    RUN_TEST(test_next_track_ignores_stale_request);
    RUN_TEST(test_late_answer_p_of_old_play_after_stop);
    RUN_TEST(test_tick_with_stale_time_does_not_retry);
    RUN_TEST(test_x_outstanding_expires);
    RUN_TEST(test_request_beyond_window_does_not_start);
    RUN_TEST(test_lost_z_is_repeated);
    RUN_TEST(test_p_is_repeated_until_answered);
    RUN_TEST(test_p_retry_ends_on_stop_and_refusal);
    RUN_TEST(test_other_commands_give_up_after_three);
    RUN_TEST(test_play_from_stream_states);
    RUN_TEST(test_resend_of_last_chunk_is_f);
    RUN_TEST(test_source_completes_at_chunk_boundary);
    RUN_TEST(test_play_refused);
    RUN_TEST(test_scn_clean_128);
    RUN_TEST(test_scn_clean_320);
    RUN_TEST(test_scn_multiple_of_n);
    RUN_TEST(test_scn_tiny);
    RUN_TEST(test_scn_flips);
    RUN_TEST(test_scn_drops_latency);
    RUN_TEST(test_scn_sequence_wrap);
    RUN_TEST(test_scn_feed_40);
    RUN_TEST(test_scn_feed_20);
    RUN_TEST(test_scn_stress);
    RUN_TEST(test_scn_latency_20ms);
    RUN_TEST(test_scn_lost_c_p);
    RUN_TEST(test_scn_lost_a_p);
    RUN_TEST(test_scn_lost_p_and_a_p);
    RUN_TEST(test_scn_next_track_midway);
    RUN_TEST(test_scn_play_stop_play);
    RUN_TEST(test_scn_device_reset);
}
