#include <string.h>

#include "mp3pw/config.h"
#include "test_suites.h"
#include "unity.h"

static void test_crc32_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, config_crc32((const uint8_t *)"123456789", 9));
}

static void test_defaults(void)
{
    mp3pw_config_t c;
    memset(&c, 0xAA, sizeof c);
    config_defaults(&c);
    TEST_ASSERT_EQUAL_STRING("", c.ssid);
    TEST_ASSERT_EQUAL_STRING("", c.pass);
    TEST_ASSERT_TRUE(c.dhcp);
    TEST_ASSERT_EQUAL_STRING("mp3player", c.hostname);
    const uint8_t ip[4] = { 192, 168, 0, 50 }, mask[4] = { 255, 255, 255, 0 }, gw[4] = { 192, 168, 0, 1 };
    TEST_ASSERT_EQUAL_UINT8_ARRAY(ip, c.ip, 4);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(mask, c.mask, 4);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(gw, c.gw, 4);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(gw, c.dns, 4);
}

static void sample(mp3pw_config_t *c)
{
    config_defaults(c);
    strcpy(c->ssid, "My Net");
    strcpy(c->pass, "secret123");
    c->dhcp = false;
    const uint8_t ip[4] = { 192, 168, 0, 52 };
    memcpy(c->ip, ip, 4);
    strcpy(c->hostname, "player");
}

static void test_record_layout(void)
{
    mp3pw_config_t c;
    uint8_t r[MP3PW_CFG_RECORD];
    sample(&c);
    memset(r, 0x55, sizeof r);
    config_pack(&c, r);
    TEST_ASSERT_EQUAL_MEMORY("M3PC", r, 4);
    TEST_ASSERT_EQUAL_UINT8(1, r[4]);
    TEST_ASSERT_EQUAL_UINT8(0, r[5]);
    TEST_ASSERT_EQUAL_UINT8(0x00, r[6]);
    TEST_ASSERT_EQUAL_UINT8(0x01, r[7]);            /* 256 little-endian */
    TEST_ASSERT_EQUAL_UINT8(0, r[8]);               /* DHCP off */
    TEST_ASSERT_EQUAL_UINT8(52, r[15]);
    TEST_ASSERT_EQUAL_STRING("My Net", (const char *)&r[28]);
    TEST_ASSERT_EQUAL_STRING("secret123", (const char *)&r[61]);
    TEST_ASSERT_EQUAL_STRING("player", (const char *)&r[125]);
    for (int i = 157; i < 252; i++)
        TEST_ASSERT_EQUAL_UINT8(0, r[i]);
    uint32_t crc = config_crc32(r, 252);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)crc, r[252]);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)(crc >> 24), r[255]);
}

static void test_pack_unpack_roundtrip(void)
{
    mp3pw_config_t a, b;
    uint8_t r[MP3PW_CFG_RECORD];
    sample(&a);
    config_pack(&a, r);
    TEST_ASSERT_TRUE(config_unpack(r, sizeof r, &b));
    TEST_ASSERT_EQUAL_STRING(a.ssid, b.ssid);
    TEST_ASSERT_EQUAL_STRING(a.pass, b.pass);
    TEST_ASSERT_EQUAL(a.dhcp, b.dhcp);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(a.ip, b.ip, 4);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(a.mask, b.mask, 4);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(a.gw, b.gw, 4);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(a.dns, b.dns, 4);
    TEST_ASSERT_EQUAL_STRING(a.hostname, b.hostname);
}

static void test_unpack_rejects_bad_records(void)
{
    mp3pw_config_t c, good;
    uint8_t r[MP3PW_CFG_RECORD];
    sample(&good);

    memset(r, 0xFF, sizeof r);                       /* erased flash */
    TEST_ASSERT_FALSE(config_unpack(r, sizeof r, &c));
    TEST_ASSERT_EQUAL_STRING("mp3player", c.hostname);   /* defaults */

    config_pack(&good, r);
    TEST_ASSERT_FALSE(config_unpack(r, sizeof r - 1, &c));   /* length */

    config_pack(&good, r);
    r[0] = 'X';
    TEST_ASSERT_FALSE(config_unpack(r, sizeof r, &c));       /* magic (CRC also wrong) */

    config_pack(&good, r);
    r[30] ^= 1;
    TEST_ASSERT_FALSE(config_unpack(r, sizeof r, &c));       /* CRC */

    config_pack(&good, r);
    r[4] = 2;                                                /* version 2, CRC fixed up */
    uint32_t crc = config_crc32(r, 252);
    for (int i = 0; i < 4; i++)
        r[252 + i] = (uint8_t)(crc >> (8 * i));
    TEST_ASSERT_FALSE(config_unpack(r, sizeof r, &c));

    config_pack(&good, r);
    memcpy(&r[125], "Bad_Host", 9);                          /* invalid hostname, CRC fixed up */
    crc = config_crc32(r, 252);
    for (int i = 0; i < 4; i++)
        r[252 + i] = (uint8_t)(crc >> (8 * i));
    TEST_ASSERT_FALSE(config_unpack(r, sizeof r, &c));

    mp3pw_config_t bad = good;                               /* static, non-contiguous mask, valid CRC */
    bad.dhcp = false;
    const uint8_t badmask[4] = { 255, 0, 255, 0 };
    memcpy(bad.mask, badmask, 4);
    config_pack(&bad, r);
    TEST_ASSERT_FALSE(config_unpack(r, sizeof r, &c));
}

