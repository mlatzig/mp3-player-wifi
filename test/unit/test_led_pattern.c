#include "mp3pw/led_pattern.h"
#include "test_suites.h"
#include "unity.h"

static void test_off_and_on_are_constant(void)
{
    for (uint32_t t = 0; t < 5000; t += 37) {
        TEST_ASSERT_FALSE(led_pattern_level(MP3PW_LED_OFF, 0, t));
        TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_ON, 0, t));
    }
}

static void test_heartbeat_100ms_per_second(void)
{
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_HEARTBEAT, 0, 0));
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_HEARTBEAT, 0, 99));
    TEST_ASSERT_FALSE(led_pattern_level(MP3PW_LED_HEARTBEAT, 0, 100));
    TEST_ASSERT_FALSE(led_pattern_level(MP3PW_LED_HEARTBEAT, 0, 999));
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_HEARTBEAT, 0, 1000));
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_HEARTBEAT, 0, 123456000));
}

static void test_blink_fast_250_250(void)
{
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_BLINK_FAST, 0, 0));
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_BLINK_FAST, 0, 249));
    TEST_ASSERT_FALSE(led_pattern_level(MP3PW_LED_BLINK_FAST, 0, 250));
    TEST_ASSERT_FALSE(led_pattern_level(MP3PW_LED_BLINK_FAST, 0, 499));
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_BLINK_FAST, 0, 500));
}

static unsigned count_pulses(uint8_t code)
{
    /* one full period: code * 400 ms + 1000 ms; count rising edges at 1 ms resolution */
    uint32_t period = (uint32_t)code * 400u + 1000u;
    unsigned pulses = 0;
    bool prev = false;
    for (uint32_t t = 0; t < period; t++) {
        bool lvl = led_pattern_level(MP3PW_LED_ERROR, code, t);
        if (lvl && !prev)
            pulses++;
        prev = lvl;
    }
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_ERROR, code, period)); /* next period starts with a pulse */
    return pulses;
}

static void test_error_code_gives_n_pulses_then_pause(void)
{
    TEST_ASSERT_EQUAL_UINT(1, count_pulses(1));
    TEST_ASSERT_EQUAL_UINT(3, count_pulses(3));
    TEST_ASSERT_EQUAL_UINT(9, count_pulses(9));
    /* code 2: on 0..199, off 200..399, on 400..599, off 600..1799 */
    TEST_ASSERT_TRUE(led_pattern_level(MP3PW_LED_ERROR, 2, 450));
    TEST_ASSERT_FALSE(led_pattern_level(MP3PW_LED_ERROR, 2, 650));
    TEST_ASSERT_FALSE(led_pattern_level(MP3PW_LED_ERROR, 2, 1799));
}

static void test_error_code_is_clamped(void)
{
    for (uint32_t t = 0; t < 5000; t += 13) {
        TEST_ASSERT_EQUAL(led_pattern_level(MP3PW_LED_ERROR, 1, t), led_pattern_level(MP3PW_LED_ERROR, 0, t));
        TEST_ASSERT_EQUAL(led_pattern_level(MP3PW_LED_ERROR, 9, t), led_pattern_level(MP3PW_LED_ERROR, 200, t));
    }
}

void run_led_pattern_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_off_and_on_are_constant);
    RUN_TEST(test_heartbeat_100ms_per_second);
    RUN_TEST(test_blink_fast_250_250);
    RUN_TEST(test_error_code_gives_n_pulses_then_pause);
    RUN_TEST(test_error_code_is_clamped);
}
