#include <string.h>

#include "mp3pw/ring.h"
#include "test_suites.h"
#include "unity.h"

static uint8_t mem[16];
static ring_t r;

static void test_write_read_release(void)
{
    ring_init(&r, mem, sizeof mem);
    TEST_ASSERT_EQUAL_UINT32(16, ring_free(&r));
    TEST_ASSERT_EQUAL_UINT32(10, ring_write(&r, (const uint8_t *)"0123456789", 10));
    TEST_ASSERT_EQUAL_UINT32(6, ring_free(&r));
    uint8_t d[8] = { 0 };
    TEST_ASSERT_EQUAL_UINT32(4, ring_read(&r, 3, d, 4));
    TEST_ASSERT_EQUAL_MEMORY("3456", d, 4);
    TEST_ASSERT_EQUAL_UINT32(0, ring_read(&r, 8, d, 4));    /* beyond head */
    ring_release(&r, 5);
    TEST_ASSERT_EQUAL_UINT32(5, ring_tail(&r));
    TEST_ASSERT_EQUAL_UINT32(0, ring_read(&r, 4, d, 2));    /* before tail */
    TEST_ASSERT_EQUAL_UINT32(11, ring_free(&r));
}

static void test_wraps_around_buffer(void)
{
    ring_init(&r, mem, sizeof mem);
    uint8_t src[40], d[40];
    for (int i = 0; i < 40; i++)
        src[i] = (uint8_t)i;
    TEST_ASSERT_EQUAL_UINT32(12, ring_write(&r, src, 12));
    ring_release(&r, 12);
    TEST_ASSERT_EQUAL_UINT32(16, ring_write(&r, src + 12, 20));   /* only 16 fit */
    TEST_ASSERT_EQUAL_UINT32(16, ring_read(&r, 12, d, 16));
    TEST_ASSERT_EQUAL_MEMORY(src + 12, d, 16);
    TEST_ASSERT_EQUAL_UINT32(28, ring_head(&r));
}

static void test_release_is_clamped_and_reset(void)
{
    ring_init(&r, mem, sizeof mem);
    ring_write(&r, (const uint8_t *)"abcd", 4);
    ring_release(&r, 100);
    TEST_ASSERT_EQUAL_UINT32(4, ring_tail(&r));
    ring_release(&r, 1);
    TEST_ASSERT_EQUAL_UINT32(4, ring_tail(&r));
    ring_reset(&r);
    TEST_ASSERT_EQUAL_UINT32(0, ring_head(&r));
    TEST_ASSERT_EQUAL_UINT32(16, ring_free(&r));
}

static void test_offsets_wrap_at_32_bit(void)
{
    ring_init(&r, mem, sizeof mem);
    r.head = r.tail = 0xFFFFFFF8u;       /* white-box: positions just below the 32-bit wrap */
    uint8_t d[12];
    TEST_ASSERT_EQUAL_UINT32(12, ring_write(&r, (const uint8_t *)"ABCDEFGHIJKL", 12));
    TEST_ASSERT_EQUAL_UINT32(12, ring_read(&r, 0xFFFFFFF8u, d, 12));
    TEST_ASSERT_EQUAL_MEMORY("ABCDEFGHIJKL", d, 12);
    TEST_ASSERT_EQUAL_UINT32(4, ring_head(&r));
}

void run_ring_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_write_read_release);
    RUN_TEST(test_wraps_around_buffer);
    RUN_TEST(test_release_is_clamped_and_reset);
    RUN_TEST(test_offsets_wrap_at_32_bit);
}
