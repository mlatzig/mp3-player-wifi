#include <string.h>

#include "mp3pw/disp.h"
#include "test_suites.h"
#include "unity.h"

static disp_model_t file_model(void)
{
    disp_model_t m;
    memset(&m, 0, sizeof m);
    strcpy(m.version, "1.1.0");
    m.wifi_up = true;
    strcpy(m.ip, "192.168.1.50");
    m.have_file = true;
    m.state = DISP_PLAYING;
    strcpy(m.group, "Krimi");
    m.group_id = 2;
    m.index = 11;
    m.count = 107;
    strcpy(m.name, "Kap 12 - Die lange Nacht im Hafen.mp3");
    m.time_ms = 83000;
    m.dur_ms = 2710000;
    m.volume_att = 3;
    return m;
}

static disp_model_t station_model(void)
{
    disp_model_t m = file_model();
    m.station = true;
    strcpy(m.group, "Radio");
    m.index = 0;
    m.count = 2;
    strcpy(m.name, "NDR 1 Welle Nord.m3u");
    m.time_ms = 0;
    m.dur_ms = 0;
    strcpy(m.radio_state, "playing");
    strcpy(m.title, "Artist - A very long song title that wraps");
    m.buffer_kb = 64;
    return m;
}

static void test_utf8(void)
{
    char out[32];
    disp_utf8("H\xc3\xb6rbuch \xc3\x9f \xe2\x82\xac!", out, sizeof out);   /* "Hörbuch ß €!" */
    TEST_ASSERT_EQUAL_STRING("H\x82rbuch \x86 ?!", out);
    disp_utf8("\xc3\xa4\xc3\xbc\xc3\x84\xc3\x96\xc3\x9c", out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("\x80\x84\x81\x83\x85", out);
    disp_utf8("abcdef", out, 4);
    TEST_ASSERT_EQUAL_STRING("abc", out);
    disp_utf8("x\xc3", out, sizeof out);   /* cut sequence */
    TEST_ASSERT_EQUAL_STRING("x?", out);
}

static void test_layout_file(void)
{
    disp_model_t m = file_model();
    char g[DISP_ROWS][DISP_COLS + 1];
    int16_t bar;
    disp_layout(&m, false, g, &bar);
    TEST_ASSERT_EQUAL_STRING("Krimi        \x10 12/107", g[0]);
    TEST_ASSERT_EQUAL_STRING("Kap 12 - Die lange", g[1]);
    TEST_ASSERT_EQUAL_STRING("Nacht im Hafen", g[2]);
    TEST_ASSERT_EQUAL_STRING("01:23 / 45:10", g[3]);
    TEST_ASSERT_EQUAL_STRING("", g[4]);
    TEST_ASSERT_EQUAL_INT16(30, bar);
    TEST_ASSERT_EQUAL_STRING("Vol -3 dB", g[6]);
    TEST_ASSERT_EQUAL_STRING("192.168.1.50", g[7]);
    for (int r = 0; r < DISP_ROWS; r++)
        TEST_ASSERT_TRUE(strlen(g[r]) <= DISP_COLS);
}

static void test_layout_hours_and_states(void)
{
    disp_model_t m = file_model();
    m.time_ms = 3723000;
    m.dur_ms = 36000000;
    m.state = DISP_PAUSED;
    m.group_id = 0;
    m.group[0] = 0;
    m.volume_att = 0;
    m.wifi_up = false;
    strcpy(m.wifi_text, "connecting");
    char g[DISP_ROWS][DISP_COLS + 1];
    int16_t bar;
    disp_layout(&m, false, g, &bar);
    TEST_ASSERT_EQUAL_STRING("All files    \x11 12/107", g[0]);
    TEST_ASSERT_EQUAL_STRING("1:02:03 / 10:00:00", g[3]);
    TEST_ASSERT_EQUAL_INT16(103, bar);
    TEST_ASSERT_EQUAL_STRING("Vol 0 dB", g[6]);
    TEST_ASSERT_EQUAL_STRING("WiFi connecting", g[7]);
    m.group_id = 3;
    m.state = DISP_STOPPED;
    disp_layout(&m, false, g, &bar);
    TEST_ASSERT_EQUAL_STRING("Group 3      \x12 12/107", g[0]);
}

static void test_layout_long_words_and_no_file(void)
{
    disp_model_t m = file_model();
    strcpy(m.group, "Averylonggroupn");
    strcpy(m.name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345678.MP3");
    char g[DISP_ROWS][DISP_COLS + 1];
    int16_t bar;
    disp_layout(&m, false, g, &bar);
    TEST_ASSERT_EQUAL_STRING("Averylonggro \x10 12/107", g[0]);
    TEST_ASSERT_EQUAL_STRING("ABCDEFGHIJKLMNOPQRSTU", g[1]);
    TEST_ASSERT_EQUAL_STRING("VWXYZ012345678", g[2]);
    m.have_file = false;
    disp_layout(&m, false, g, &bar);
    TEST_ASSERT_EQUAL_STRING("Averylonggroupn", g[0]);
    TEST_ASSERT_EQUAL_STRING("no file", g[1]);
    TEST_ASSERT_EQUAL_STRING("", g[3]);
    TEST_ASSERT_EQUAL_INT16(-1, bar);
}

static void test_layout_station(void)
{
    disp_model_t m = station_model();
    char g[DISP_ROWS][DISP_COLS + 1];
    int16_t bar;
    disp_layout(&m, false, g, &bar);
    TEST_ASSERT_EQUAL_STRING("Radio           \x10 1/2", g[0]);
    TEST_ASSERT_EQUAL_STRING("NDR 1 Welle Nord", g[1]);
    TEST_ASSERT_EQUAL_STRING("", g[2]);
    TEST_ASSERT_EQUAL_STRING("Artist - A very long", g[3]);
    TEST_ASSERT_EQUAL_STRING("song title that wraps", g[4]);
    TEST_ASSERT_EQUAL_STRING("playing 64 KB", g[5]);
    TEST_ASSERT_EQUAL_INT16(-1, bar);
    strcpy(m.radio_state, "retry");
    strcpy(m.radio_error, "connect failed");
    disp_layout(&m, false, g, &bar);
    TEST_ASSERT_EQUAL_STRING("connect failed", g[5]);
}

static void test_layout_boot(void)
{
    disp_model_t m = file_model();
    char g[DISP_ROWS][DISP_COLS + 1];
    int16_t bar;
    disp_layout(&m, true, g, &bar);
    TEST_ASSERT_EQUAL_STRING("MP3-Player-WiFi", g[0]);
    TEST_ASSERT_EQUAL_STRING("v1.1.0", g[1]);
    TEST_ASSERT_EQUAL_STRING("WiFi connected", g[3]);
    TEST_ASSERT_EQUAL_STRING("192.168.1.50", g[4]);
    TEST_ASSERT_EQUAL_INT16(-1, bar);
    m.wifi_up = false;
    strcpy(m.wifi_text, "no WiFi set");
    disp_layout(&m, true, g, &bar);
    TEST_ASSERT_EQUAL_STRING("WiFi no WiFi set", g[3]);
    TEST_ASSERT_EQUAL_STRING("", g[4]);
}

static void test_render(void)
{
    char g[DISP_ROWS][DISP_COLS + 1];
    memset(g, 0, sizeof g);
    uint8_t fb[DISP_FB_BYTES];
    disp_render(g, -1, fb);
    for (int i = 0; i < DISP_FB_BYTES; i++)
        TEST_ASSERT_EQUAL_UINT8(0, fb[i]);
    strcpy(g[0], "I");   /* 'I' = 00 41 7F 41 00 in cell 0 */
    strcpy(g[7], " |");
    disp_render(g, -1, fb);
    TEST_ASSERT_EQUAL_UINT8(0x00, fb[0]);
    TEST_ASSERT_EQUAL_UINT8(0x41, fb[1]);
    TEST_ASSERT_EQUAL_UINT8(0x7F, fb[2]);
    TEST_ASSERT_EQUAL_UINT8(0x41, fb[3]);
    TEST_ASSERT_EQUAL_UINT8(0x00, fb[5]);   /* gap column */
    TEST_ASSERT_EQUAL_UINT8(0x77, fb[7 * 128 + 6 + 2]);
    memset(g, 0, sizeof g);
    disp_render(g, 500, fb);   /* bar in row 4: frame + half filled */
    TEST_ASSERT_NOT_EQUAL(0, fb[4 * 128 + 0]);
    TEST_ASSERT_NOT_EQUAL(0, fb[4 * 128 + 60]);
    TEST_ASSERT_NOT_EQUAL(fb[4 * 128 + 60], fb[4 * 128 + 100]);   /* filled vs empty inside */
}

static void test_boot_then_off(void)
{
    disp_t d;
    disp_model_t m = file_model();
    disp_init(&d, 1000);
    TEST_ASSERT_TRUE(disp_update(&d, &m, 1000));
    TEST_ASSERT_TRUE(d.on);
    TEST_ASSERT_EQUAL_STRING("MP3-Player-WiFi", d.grid[0]);
    m.state = DISP_PAUSED;   /* changes during the boot screen do not wake */
    strcpy(m.name, "other.mp3");
    disp_update(&d, &m, 6000);
    TEST_ASSERT_TRUE(d.on);
    TEST_ASSERT_TRUE(disp_update(&d, &m, 11000));   /* off */
    TEST_ASSERT_FALSE(d.on);
    TEST_ASSERT_FALSE(disp_update(&d, &m, 12000));
    TEST_ASSERT_FALSE(d.on);
}

static void test_change_wakes_then_off(void)
{
    disp_t d;
    disp_model_t m = file_model();
    disp_init(&d, 0);
    disp_update(&d, &m, 0);
    disp_update(&d, &m, DISP_BOOT_MS);
    TEST_ASSERT_FALSE(d.on);
    m.time_ms += 5000;   /* time alone does not wake */
    TEST_ASSERT_FALSE(disp_update(&d, &m, 20000));
    TEST_ASSERT_FALSE(d.on);
    m.volume_att = 6;
    TEST_ASSERT_TRUE(disp_update(&d, &m, 30000));
    TEST_ASSERT_TRUE(d.on);
    TEST_ASSERT_EQUAL_STRING("Vol -6 dB", d.grid[6]);
    m.time_ms += 1000;   /* time ticks while on: new frame */
    TEST_ASSERT_TRUE(disp_update(&d, &m, 31000));
    TEST_ASSERT_FALSE(disp_update(&d, &m, 31500));   /* nothing changed */
    TEST_ASSERT_TRUE(d.on);
    disp_update(&d, &m, 30000 + DISP_WAKE_MS - 1);
    TEST_ASSERT_TRUE(d.on);
    TEST_ASSERT_TRUE(disp_update(&d, &m, 30000 + DISP_WAKE_MS));
    TEST_ASSERT_FALSE(d.on);
    m.index = 12;   /* next file */
    disp_update(&d, &m, 100000);
    TEST_ASSERT_TRUE(d.on);
}

static void test_station_title_does_not_wake_error_does(void)
{
    disp_t d;
    disp_model_t m = station_model();
    disp_init(&d, 0);
    disp_update(&d, &m, 0);
    disp_update(&d, &m, DISP_BOOT_MS);
    TEST_ASSERT_FALSE(d.on);
    strcpy(m.title, "Next song");
    m.buffer_kb = 60;
    disp_update(&d, &m, 20000);
    TEST_ASSERT_FALSE(d.on);
    strcpy(m.radio_state, "retry");
    disp_update(&d, &m, 21000);
    TEST_ASSERT_TRUE(d.on);
    disp_update(&d, &m, 21000 + DISP_WAKE_MS);
    TEST_ASSERT_FALSE(d.on);
    strcpy(m.radio_error, "connect failed");
    disp_update(&d, &m, 90000);
    TEST_ASSERT_TRUE(d.on);
}

static void test_wake_and_wrap(void)
{
    disp_t d;
    disp_model_t m = file_model();
    uint32_t t0 = 0xFFFFF000u;   /* time wraps during the boot screen and the wake period */
    disp_init(&d, t0);
    disp_update(&d, &m, t0);
    disp_wake(&d, t0 + 100);   /* ends the boot screen */
    disp_update(&d, &m, t0 + 200);
    TEST_ASSERT_TRUE(d.on);
    TEST_ASSERT_EQUAL_STRING("Krimi        \x10 12/107", d.grid[0]);
    disp_update(&d, &m, t0 + 100 + DISP_WAKE_MS - 1);
    TEST_ASSERT_TRUE(d.on);
    disp_update(&d, &m, t0 + 100 + DISP_WAKE_MS);
    TEST_ASSERT_FALSE(d.on);
}

void run_disp_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_utf8);
    RUN_TEST(test_layout_file);
    RUN_TEST(test_layout_hours_and_states);
    RUN_TEST(test_layout_long_words_and_no_file);
    RUN_TEST(test_layout_station);
    RUN_TEST(test_layout_boot);
    RUN_TEST(test_render);
    RUN_TEST(test_boot_then_off);
    RUN_TEST(test_change_wakes_then_off);
    RUN_TEST(test_station_title_does_not_wake_error_does);
    RUN_TEST(test_wake_and_wrap);
}
