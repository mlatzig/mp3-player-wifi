#include <string.h>

#include "mp3pw/player.h"
#include "test_suites.h"
#include "unity.h"

/* Synthetic CBR files: MPEG-1 Layer III 128 kbps 48 kHz, no padding -> 384-byte frames of 24 ms, zero payload. */
#define FRAME 384u
#define BPS 16000u   /* bytes per second at 128 kbps */

typedef struct {
    uint16_t slot;
    uint8_t group;
    uint32_t frames;
    uint32_t crc;
    bool present;
    const char *text;   /* station file content (is_stream), NULL = MP3 */
} fake_file_t;

#define NFILES 7
static fake_file_t files[NFILES];
static uint16_t fail_slot = PS_NO_FILE;   /* reads of this slot return -1 (data still copied) */
static bool starve;                        /* reads return 0 bytes */

static void files_reset(void)
{
    /* list order: 3 (g1), 7 (g2), 1 (g1), 9 (g2), 4 (g1) */
    static const fake_file_t init[NFILES] = {
        {3, 1, 2000, 0xA0000003u, true, NULL}, {7, 2, 100, 0xA0000007u, true, NULL},
        {1, 1, 100, 0xA0000001u, true, NULL},  {9, 2, 50, 0xA0000009u, true, NULL},
        {4, 1, 60, 0xA0000004u, true, NULL},
        /* stations, absent unless a test enables them: 20 (g1, m3u) after 4, 21 (g4, pls) */
        {20, 1, 0, 0xA0000020u, false, "#EXTM3U\r\n#EXTINF:-1,Radio\r\nhttp://radio.example/stream\r\n"},
        {21, 4, 0, 0xA0000021u, false, "[playlist]\nNumberOfEntries=1\nFile1=http://p.q:8000/x\nTitle1=X\n"},
    };
    memcpy(files, init, sizeof files);
    fail_slot = PS_NO_FILE;
    starve = false;
}

static fake_file_t *find(uint16_t slot)
{
    for (int i = 0; i < NFILES; i++)
        if (files[i].present && files[i].slot == slot)
            return &files[i];
    return NULL;
}

static uint32_t fsize(uint16_t slot)
{
    return find(slot)->frames * FRAME;
}

static uint16_t f_count(void *ctx)
{
    (void)ctx;
    uint16_t n = 0;
    for (int i = 0; i < NFILES; i++)
        n += files[i].present;
    return n;
}

static uint16_t f_slot_at(void *ctx, uint16_t pos)
{
    (void)ctx;
    for (int i = 0; i < NFILES; i++)
        if (files[i].present && pos-- == 0)
            return files[i].slot;
    return PS_NO_FILE;
}

static bool f_info(void *ctx, uint16_t slot, uint8_t *group, uint32_t *size, uint32_t *name_crc, uint16_t *kbps,
                   uint32_t *dur_ms, bool *is_stream)
{
    (void)ctx;
    fake_file_t *f = find(slot);
    if (!f)
        return false;
    *group = f->group;
    *is_stream = f->text != NULL;
    if (f->text) {
        *size = (uint32_t)strlen(f->text);
        *name_crc = f->crc;
        *kbps = 0;
        *dur_ms = 0;
        return true;
    }
    *size = f->frames * FRAME;
    *name_crc = f->crc;
    *kbps = 128;
    *dur_ms = f->frames * 24u;
    return true;
}

static int32_t f_read(void *ctx, uint16_t slot, uint32_t off, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    static const uint8_t hdr[4] = {0xFF, 0xFB, 0x94, 0x00};
    fake_file_t *f = find(slot);
    if (!f || starve)
        return 0;
    if (f->text) {
        uint32_t tn = (uint32_t)strlen(f->text);
        if (off >= tn)
            return 0;
        if (len > tn - off)
            len = tn - off;
        memcpy(buf, f->text + off, len);
        return (int32_t)len;
    }
    uint32_t size = f->frames * FRAME;
    if (off >= size)
        return 0;
    if (len > size - off)
        len = size - off;
    for (uint32_t i = 0; i < len; i++) {
        uint32_t k = (off + i) % FRAME;
        buf[i] = k < 4 ? hdr[k] : 0;
    }
    return slot == fail_slot ? -1 : (int32_t)len;
}

static const pl_files_t fs = {f_count, f_slot_at, f_info, f_read, NULL};

/* Fake stream */
static struct {
    unsigned start, stop, pause_on, pause_off, volume, finish;
    uint8_t att, att_at_start;
    bool finished, idle_after_finish, idle_now, refuse_start, refuse_pause;
    uint32_t sent;
} sm;

