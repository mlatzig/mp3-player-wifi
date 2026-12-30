#include <string.h>

#include "mp3pw/setup.h"
#include "test_suites.h"
#include "unity.h"

static setup_t s;
static char out[512];

static setup_result_t run(const char *line)
{
    return setup_line(&s, line, out, sizeof out);
}

static void begin_defaults(void)
{
    mp3pw_config_t c;
    config_defaults(&c);
    setup_begin(&s, &c);
}

static void test_show_defaults(void)
{
    begin_defaults();
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run("C"));
    TEST_ASSERT_EQUAL_STRING("SSID     : (none)\r\n"
                             "Password : (none)\r\n"
                             "Address  : DHCP\r\n"
                             "Hostname : mp3player\r\n", out);
}

static void test_set_wifi_static_hostname_and_show(void)
{
    begin_defaults();
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run("W My Net"));
    TEST_ASSERT_EQUAL_STRING("SSID set\r\n", out);
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run("p secret123"));
    TEST_ASSERT_EQUAL_STRING("Password set\r\n", out);
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run("I 192.168.0.52 255.255.255.0 192.168.0.1"));
    TEST_ASSERT_EQUAL_STRING("Static address set\r\n", out);
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run("N player"));
    TEST_ASSERT_EQUAL_STRING("Hostname set\r\n", out);
    run("C");
    TEST_ASSERT_EQUAL_STRING("SSID     : My Net\r\n"
                             "Password : ********* (9 characters)\r\n"
                             "Address  : 192.168.0.52 / 255.255.255.0, gateway 192.168.0.1, DNS 192.168.0.1\r\n"
                             "Hostname : player\r\n", out);
    TEST_ASSERT_FALSE(s.cfg.dhcp);
    TEST_ASSERT_EQUAL_STRING("secret123", s.cfg.pass);
}

static void test_dns_explicit_and_dhcp_back(void)
{
    begin_defaults();
    run("I 10.0.0.5 255.0.0.0 10.0.0.1 10.0.0.53");
    const uint8_t dns[4] = { 10, 0, 0, 53 };
    TEST_ASSERT_EQUAL_UINT8_ARRAY(dns, s.cfg.dns, 4);
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run("D"));
    TEST_ASSERT_EQUAL_STRING("DHCP on\r\n", out);
    TEST_ASSERT_TRUE(s.cfg.dhcp);
}

static void test_clear_ssid_and_password(void)
{
    begin_defaults();
    run("W Net");
    run("P secret123");
    run("W");
    TEST_ASSERT_EQUAL_STRING("SSID cleared\r\n", out);
    run("P");
    TEST_ASSERT_EQUAL_STRING("Password cleared\r\n", out);
    TEST_ASSERT_EQUAL_STRING("", s.cfg.ssid);
    TEST_ASSERT_EQUAL_STRING("", s.cfg.pass);
}

static void test_errors_leave_config_unchanged(void)
{
    begin_defaults();
    run("P short");
    TEST_ASSERT_EQUAL_STRING("Error: password must be empty or 8..63 printable characters\r\n", out);
    run("W 123456789012345678901234567890123");
    TEST_ASSERT_EQUAL_STRING("Error: SSID must be 0..32 printable characters\r\n", out);
    run("I 192.168.0.300 255.255.255.0 192.168.0.1");
    TEST_ASSERT_EQUAL_STRING("Error: usage I <ip> <mask> <gateway> [<dns>]\r\n", out);
    run("I 192.168.0.5");
    TEST_ASSERT_EQUAL_STRING("Error: usage I <ip> <mask> <gateway> [<dns>]\r\n", out);
    run("N Bad_Name");
    TEST_ASSERT_EQUAL_STRING("Error: hostname must be 1..31 of a-z 0-9 -, not starting or ending with -\r\n", out);
    mp3pw_config_t d;
    config_defaults(&d);
    TEST_ASSERT_EQUAL_MEMORY(&d, &s.cfg, sizeof d);
}

static void test_unknown_empty_help(void)
{
    begin_defaults();
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run(""));
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_EQUAL(SETUP_CONTINUE, run("   "));
    TEST_ASSERT_EQUAL_STRING("", out);
    run("Z");
    TEST_ASSERT_EQUAL_STRING("Unknown command, ? = help\r\n", out);
    run("Wfoo");   /* no space after the letter */
    TEST_ASSERT_EQUAL_STRING("Unknown command, ? = help\r\n", out);
    run("?");
    TEST_ASSERT_EQUAL_STRING("C               show settings\r\n"
                             "W <ssid>        WiFi network (W alone: none)\r\n"
                             "P <password>    WiFi password (P alone: open network)\r\n"
                             "D               DHCP\r\n"
                             "I <ip> <mask> <gateway> [<dns>]  static address\r\n"
                             "N <hostname>    host name (a-z 0-9 -)\r\n"
                             "X               save and restart\r\n"
                             "Q               leave without saving\r\n", out);
}

static void test_save_and_quit(void)
{
    begin_defaults();
    TEST_ASSERT_EQUAL(SETUP_SAVE, run("x"));
    TEST_ASSERT_EQUAL_STRING("Saving and restarting\r\n", out);
    TEST_ASSERT_EQUAL(SETUP_QUIT, run(" q"));
    TEST_ASSERT_EQUAL_STRING("Leaving setup without saving\r\n", out);
}

static void test_output_truncated_and_terminated(void)
{
    char small[8];
    begin_defaults();
    setup_line(&s, "?", small, sizeof small);
    TEST_ASSERT_EQUAL_size_t(7, strlen(small));
}

static void test_static_address_must_fit(void)
{
    begin_defaults();
    run("I 192.168.0.52 255.255.255.0 192.168.1.1");
    TEST_ASSERT_EQUAL_STRING("Error: address, mask and gateway do not fit together\r\n", out);
    run("I 0.0.0.0 0.0.0.0 0.0.0.0");
    TEST_ASSERT_EQUAL_STRING("Error: address, mask and gateway do not fit together\r\n", out);
    TEST_ASSERT_TRUE(s.cfg.dhcp);
}

void run_setup_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_show_defaults);
    RUN_TEST(test_set_wifi_static_hostname_and_show);
    RUN_TEST(test_dns_explicit_and_dhcp_back);
    RUN_TEST(test_clear_ssid_and_password);
    RUN_TEST(test_errors_leave_config_unchanged);
    RUN_TEST(test_unknown_empty_help);
    RUN_TEST(test_save_and_quit);
    RUN_TEST(test_output_truncated_and_terminated);
    RUN_TEST(test_static_address_must_fit);
}