static void test_validators(void)
{
    TEST_ASSERT_TRUE(config_valid_ssid(""));
    TEST_ASSERT_TRUE(config_valid_ssid("FRITZ!Box 7590"));
    TEST_ASSERT_TRUE(config_valid_ssid("12345678901234567890123456789012"));
    TEST_ASSERT_FALSE(config_valid_ssid("123456789012345678901234567890123"));
    TEST_ASSERT_FALSE(config_valid_ssid("tab\there"));

    TEST_ASSERT_TRUE(config_valid_pass(""));
    TEST_ASSERT_TRUE(config_valid_pass("12345678"));
    TEST_ASSERT_FALSE(config_valid_pass("1234567"));
    TEST_ASSERT_TRUE(config_valid_pass("123456789012345678901234567890123456789012345678901234567890123"));
    TEST_ASSERT_FALSE(config_valid_pass("1234567890123456789012345678901234567890123456789012345678901234"));

    TEST_ASSERT_TRUE(config_valid_hostname("mp3player"));
    TEST_ASSERT_TRUE(config_valid_hostname("a-1"));
    TEST_ASSERT_FALSE(config_valid_hostname(""));
    TEST_ASSERT_FALSE(config_valid_hostname("-a"));
    TEST_ASSERT_FALSE(config_valid_hostname("a-"));
    TEST_ASSERT_FALSE(config_valid_hostname("Upper"));
    TEST_ASSERT_FALSE(config_valid_hostname("under_score"));
    TEST_ASSERT_FALSE(config_valid_hostname("12345678901234567890123456789012"));   /* 32 chars */
}

static void test_ip_parse_and_text(void)
{
    uint8_t ip[4] = { 9, 9, 9, 9 };
    char t[16];
    TEST_ASSERT_TRUE(config_parse_ip("192.168.0.52", ip));
    config_ip_text(ip, t);
    TEST_ASSERT_EQUAL_STRING("192.168.0.52", t);
    TEST_ASSERT_TRUE(config_parse_ip("0.0.0.0", ip));
    TEST_ASSERT_TRUE(config_parse_ip("255.255.255.255", ip));
    uint8_t keep[4] = { 1, 2, 3, 4 };
    memcpy(ip, keep, 4);
    TEST_ASSERT_FALSE(config_parse_ip("256.1.1.1", ip));
    TEST_ASSERT_FALSE(config_parse_ip("1.2.3", ip));
    TEST_ASSERT_FALSE(config_parse_ip("1.2.3.4.5", ip));
    TEST_ASSERT_FALSE(config_parse_ip("1..3.4", ip));
    TEST_ASSERT_FALSE(config_parse_ip("1.2.3.4 ", ip));
    TEST_ASSERT_FALSE(config_parse_ip("1.2.3.1234", ip));
    TEST_ASSERT_FALSE(config_parse_ip("a.b.c.d", ip));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(keep, ip, 4);
}

static void test_valid_static(void)
{
    const uint8_t m24[4] = { 255, 255, 255, 0 }, m30[4] = { 255, 255, 255, 252 };
    const uint8_t ip[4] = { 192, 168, 0, 52 }, gw[4] = { 192, 168, 0, 1 };
    TEST_ASSERT_TRUE(config_valid_static(ip, m24, gw));
    const uint8_t ip2[4] = { 10, 0, 0, 1 }, gw2[4] = { 10, 0, 0, 2 };
    TEST_ASSERT_TRUE(config_valid_static(ip2, m30, gw2));

    const uint8_t zero[4] = { 0, 0, 0, 0 }, net[4] = { 192, 168, 0, 0 }, bc[4] = { 192, 168, 0, 255 };
    const uint8_t other[4] = { 192, 168, 1, 1 };
    const uint8_t holes[4] = { 255, 0, 255, 0 }, m32[4] = { 255, 255, 255, 255 }, m31[4] = { 255, 255, 255, 254 };
    TEST_ASSERT_FALSE(config_valid_static(zero, m24, gw));
    TEST_ASSERT_FALSE(config_valid_static(net, m24, gw));
    TEST_ASSERT_FALSE(config_valid_static(bc, m24, gw));
    TEST_ASSERT_FALSE(config_valid_static(ip, m24, other));
    TEST_ASSERT_FALSE(config_valid_static(ip, m24, bc));
    TEST_ASSERT_FALSE(config_valid_static(ip, m24, ip));
    TEST_ASSERT_FALSE(config_valid_static(ip, holes, gw));
    TEST_ASSERT_FALSE(config_valid_static(ip, zero, gw));
    TEST_ASSERT_FALSE(config_valid_static(ip, m32, gw));
    TEST_ASSERT_FALSE(config_valid_static(ip, m31, gw));
}

void run_config_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_crc32_check_value);
    RUN_TEST(test_defaults);
    RUN_TEST(test_record_layout);
    RUN_TEST(test_pack_unpack_roundtrip);
    RUN_TEST(test_unpack_rejects_bad_records);
    RUN_TEST(test_validators);
    RUN_TEST(test_ip_parse_and_text);
    RUN_TEST(test_valid_static);
}