static bool s_start(void *ctx)
{
    (void)ctx;
    sm.start++;
    sm.att_at_start = sm.att;
    if (sm.refuse_start)
        return false;
    sm.finished = false;
    sm.sent = 0;
    return true;
}
static void s_stop(void *ctx)
{
    (void)ctx;
    sm.stop++;
}
static bool s_pause(void *ctx, bool on)
{
    (void)ctx;
    if (sm.refuse_pause)
        return false;
    if (on)
        sm.pause_on++;
    else
        sm.pause_off++;
    return true;
}
static void s_volume(void *ctx, uint8_t att)
{
    (void)ctx;
    sm.volume++;
    sm.att = att;
}
static void s_finish(void *ctx)
{
    (void)ctx;
    sm.finish++;
    sm.finished = true;
}
static bool s_idle(void *ctx)
{
    (void)ctx;
    return sm.idle_now || (sm.finished && sm.idle_after_finish);
}
static uint32_t s_sent(void *ctx)
{
    (void)ctx;
    return sm.sent;
}

static const pl_stream_t ss = {s_start, s_stop, s_pause, s_volume, s_finish, s_idle, s_sent, NULL};

/* Fake radio */
static struct {
    unsigned play, stop;
    char url[256];
    int rc;        /* result of play() */
    bool active;
} rm;

static int r_play(void *ctx, const char *url)
{
    (void)ctx;
    rm.play++;
    strncpy(rm.url, url, sizeof rm.url - 1);
    rm.active = rm.rc == 0;
    return rm.rc;
}
static void r_stop(void *ctx)
{
    (void)ctx;
    rm.stop++;
    rm.active = false;
}
static bool r_active(void *ctx)
{
    (void)ctx;
    return rm.active;
}

static char r_err[32];
static void r_error(void *ctx, const char *msg)
{
    (void)ctx;
    snprintf(r_err, sizeof r_err, "%s", msg);
}

static const pl_radio_t rs = {r_play, r_stop, r_active, NULL, r_error};

/* RAM FRAM for the posstore */
static uint8_t fram[512];
static int m_read(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    memcpy(buf, fram + addr, len);
    return 0;
}
static int m_write(void *ctx, uint32_t addr, const uint8_t *buf, uint32_t len)
{
    (void)ctx;
    memcpy(fram + addr, buf, len);
    return 0;
}
static const ps_mem_t mem = {m_read, m_write, NULL};

static uint8_t ringbuf[65536];
static ring_t ring;
static posstore_t ps;
static player_t pl;

/* Fresh world; remembered place for the given group (others default) */
static void setup_at(uint8_t group, uint16_t slot, uint32_t crc, uint32_t pos)
{
    files_reset();
    memset(&sm, 0, sizeof sm);
    memset(&rm, 0, sizeof rm);
    memset(fram, 0xFF, sizeof fram);
    ring_init(&ring, ringbuf, sizeof ringbuf);
    ps_state_t st;
    ps_load(&ps, &mem, &st);
    st.group = group;
    st.pos[group].slot = slot;
    st.pos[group].name_crc = crc;
    st.pos[group].pos = pos;
    pl_init(&pl, &fs, &ss, &rs, &ps, &st, &ring, 0);
}

static ps_state_t saved(void)
{
    posstore_t q;
    ps_state_t st;
    TEST_ASSERT_TRUE(ps_load(&q, &mem, &st));
    return st;
}

/* The device takes everything in the ring, then the player refills */
static void consume_all(uint32_t now)
{
    sm.sent = ring_head(&ring);
    ring_release(&ring, ring_head(&ring));
    pl_poll(&pl, now);
}

static void test_init_paused_at_remembered_place(void)
{
    setup_at(1, 1, 0xA0000001u, 5000);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(5000, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(5000u * 8u / 128u, pl_time_ms(&pl));
    TEST_ASSERT_EQUAL_UINT32(100u * FRAME, pl.size);
    TEST_ASSERT_EQUAL_UINT16(128, pl.kbps);
    TEST_ASSERT_EQUAL(0, sm.start);
    TEST_ASSERT_EQUAL_STRING("paused", pl_state_name(pl.state));
    TEST_ASSERT_EQUAL_STRING("playing", pl_state_name(PL_PLAYING));
    TEST_ASSERT_EQUAL_STRING("stopped", pl_state_name(PL_STOPPED));
}

static void test_init_invalid_place_falls_back_to_first_file(void)
{
    setup_at(1, 1, 0xBADu, 5000);       /* name changed */
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));

    setup_at(1, 7, 0xA0000007u, 5000);  /* file of another group */
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));

    setup_at(2, 55, 0, 5000);           /* slot does not exist */
    TEST_ASSERT_EQUAL_UINT16(7, pl.slot);

    setup_at(3, 3, 0xA0000003u, 5000);  /* group without files */
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(PS_NO_FILE, pl.slot);
    pl_play(&pl, 10);
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    TEST_ASSERT_EQUAL(0, sm.start);
}

