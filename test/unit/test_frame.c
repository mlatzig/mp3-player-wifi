#include <string.h>

#include "mp3pw/frame.h"
#include "test_suites.h"
#include "unity.h"

static void test_crc_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX8(0xA1, frame_crc8((const uint8_t *)"123456789", 9, 0));
}

static void test_build_request_frame(void)
{
    uint8_t f[8];
    size_t n = frame_build(f, 'R', 3, NULL, 0);
    TEST_ASSERT_EQUAL_size_t(5, n);
    TEST_ASSERT_EQUAL_HEX8(0xA5, f[0]);
    TEST_ASSERT_EQUAL_HEX8('R', f[1]);
    TEST_ASSERT_EQUAL_HEX8(3, f[2]);
    TEST_ASSERT_EQUAL_HEX8(0, f[3]);
    TEST_ASSERT_EQUAL_HEX8(frame_crc8(&f[1], 3, 0), f[4]);
}

static int feed(frame_rx_t *r, const uint8_t *p, size_t n, uint32_t t, frame_t *out)
{
    int got = 0;
    for (size_t i = 0; i < n; i++)
        if (frame_rx_byte(r, p[i], t, out))
            got++;
    return got;
}

static void test_parse_answer_with_garbage_before(void)
{
    uint8_t f[64];
    const uint8_t pl[] = { 0, 1, 128, 8, 'M', 'P' };
    size_t n = frame_build(f + 3, 'A', 'I', pl, sizeof pl);
    f[0] = 0x00; f[1] = 0xA5; f[2] = 0x11;   /* garbage incl. a false SYNC with an unknown type */
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_EQUAL_INT(1, feed(&r, f, n + 3, 0, &out));
    TEST_ASSERT_EQUAL_CHAR('A', out.type);
    TEST_ASSERT_EQUAL_UINT8('I', out.arg);
    TEST_ASSERT_EQUAL_UINT8(6, out.len);
    TEST_ASSERT_EQUAL_MEMORY(pl, out.payload, 6);
}

static void test_crc_error_discarded_and_resync(void)
{
    uint8_t a[8], b[8];
    size_t na = frame_build(a, 'R', 1, NULL, 0);
    size_t nb = frame_build(b, 'R', 2, NULL, 0);
    a[4] ^= 0x01;
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_EQUAL_INT(0, feed(&r, a, na, 0, &out));
    TEST_ASSERT_EQUAL_INT(1, feed(&r, b, nb, 0, &out));
    TEST_ASSERT_EQUAL_UINT8(2, out.arg);
    TEST_ASSERT_TRUE(r.discarded >= 1);
}

static void test_too_long_len_rejected(void)
{
    const uint8_t bad[] = { 0xA5, 'R', 5, 1 };   /* R must have LEN 0 */
    uint8_t ok[8];
    size_t n = frame_build(ok, 'E', 7, NULL, 0);
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_EQUAL_INT(0, feed(&r, bad, sizeof bad, 0, &out));
    TEST_ASSERT_EQUAL_INT(1, feed(&r, ok, n, 0, &out));
    TEST_ASSERT_EQUAL_CHAR('E', out.type);
}

static void test_gap_discards_partial_frame(void)
{
    uint8_t f[8];
    size_t n = frame_build(f, 'R', 9, NULL, 0);
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_FALSE(frame_rx_byte(&r, f[0], 100, &out));
    TEST_ASSERT_FALSE(frame_rx_byte(&r, f[1], 101, &out));
    /* 3 ms gap: partial frame dropped, the rest does not complete a frame */
    TEST_ASSERT_EQUAL_INT(0, feed(&r, f + 2, n - 2, 104, &out));
    TEST_ASSERT_EQUAL_INT(1, feed(&r, f, n, 110, &out));
}

static void test_bogus_header_swallows_real_frame(void)
{
    uint8_t s[64];
    size_t n = 0;
    s[n++] = 0xA5; s[n++] = 'A'; s[n++] = 0; s[n++] = 10;   /* bogus A header, LEN 10 */
    n += frame_build(s + n, 'R', 4, NULL, 0);
    while (n < 15)
        s[n++] = 0x33;                                      /* filler, no SYNC: bogus frame ends with CRC error */
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_EQUAL_INT(1, feed(&r, s, n, 0, &out));
    TEST_ASSERT_EQUAL_CHAR('R', out.type);
    TEST_ASSERT_EQUAL_UINT8(4, out.arg);
    TEST_ASSERT_TRUE(r.discarded >= 1);
}

