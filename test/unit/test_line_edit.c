#include <string.h>

#include "mp3pw/line_edit.h"
#include "test_suites.h"
#include "unity.h"

static line_event_t feed_str(line_edit_t *e, const char *s)
{
    line_event_t ev = LINE_NONE;
    while (*s)
        ev = line_edit_feed(e, (unsigned char)*s++);
    return ev;
}

static void test_printable_echo_and_done_on_cr(void)
{
    line_edit_t e;
    line_edit_reset(&e);
    TEST_ASSERT_EQUAL(LINE_ECHO, line_edit_feed(&e, 'a'));
    TEST_ASSERT_EQUAL(LINE_ECHO, line_edit_feed(&e, ' '));
    TEST_ASSERT_EQUAL(LINE_ECHO, line_edit_feed(&e, 'b'));
    TEST_ASSERT_EQUAL(LINE_DONE, line_edit_feed(&e, '\r'));
    TEST_ASSERT_EQUAL_STRING("a b", e.buf);
}

static void test_crlf_gives_one_line_and_lf_alone_works(void)
{
    line_edit_t e;
    line_edit_reset(&e);
    TEST_ASSERT_EQUAL(LINE_DONE, feed_str(&e, "x\r"));
    TEST_ASSERT_EQUAL(LINE_NONE, line_edit_feed(&e, '\n'));   /* swallowed */
    TEST_ASSERT_EQUAL(LINE_DONE, feed_str(&e, "y\n"));
    TEST_ASSERT_EQUAL_STRING("y", e.buf);
    TEST_ASSERT_EQUAL(LINE_DONE, line_edit_feed(&e, '\n'));    /* empty line */
    TEST_ASSERT_EQUAL_STRING("", e.buf);
}

static void test_backspace_and_delete(void)
{
    line_edit_t e;
    line_edit_reset(&e);
    TEST_ASSERT_EQUAL(LINE_NONE, line_edit_feed(&e, 0x08));    /* empty: nothing to erase */
    feed_str(&e, "abc");
    TEST_ASSERT_EQUAL(LINE_ERASE, line_edit_feed(&e, 0x08));
    TEST_ASSERT_EQUAL(LINE_ERASE, line_edit_feed(&e, 0x7F));
    TEST_ASSERT_EQUAL(LINE_DONE, line_edit_feed(&e, '\r'));
    TEST_ASSERT_EQUAL_STRING("a", e.buf);
}

static void test_full_buffer_and_control_chars_ignored(void)
{
    line_edit_t e;
    line_edit_reset(&e);
    for (int i = 0; i < MP3PW_LINE_MAX; i++)
        TEST_ASSERT_EQUAL(LINE_ECHO, line_edit_feed(&e, 'z'));
    TEST_ASSERT_EQUAL(LINE_NONE, line_edit_feed(&e, 'z'));
    TEST_ASSERT_EQUAL(LINE_NONE, line_edit_feed(&e, 0x1B));
    TEST_ASSERT_EQUAL(LINE_NONE, line_edit_feed(&e, 0x01));
    TEST_ASSERT_EQUAL(LINE_DONE, line_edit_feed(&e, '\r'));
    TEST_ASSERT_EQUAL_size_t(MP3PW_LINE_MAX, strlen(e.buf));
}

void run_line_edit_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_printable_echo_and_done_on_cr);
    RUN_TEST(test_crlf_gives_one_line_and_lf_alone_works);
    RUN_TEST(test_backspace_and_delete);
    RUN_TEST(test_full_buffer_and_control_chars_ignored);
}