static void test_play_fills_ring_and_starts(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(1, sm.start);
    TEST_ASSERT_EQUAL_UINT32(0, pl.base);
    TEST_ASSERT_EQUAL_UINT32(sizeof ringbuf, ring_head(&ring));
    TEST_ASSERT_EQUAL_UINT32(sizeof ringbuf, pl.fill);
    uint8_t h[4];
    TEST_ASSERT_EQUAL_UINT32(4, ring_read(&ring, FRAME * 7, h, 4));
    TEST_ASSERT_EQUAL_HEX8(0xFF, h[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFB, h[1]);

    sm.sent = 10000;
    ring_release(&ring, 10000);
    TEST_ASSERT_EQUAL_UINT32(10000, pl_pos(&pl));
    pl_poll(&pl, 100);
    TEST_ASSERT_EQUAL_UINT32(10000 + sizeof ringbuf - (10000 % PL_PAGE), ring_head(&ring));
    TEST_ASSERT_EQUAL_UINT32(ring_head(&ring), pl.fill);
    TEST_ASSERT_EQUAL(0, sm.finish);
}

static void test_file_end_goes_to_next(void)
{
    setup_at(1, 1, 0xA0000001u, 0);     /* 38400 bytes: fits into the ring */
    pl_play(&pl, 0);
    pl_poll(&pl, 10);
    TEST_ASSERT_EQUAL_UINT32(fsize(1), ring_head(&ring));
    TEST_ASSERT_EQUAL(1, sm.finish);
    pl_poll(&pl, 20);
    TEST_ASSERT_EQUAL(1, sm.finish);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);   /* not idle yet */

    sm.sent = fsize(1);
    sm.idle_after_finish = true;
    pl_poll(&pl, 30);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(1, pl.files_played);
    TEST_ASSERT_EQUAL(2, sm.start);
    TEST_ASSERT_EQUAL_UINT32(0, pl.base);
    TEST_ASSERT_EQUAL_UINT32(fsize(4), ring_head(&ring));
    ps_state_t st = saved();
    TEST_ASSERT_EQUAL_UINT16(4, st.pos[1].slot);
    TEST_ASSERT_EQUAL_HEX32(0xA0000004u, st.pos[1].name_crc);
    TEST_ASSERT_EQUAL_UINT32(0, st.pos[1].pos);
}

static void test_group_end_stops_and_resets(void)
{
    setup_at(1, 4, 0xA0000004u, 0);     /* last file of group 1 */
    pl_play(&pl, 0);
    pl_poll(&pl, 10);
    sm.idle_after_finish = true;
    sm.sent = fsize(4);
    pl_poll(&pl, 20);
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(1, pl.files_played);
    ps_state_t st = saved();
    TEST_ASSERT_EQUAL_UINT16(3, st.pos[1].slot);
    TEST_ASSERT_EQUAL_UINT32(0, st.pos[1].pos);
    /* play again starts at the first file */
    pl_play(&pl, 30);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL(2, sm.start);
}

static void test_group0_is_all_files(void)
{
    setup_at(0, 0, 0, 0);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    pl_skip(&pl, 1, 0);
    TEST_ASSERT_EQUAL_UINT16(7, pl.slot);
    pl_skip(&pl, 1, 0);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    pl_skip(&pl, 1, 0);
    TEST_ASSERT_EQUAL_UINT16(9, pl.slot);
    /* file end from 9 goes to 4, of another group */
    pl_play(&pl, 0);
    pl_poll(&pl, 10);
    sm.idle_after_finish = true;
    sm.sent = fsize(9);
    pl_poll(&pl, 20);
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
}

static void test_group_place(void)
{
    int32_t n = -2;
    setup_at(1, 1, 0xA0000001u, 0);   /* group 1: 3, 1, 4 */
    TEST_ASSERT_EQUAL_INT32(1, pl_group_place(&pl, &n));
    TEST_ASSERT_EQUAL_INT32(3, n);
    setup_at(0, 0, 0, 0);             /* all files: 3, 7, 1, 9, 4 */
    pl_skip(&pl, 3, 0);
    TEST_ASSERT_EQUAL_INT32(3, pl_group_place(&pl, &n));
    TEST_ASSERT_EQUAL_INT32(5, n);
    setup_at(3, 3, 0xA0000003u, 0);   /* group without files */
    TEST_ASSERT_EQUAL_INT32(-1, pl_group_place(&pl, &n));
    TEST_ASSERT_EQUAL_INT32(0, n);
}

