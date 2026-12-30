#include "mp3pw/net_conn.h"
#include "test_suites.h"
#include "unity.h"

static void test_not_configured_stays_offline(void)
{
    net_conn_t c;
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_start(&c, false, 0));
    TEST_ASSERT_EQUAL(NET_ST_OFFLINE, c.state);
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_DOWN, 100000));
    TEST_ASSERT_EQUAL_STRING("offline", net_state_name(c.state));
}

static void test_connect_success(void)
{
    net_conn_t c;
    TEST_ASSERT_EQUAL(NET_ACT_CONNECT, net_conn_start(&c, true, 1000));
    TEST_ASSERT_EQUAL(NET_ST_CONNECTING, c.state);
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_JOINING, 3000));
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_UP, 4000));
    TEST_ASSERT_EQUAL(NET_ST_CONNECTED, c.state);
    TEST_ASSERT_EQUAL_UINT32(1, c.connects);
    TEST_ASSERT_EQUAL_STRING("connected", net_state_name(c.state));
}

static void test_bad_auth_then_retry_after_30s(void)
{
    net_conn_t c;
    net_conn_start(&c, true, 0);
    TEST_ASSERT_EQUAL(NET_ACT_DISCONNECT, net_conn_update(&c, NET_LINK_BADAUTH, 2000));
    TEST_ASSERT_EQUAL(NET_ST_WAIT_RETRY, c.state);
    TEST_ASSERT_EQUAL(NET_LINK_BADAUTH, c.last_fail);
    TEST_ASSERT_EQUAL_STRING("auth", net_fail_name(c.last_fail));
    /* the very first failure retries after NET_FIRST_RETRY_MS (5 s) */
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_DOWN, 6999));
    TEST_ASSERT_EQUAL(NET_ACT_CONNECT, net_conn_update(&c, NET_LINK_DOWN, 7000));
    TEST_ASSERT_EQUAL(NET_ST_CONNECTING, c.state);
}

static void test_second_failure_waits_30s(void)
{
    net_conn_t c;
    net_conn_start(&c, true, 0);
    net_conn_update(&c, NET_LINK_BADAUTH, 2000);
    TEST_ASSERT_EQUAL(NET_ACT_CONNECT, net_conn_update(&c, NET_LINK_DOWN, 7000));
    TEST_ASSERT_EQUAL(NET_ACT_DISCONNECT, net_conn_update(&c, NET_LINK_BADAUTH, 8000));
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_DOWN, 37999));
    TEST_ASSERT_EQUAL(NET_ACT_CONNECT, net_conn_update(&c, NET_LINK_DOWN, 38000));
}

static void test_fail_text_only_while_not_connected(void)
{
    net_conn_t c;
    net_conn_start(&c, true, 0);
    net_conn_update(&c, NET_LINK_BADAUTH, 1000);
    TEST_ASSERT_EQUAL_STRING("auth", net_conn_fail_text(&c));
    net_conn_update(&c, NET_LINK_DOWN, 6000);   /* retry */
    TEST_ASSERT_EQUAL_STRING("auth", net_conn_fail_text(&c));
    net_conn_update(&c, NET_LINK_UP, 7000);
    TEST_ASSERT_EQUAL(NET_ST_CONNECTED, c.state);
    TEST_ASSERT_EQUAL_STRING("", net_conn_fail_text(&c));
    TEST_ASSERT_EQUAL_STRING("auth", net_fail_name(c.last_fail));
}

static void test_timeout_after_20s(void)
{
    net_conn_t c;
    net_conn_start(&c, true, 5000);
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_JOINING, 24999));
    TEST_ASSERT_EQUAL(NET_ACT_DISCONNECT, net_conn_update(&c, NET_LINK_JOINING, 25000));
    TEST_ASSERT_EQUAL(NET_ST_WAIT_RETRY, c.state);
    TEST_ASSERT_EQUAL(NET_LINK_DOWN, c.last_fail);
    TEST_ASSERT_EQUAL_STRING("timeout/lost", net_fail_name(c.last_fail));
}

static void test_lost_connection_reconnects(void)
{
    net_conn_t c;
    net_conn_start(&c, true, 0);
    net_conn_update(&c, NET_LINK_UP, 100);
    TEST_ASSERT_EQUAL(NET_ACT_DISCONNECT, net_conn_update(&c, NET_LINK_NONET, 60000));
    TEST_ASSERT_EQUAL(NET_ST_WAIT_RETRY, c.state);
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_DOWN, 89999));   /* loss after CONNECTED: 30 s */
    TEST_ASSERT_EQUAL(NET_ACT_CONNECT, net_conn_update(&c, NET_LINK_DOWN, 90000));
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_UP, 92000));
    TEST_ASSERT_EQUAL_UINT32(2, c.connects);
}

static void test_timer_wraparound(void)
{
    net_conn_t c;
    net_conn_start(&c, true, 0xFFFFF000u);
    TEST_ASSERT_EQUAL(NET_ACT_NONE, net_conn_update(&c, NET_LINK_JOINING, 0x00000100u));       /* +4.3 s */
    TEST_ASSERT_EQUAL(NET_ACT_DISCONNECT, net_conn_update(&c, NET_LINK_JOINING, 0x00004000u)); /* +20.5 s */
}

static void test_names(void)
{
    TEST_ASSERT_EQUAL_STRING("connecting", net_state_name(NET_ST_CONNECTING));
    TEST_ASSERT_EQUAL_STRING("waiting", net_state_name(NET_ST_WAIT_RETRY));
    TEST_ASSERT_EQUAL_STRING("no network", net_fail_name(NET_LINK_NONET));
    TEST_ASSERT_EQUAL_STRING("failed", net_fail_name(NET_LINK_FAIL));
    TEST_ASSERT_EQUAL_STRING("", net_fail_name(NET_LINK_UP));
}

void run_net_conn_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_not_configured_stays_offline);
    RUN_TEST(test_connect_success);
    RUN_TEST(test_bad_auth_then_retry_after_30s);
    RUN_TEST(test_second_failure_waits_30s);
    RUN_TEST(test_fail_text_only_while_not_connected);
    RUN_TEST(test_timeout_after_20s);
    RUN_TEST(test_lost_connection_reconnects);
    RUN_TEST(test_timer_wraparound);
    RUN_TEST(test_names);
}