static void test_doubled_sync(void)
{
    uint8_t s[16];
    s[0] = 0xA5;
    size_t n = 1 + frame_build(s + 1, 'R', 1, NULL, 0);
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_EQUAL_INT(1, feed(&r, s, n, 0, &out));
    TEST_ASSERT_EQUAL_UINT8(1, out.arg);
}

static void test_full_length_payload(void)
{
    uint8_t pl[255], f[FRAME_MAX_LEN + FRAME_OVERHEAD];
    for (int i = 0; i < 255; i++)
        pl[i] = (i == 0xA5) ? 0x5A : (uint8_t)i;
    size_t n = frame_build(f, 'A', 7, pl, 255);
    TEST_ASSERT_EQUAL_size_t(260, n);
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_EQUAL_INT(1, feed(&r, f, n, 0, &out));
    TEST_ASSERT_EQUAL_UINT8(255, out.len);
    TEST_ASSERT_EQUAL_MEMORY(pl, out.payload, 255);
    TEST_ASSERT_EQUAL_UINT32(0, r.discarded);
}

static void test_unknown_type_then_valid_frame(void)
{
    uint8_t s[16] = { 0xA5, 'X' };
    size_t n = 2 + frame_build(s + 2, 'E', 5, NULL, 0);
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_EQUAL_INT(1, feed(&r, s, n, 0, &out));
    TEST_ASSERT_EQUAL_CHAR('E', out.type);
    TEST_ASSERT_EQUAL_UINT8(5, out.arg);
}

static void test_timestamp_wrap(void)
{
    uint8_t f[8];
    size_t n = frame_build(f, 'R', 6, NULL, 0);
    frame_rx_t r;
    frame_t out;
    frame_rx_init(&r);
    TEST_ASSERT_FALSE(frame_rx_byte(&r, f[0], 0xFFFFFFFFu, &out));
    TEST_ASSERT_FALSE(frame_rx_byte(&r, f[1], 0xFFFFFFFFu, &out));
    TEST_ASSERT_FALSE(frame_rx_byte(&r, f[2], 0u, &out));
    TEST_ASSERT_FALSE(frame_rx_byte(&r, f[3], 0u, &out));
    TEST_ASSERT_TRUE(frame_rx_byte(&r, f[n - 1], 0u, &out));
    TEST_ASSERT_EQUAL_UINT8(6, out.arg);
}

static void test_next_drains_pending_frames(void)
{
    uint8_t s[64];
    size_t n = 0;
    s[n++] = 0xA5; s[n++] = 'A'; s[n++] = 0; s[n++] = 10;   /* bogus A header, LEN 10 */
    n += frame_build(s + n, 'R', 4, NULL, 0);
    n += frame_build(s + n, 'R', 5, NULL, 0);
    while (n < 19)
        s[n++] = 0x33;                                      /* bogus frame fails CRC at byte 15 */
    frame_rx_t r;
    frame_t out;
    uint8_t args[4];
    int got = 0;
    frame_rx_init(&r);
    for (size_t i = 0; i < n; i++) {
        bool f = frame_rx_byte(&r, s[i], 0, &out);
        while (f) {
            args[got++] = out.arg;
            f = frame_rx_next(&r, 0, &out);
        }
        if (i == 14)
            TEST_ASSERT_EQUAL_INT(2, got);   /* both frames delivered at the byte that killed the bogus one */
    }
    TEST_ASSERT_EQUAL_INT(2, got);
    TEST_ASSERT_EQUAL_UINT8(4, args[0]);
    TEST_ASSERT_EQUAL_UINT8(5, args[1]);
}

void run_frame_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_next_drains_pending_frames);
    RUN_TEST(test_bogus_header_swallows_real_frame);
    RUN_TEST(test_doubled_sync);
    RUN_TEST(test_full_length_payload);
    RUN_TEST(test_unknown_type_then_valid_frame);
    RUN_TEST(test_timestamp_wrap);
    RUN_TEST(test_crc_check_value);
    RUN_TEST(test_build_request_frame);
    RUN_TEST(test_parse_answer_with_garbage_before);
    RUN_TEST(test_crc_error_discarded_and_resync);
    RUN_TEST(test_too_long_len_rejected);
    RUN_TEST(test_gap_discards_partial_frame);
}