static void test_skip_clamps(void)
{
    setup_at(1, 3, 0xA0000003u, 7000);
    pl_skip(&pl, -1, 0);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    pl_skip(&pl, 10, 0);
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    pl_skip(&pl, -1, 0);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    pl_skip(&pl, -10, 0);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL(0, sm.start);
    TEST_ASSERT_EQUAL_UINT16(3, saved().pos[1].slot);

    /* while playing the stream restarts at the new file */
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(1, sm.start);
    sm.sent = 5000;
    pl_skip(&pl, 1, 0);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    TEST_ASSERT_EQUAL(1, sm.stop);
    TEST_ASSERT_EQUAL(2, sm.start);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(fsize(1), ring_head(&ring));
}

static void test_seek_cbr_exact_frame_aligned(void)
{
    setup_at(1, 3, 0xA0000003u, 10 * FRAME + 100);
    pl_seek(&pl, 30, 0);
    TEST_ASSERT_EQUAL_UINT32(10 * FRAME + 30 * BPS, pl_pos(&pl));  /* 30 s = 1250 frames exactly */
    TEST_ASSERT_EQUAL_UINT32(10 * FRAME + 30 * BPS, saved().pos[1].pos);
    pl_seek(&pl, -30, 0);
    TEST_ASSERT_EQUAL_UINT32(10 * FRAME, pl_pos(&pl));
    pl_seek(&pl, -30, 0);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(0, sm.start);

    /* while playing: restart at the new place */
    pl_play(&pl, 0);
    sm.sent = 5 * FRAME;
    pl_seek(&pl, 30, 0);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(2, sm.start);
    TEST_ASSERT_EQUAL_UINT32(5 * FRAME + 30 * BPS, pl.base);
    TEST_ASSERT_EQUAL_UINT32(5 * FRAME + 30 * BPS, pl_pos(&pl));

    /* beyond the end of the file: next file */
    pl_seek(&pl, 30, 0);   /* 961920 > 768000 */
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
}

static void test_resume_rewinds_5s_on_frame(void)
{
    setup_at(1, 3, 0xA0000003u, 200050);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL_UINT32((200050 - 5 * BPS) / FRAME * FRAME, pl.base);
    TEST_ASSERT_EQUAL(1, sm.start);

    /* long pause, then resume: stream restarted 5 s earlier */
    sm.sent = 40000;
    uint32_t at = pl.base + 40000;
    pl_pause(&pl, 1000);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(1, sm.pause_on);
    TEST_ASSERT_EQUAL_UINT32(at, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(at, saved().pos[1].pos);
    pl_play(&pl, 1000 + PL_SHORT_PAUSE_MS);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(1, sm.stop);
    TEST_ASSERT_EQUAL(2, sm.start);
    TEST_ASSERT_EQUAL(0, sm.pause_off);
    TEST_ASSERT_EQUAL_UINT32((at - 5 * BPS) / FRAME * FRAME, pl.base);

    /* rewind near the start clamps to 0 */
    setup_at(1, 3, 0xA0000003u, 1000);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL_UINT32(0, pl.base);

    /* rewind 0: just the frame boundary */
    setup_at(1, 3, 0xA0000003u, 3 * FRAME + 7);
    pl.st.rewind_s = 0;
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL_UINT32(3 * FRAME, pl.base);
}

static void test_short_pause_resumes_without_rewind(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    pl_play(&pl, 0);
    sm.sent = 30000;
    pl_pause(&pl, 1000);
    pl_play(&pl, 1000 + PL_SHORT_PAUSE_MS - 1);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(1, sm.pause_off);
    TEST_ASSERT_EQUAL(1, sm.start);
    TEST_ASSERT_EQUAL(0, sm.stop);
    TEST_ASSERT_EQUAL_UINT32(30000, pl_pos(&pl));
}

static void test_saves_every_5s_and_on_changes(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    uint32_t s0 = ps.saves;
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL_UINT32(s0 + 1, ps.saves);
    consume_all(PL_SAVE_PERIOD_MS - 1);
    TEST_ASSERT_EQUAL_UINT32(s0 + 1, ps.saves);
    consume_all(PL_SAVE_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT32(s0 + 2, ps.saves);
    TEST_ASSERT_EQUAL_UINT32(2 * sizeof ringbuf, saved().pos[1].pos);
    consume_all(PL_SAVE_PERIOD_MS + 100);
    TEST_ASSERT_EQUAL_UINT32(s0 + 2, ps.saves);
    consume_all(2 * PL_SAVE_PERIOD_MS);
    TEST_ASSERT_EQUAL_UINT32(s0 + 3, ps.saves);

    pl_set_volume(&pl, 12, 10100);
    TEST_ASSERT_EQUAL_UINT32(s0 + 4, ps.saves);
    TEST_ASSERT_EQUAL_UINT8(12, sm.att);
    TEST_ASSERT_EQUAL_UINT8(12, saved().volume_att);
    pl_pause(&pl, 10200);
    TEST_ASSERT_EQUAL_UINT32(s0 + 5, ps.saves);
    pl_poll(&pl, 30000);                 /* no periodic save while paused */
    TEST_ASSERT_EQUAL_UINT32(s0 + 5, ps.saves);
    pl_stop(&pl, 30100);
    TEST_ASSERT_EQUAL_UINT32(s0 + 6, ps.saves);
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    pl_skip(&pl, 1, 30200);
    TEST_ASSERT_EQUAL_UINT32(s0 + 7, ps.saves);
}

static void test_no_save_while_ring_low(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    pl_play(&pl, 0);
    uint32_t s0 = ps.saves;
    starve = true;
    consume_all(100);                    /* ring empty, nothing read */
    TEST_ASSERT_EQUAL_UINT32(sizeof ringbuf, ring_free(&ring));
    pl_set_volume(&pl, 6, 200);
    TEST_ASSERT_EQUAL_UINT8(6, sm.att);
    TEST_ASSERT_EQUAL_UINT32(s0, ps.saves);
    pl_poll(&pl, 300);
    TEST_ASSERT_EQUAL_UINT32(s0, ps.saves);
    starve = false;
    pl_poll(&pl, 400);
    TEST_ASSERT_EQUAL_UINT32(s0 + 1, ps.saves);
    TEST_ASSERT_EQUAL_UINT8(6, saved().volume_att);
    TEST_ASSERT_EQUAL_UINT32(sizeof ringbuf, saved().pos[1].pos);

    /* a low ring is fine once the whole file is read */
    setup_at(1, 1, 0xA0000001u, 0);
    pl_play(&pl, 0);
    s0 = ps.saves;
    consume_all(100);
    pl_set_volume(&pl, 3, 200);
    TEST_ASSERT_EQUAL_UINT32(s0 + 1, ps.saves);
}

static void test_set_group_keeps_positions_per_group(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    pl_play(&pl, 0);
    sm.sent = 12345;
    pl_set_group(&pl, 2, 100);
    TEST_ASSERT_EQUAL(1, sm.stop);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT8(2, pl.st.group);
    TEST_ASSERT_EQUAL_UINT16(7, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    ps_state_t st = saved();
    TEST_ASSERT_EQUAL_UINT8(2, st.group);
    TEST_ASSERT_EQUAL_UINT16(3, st.pos[1].slot);
    TEST_ASSERT_EQUAL_UINT32(12345, st.pos[1].pos);

    pl_skip(&pl, 1, 200);
    TEST_ASSERT_EQUAL_UINT16(9, pl.slot);
    pl_set_group(&pl, 1, 300);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(12345, pl_pos(&pl));
    pl_set_group(&pl, 2, 400);
    TEST_ASSERT_EQUAL_UINT16(9, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    pl_set_group(&pl, 3, 500);           /* empty group */
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(PS_NO_FILE, pl.slot);
    pl_set_group(&pl, 0, 600);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
}

static void test_files_changed_current_deleted(void)
{
    setup_at(1, 1, 0xA0000001u, 3000);
    pl_files_changed(&pl, 0);           /* nothing changed */
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(3000, pl_pos(&pl));

    pl_play(&pl, 0);
    files[2].present = false;           /* slot 1 deleted */
    pl_files_changed(&pl, 100);
    TEST_ASSERT_EQUAL(1, sm.stop);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);   /* the next file of the group (slot 4 is now at its position) */
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT16(4, saved().pos[1].slot);

    files[0].group = 2;                 /* slot 3 regrouped: the current file 4 stays */
    pl_files_changed(&pl, 200);
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);

    files[3].present = false;           /* every file gone from group 1 */
    files[4].present = false;
    pl_files_changed(&pl, 300);
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(PS_NO_FILE, pl.slot);
    files[4].present = true;            /* upload into the empty group */
    pl_files_changed(&pl, 400);
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
}

static void test_seek_while_paused_then_play_no_rewind(void)
{
    setup_at(1, 3, 0xA0000003u, 10 * BPS);
    pl_seek(&pl, 30, 0);
    pl_play(&pl, 100000);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT32((40 * BPS) / FRAME * FRAME, pl.base);
    /* the jump is used up: pause, long wait, play rewinds again */
    sm.sent = 40000;
    uint32_t at = pl.base + 40000;
    pl_pause(&pl, 200000);
    pl_play(&pl, 300000);
    TEST_ASSERT_EQUAL_UINT32((at - 5 * BPS) / FRAME * FRAME, pl.base);
}

static void test_skip_while_paused_then_play_no_rewind(void)
{
    setup_at(1, 3, 0xA0000003u, 1000);
    pl_skip(&pl, 1, 0);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    pl_play(&pl, 100000);
    TEST_ASSERT_EQUAL_UINT32(0, pl.base);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);

    /* group change as well */
    setup_at(1, 3, 0xA0000003u, 3 * FRAME);
    pl_set_group(&pl, 2, 0);
    pl_set_group(&pl, 1, 0);
    pl_play(&pl, 100000);
    TEST_ASSERT_EQUAL_UINT32(3 * FRAME, pl.base);
}

static void test_pause_without_jump_still_rewinds(void)
{
    setup_at(1, 3, 0xA0000003u, 20 * BPS);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL_UINT32((15 * BPS) / FRAME * FRAME, pl.base);
}

static void test_delete_current_goes_to_next(void)
{
    setup_at(0, 7, 0xA0000007u, 500);   /* group 0: 3, 7, 1, 9, 4 */
    pl_play(&pl, 0);
    files[1].present = false;
    pl_files_changed(&pl, 100);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
}

static void test_delete_current_last_goes_to_prev(void)
{
    setup_at(0, 4, 0xA0000004u, 500);
    files[4].present = false;
    pl_files_changed(&pl, 100);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(9, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
}

static void test_delete_current_only_file_stops(void)
{
    setup_at(1, 4, 0xA0000004u, 500);
    files[0].present = false;
    files[2].present = false;
    pl_files_changed(&pl, 50);          /* position of the current file shifts to 0 */
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);
    files[4].present = false;
    pl_files_changed(&pl, 100);
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(PS_NO_FILE, pl.slot);
}

static void test_read_error_counts_and_continues(void)
{
    setup_at(1, 1, 0xA0000001u, 0);
    fail_slot = 1;
    pl_play(&pl, 0);
    pl_poll(&pl, 10);
    TEST_ASSERT_EQUAL_UINT32((fsize(1) + PL_PAGE - 1) / PL_PAGE, pl.read_errors);
    TEST_ASSERT_EQUAL_UINT32(fsize(1), ring_head(&ring));
    TEST_ASSERT_EQUAL(1, sm.finish);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
}

static void test_stream_lost_before_end_pauses(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    pl_play(&pl, 0);
    sm.sent = 20000;
    sm.idle_now = true;                  /* device reset while streaming */
    pl_poll(&pl, 100);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(20000, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(0, pl.files_played);
    TEST_ASSERT_EQUAL(1, sm.start);
    TEST_ASSERT_EQUAL_UINT32(20000, saved().pos[1].pos);
    pl_poll(&pl, 200);                   /* stays paused */
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(1, sm.start);
}

static void test_stream_lost_after_finish_pauses(void)
{
    setup_at(1, 1, 0xA0000001u, 0);     /* whole file in the ring, finish() called */
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(1, sm.finish);
    sm.sent = 10000;                     /* the device took only part of it */
    sm.idle_after_finish = true;
    pl_poll(&pl, 100);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(10000, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(0, pl.files_played);
    TEST_ASSERT_EQUAL_UINT16(1, saved().pos[1].slot);
}

static void test_refused_start_keeps_paused(void)
{
    setup_at(1, 3, 0xA0000003u, 200050);
    sm.refuse_start = true;
    uint32_t s0 = ps.saves;
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(1, sm.start);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(3, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(200050, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(s0, ps.saves);
    sm.refuse_start = false;
    pl_play(&pl, 10);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT32((200050 - 5 * BPS) / FRAME * FRAME, pl.base);

    /* refused restart while playing (skip): PAUSED at the new file */
    sm.refuse_start = true;
    pl_skip(&pl, 1, 20);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(1, pl.slot);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
}

static void test_refused_pause_keeps_playing(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    pl_play(&pl, 0);
    sm.sent = 5000;
    uint32_t s0 = ps.saves;
    sm.refuse_pause = true;
    pl_pause(&pl, 1000);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT32(5000, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(s0, ps.saves);
    sm.refuse_pause = false;
    pl_pause(&pl, 1100);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    sm.refuse_pause = true;              /* refused resume after a short pause: still paused */
    pl_play(&pl, 1200);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(0, sm.pause_off);
    TEST_ASSERT_EQUAL(1, sm.start);
}

static void test_volume_resent_before_start(void)
{
    setup_at(1, 3, 0xA0000003u, 0);
    pl_set_volume(&pl, 7, 0);
    sm.att = 99;                         /* the device lost it (reset) */
    unsigned v0 = sm.volume;
    pl_play(&pl, 10);
    TEST_ASSERT_EQUAL(v0 + 1, sm.volume);
    TEST_ASSERT_EQUAL_UINT8(7, sm.att_at_start);
}

static void stations_on(void)
{
    files[5].present = true;
    files[6].present = true;
}

/* setup_at with the stations present */
static void setup_st(uint8_t group, uint16_t slot, uint32_t crc, uint32_t pos)
{
    setup_at(group, slot, crc, pos);
    stations_on();
    ps_state_t st;
    ps_load(&ps, &mem, &st);
    st.group = group;
    st.pos[group].slot = slot;
    st.pos[group].name_crc = crc;
    st.pos[group].pos = pos;
    pl_init(&pl, &fs, &ss, &rs, &ps, &st, &ring, 0);
}

static void test_station_init_paused_no_autostart(void)
{
    setup_st(1, 20, 0xA0000020u, 999);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(20, pl.slot);
    TEST_ASSERT_TRUE(pl.station);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(0, pl_time_ms(&pl));
    TEST_ASSERT_EQUAL(0, rm.play);
    TEST_ASSERT_EQUAL(0, sm.start);
}

static void test_station_play_pause_resume(void)
{
    setup_st(1, 20, 0xA0000020u, 0);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(1, rm.play);
    TEST_ASSERT_EQUAL_STRING("http://radio.example/stream", rm.url);
    TEST_ASSERT_EQUAL(0, sm.start);
    pl_poll(&pl, 10);
    TEST_ASSERT_EQUAL_UINT32(0, ring_head(&ring));   /* the player does not fill the ring */
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT32(0, pl_pos(&pl));
    TEST_ASSERT_EQUAL_UINT32(0, pl_time_ms(&pl));
    pl_poll(&pl, 20000);   /* no file end, still playing */
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_UINT32(0, pl.files_played);

    pl_seek(&pl, 30, 20010);   /* ignored */
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(0, rm.stop);
    TEST_ASSERT_EQUAL_UINT16(20, pl.slot);

    pl_pause(&pl, 20020);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(1, rm.stop);
    TEST_ASSERT_EQUAL(0, sm.pause_on);
    ps_state_t st = saved();
    TEST_ASSERT_EQUAL_UINT16(20, st.pos[1].slot);
    TEST_ASSERT_EQUAL_HEX32(0xA0000020u, st.pos[1].name_crc);
    TEST_ASSERT_EQUAL_UINT32(0, st.pos[1].pos);

    pl_play(&pl, 20100);   /* short pause: reconnects, no rewind */
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(2, rm.play);
    TEST_ASSERT_EQUAL(0, sm.pause_off);
    TEST_ASSERT_EQUAL(0, sm.start);

    pl_stop(&pl, 20200);
    TEST_ASSERT_EQUAL(PL_STOPPED, pl.state);
    TEST_ASSERT_EQUAL(2, rm.stop);
}

static void test_skip_mp3_to_station_and_back(void)
{
    setup_st(1, 4, 0xA0000004u, 0);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(1, sm.start);
    pl_skip(&pl, 1, 10);
    TEST_ASSERT_EQUAL(1, sm.stop);
    TEST_ASSERT_EQUAL_UINT16(20, pl.slot);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(1, rm.play);
    TEST_ASSERT_EQUAL(1, sm.start);
    pl_skip(&pl, 1, 20);   /* clamped: last of the group */
    TEST_ASSERT_EQUAL(1, rm.play);
    TEST_ASSERT_EQUAL(0, rm.stop);

    pl_skip(&pl, -1, 30);
    TEST_ASSERT_EQUAL(1, rm.stop);
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(2, sm.start);
    TEST_ASSERT_EQUAL_UINT32(fsize(4), ring_head(&ring));

    /* file end of 4 goes on to the station */
    sm.sent = fsize(4);
    sm.idle_after_finish = true;
    pl_poll(&pl, 40);
    TEST_ASSERT_EQUAL_UINT16(20, pl.slot);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(2, rm.play);

    /* group change stops the radio */
    pl_set_group(&pl, 2, 50);
    TEST_ASSERT_EQUAL(2, rm.stop);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(7, pl.slot);
    TEST_ASSERT_FALSE(pl.station);
    ps_state_t st = saved();
    TEST_ASSERT_EQUAL_UINT16(20, st.pos[1].slot);
    TEST_ASSERT_EQUAL_UINT32(0, st.pos[1].pos);
}

static void test_skip_while_paused_onto_station(void)
{
    setup_st(1, 4, 0xA0000004u, 1000);
    pl_skip(&pl, 1, 10);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(20, pl.slot);
    TEST_ASSERT_EQUAL(0, rm.play);
    TEST_ASSERT_EQUAL(0, rm.stop);
}

static void test_station_url_pls_and_single_line(void)
{
    setup_st(4, 21, 0xA0000021u, 0);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_STRING("http://p.q:8000/x", rm.url);

    pl_pause(&pl, 10);
    files[6].text = "  http://single.line/one";
    pl_play(&pl, 5000);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL_STRING("http://single.line/one", rm.url);
}

static void test_station_bad_url_or_radio_error_pauses(void)
{
    setup_st(4, 21, 0xA0000021u, 0);
    files[6].text = "no url here\n";
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(0, rm.play);

    files[6].text = "https://secure/x\n";
    rm.rc = -1;   /* the radio refuses (https) */
    pl_play(&pl, 10);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(1, rm.play);
    TEST_ASSERT_EQUAL_STRING("https://secure/x", rm.url);
    TEST_ASSERT_EQUAL_UINT16(21, pl.slot);
    pl_poll(&pl, 20);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
}

/* URL over PL_URL_MAX - 1 bytes: not handed over, the radio gets "url too long" */
static void test_station_url_too_long_reported(void)
{
    setup_st(4, 21, 0xA0000021u, 0);
    static char longurl[400];
    memcpy(longurl, "http://h/", 9);
    memset(longurl + 9, 'u', PL_URL_MAX - 9);   /* URL of PL_URL_MAX bytes */
    longurl[PL_URL_MAX] = '\n';
    longurl[PL_URL_MAX + 1] = 0;
    files[6].text = longurl;
    ps_state_t st;   /* load again: the player reads the file size at init */
    ps_load(&ps, &mem, &st);
    st.group = 4;
    st.pos[4].slot = 21;
    st.pos[4].name_crc = 0xA0000021u;
    st.pos[4].pos = 0;
    pl_init(&pl, &fs, &ss, &rs, &ps, &st, &ring, 0);
    r_err[0] = 0;
    unsigned plays = rm.play;
    pl_play(&pl, 30);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(plays, rm.play);
    TEST_ASSERT_EQUAL_STRING("url too long", r_err);
}

static void test_station_radio_gives_up_pauses(void)
{
    setup_st(1, 20, 0xA0000020u, 0);
    pl_play(&pl, 0);
    rm.active = false;   /* the radio dropped the stream */
    pl_poll(&pl, 10);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(0, rm.stop);
    pl_play(&pl, 20);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
    TEST_ASSERT_EQUAL(2, rm.play);
}

static void test_station_without_radio_stays_paused(void)
{
    setup_st(1, 20, 0xA0000020u, 0);
    ps_state_t st;
    ps_load(&ps, &mem, &st);
    st.group = 1;
    st.pos[1].slot = 20;
    st.pos[1].name_crc = 0xA0000020u;
    pl_init(&pl, &fs, &ss, NULL, &ps, &st, &ring, 0);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL_UINT16(20, pl.slot);
    pl_play(&pl, 0);
    TEST_ASSERT_EQUAL(PL_PAUSED, pl.state);
    TEST_ASSERT_EQUAL(0, sm.start);
    pl_skip(&pl, -1, 10);   /* back to an MP3 still works */
    TEST_ASSERT_EQUAL_UINT16(4, pl.slot);
    pl_play(&pl, 20);
    TEST_ASSERT_EQUAL(PL_PLAYING, pl.state);
}

void run_player_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_init_paused_at_remembered_place);
    RUN_TEST(test_init_invalid_place_falls_back_to_first_file);
    RUN_TEST(test_play_fills_ring_and_starts);
    RUN_TEST(test_file_end_goes_to_next);
    RUN_TEST(test_group_end_stops_and_resets);
    RUN_TEST(test_group0_is_all_files);
    RUN_TEST(test_group_place);
    RUN_TEST(test_skip_clamps);
    RUN_TEST(test_seek_cbr_exact_frame_aligned);
    RUN_TEST(test_resume_rewinds_5s_on_frame);
    RUN_TEST(test_short_pause_resumes_without_rewind);
    RUN_TEST(test_saves_every_5s_and_on_changes);
    RUN_TEST(test_no_save_while_ring_low);
    RUN_TEST(test_set_group_keeps_positions_per_group);
    RUN_TEST(test_files_changed_current_deleted);
    RUN_TEST(test_seek_while_paused_then_play_no_rewind);
    RUN_TEST(test_skip_while_paused_then_play_no_rewind);
    RUN_TEST(test_pause_without_jump_still_rewinds);
    RUN_TEST(test_delete_current_goes_to_next);
    RUN_TEST(test_delete_current_last_goes_to_prev);
    RUN_TEST(test_delete_current_only_file_stops);
    RUN_TEST(test_read_error_counts_and_continues);
    RUN_TEST(test_stream_lost_before_end_pauses);
    RUN_TEST(test_stream_lost_after_finish_pauses);
    RUN_TEST(test_refused_start_keeps_paused);
    RUN_TEST(test_refused_pause_keeps_playing);
    RUN_TEST(test_volume_resent_before_start);
    RUN_TEST(test_station_init_paused_no_autostart);
    RUN_TEST(test_station_play_pause_resume);
    RUN_TEST(test_skip_mp3_to_station_and_back);
    RUN_TEST(test_skip_while_paused_onto_station);
    RUN_TEST(test_station_url_pls_and_single_line);
    RUN_TEST(test_station_bad_url_or_radio_error_pauses);
    RUN_TEST(test_station_url_too_long_reported);
    RUN_TEST(test_station_radio_gives_up_pauses);
    RUN_TEST(test_station_without_radio_stays_paused);
}
