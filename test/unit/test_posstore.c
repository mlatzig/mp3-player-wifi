#include <string.h>

#include "mp3pw/posstore.h"
#include "test_suites.h"
#include "unity.h"

static uint8_t fram[16384];
static uint32_t cut_after;   /* 0 = off; else a write stops after this many bytes and returns -1 */
static bool fail_writes;

static int m_read(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    if (addr + len > sizeof fram)
        return -1;
    memcpy(buf, fram + addr, len);
    return 0;
}

static int m_write(void *ctx, uint32_t addr, const uint8_t *buf, uint32_t len)
{
    (void)ctx;
    if (fail_writes || addr + len > sizeof fram)
        return -1;
    if (cut_after != 0 && cut_after < len) {
        memcpy(fram + addr, buf, cut_after);
        return -1;
    }
    memcpy(fram + addr, buf, len);
    return 0;
}

static const ps_mem_t mem = { m_read, m_write, NULL };

static void fresh(uint8_t fill)
{
    memset(fram, fill, sizeof fram);
    cut_after = 0;
    fail_writes = false;
}

static void make_state(ps_state_t *s, uint8_t k)
{
    ps_defaults(s);
    s->group = k % 5;
    s->volume_att = (uint8_t)(10 + k);
    s->rewind_s = (uint8_t)(k % 31);
    for (unsigned g = 0; g < PS_GROUPS; g++) {
        s->pos[g].slot = (uint16_t)(100 * k + g);
        s->pos[g].name_crc = 0x01020304u * (k + 1u) + g;
        s->pos[g].pos = 123456u * (k + 1u) + g;
        s->color[g] = 0x112233u * (g + 1u) + k;
    }
}

static void assert_same(const ps_state_t *a, const ps_state_t *b)
{
    TEST_ASSERT_EQUAL_UINT8(a->group, b->group);
    TEST_ASSERT_EQUAL_UINT8(a->volume_att, b->volume_att);
    TEST_ASSERT_EQUAL_UINT8(a->rewind_s, b->rewind_s);
    for (unsigned g = 0; g < PS_GROUPS; g++) {
        TEST_ASSERT_EQUAL_UINT16(a->pos[g].slot, b->pos[g].slot);
        TEST_ASSERT_EQUAL_HEX32(a->pos[g].name_crc, b->pos[g].name_crc);
        TEST_ASSERT_EQUAL_UINT32(a->pos[g].pos, b->pos[g].pos);
        TEST_ASSERT_EQUAL_STRING(a->name[g], b->name[g]);
        TEST_ASSERT_EQUAL_HEX32(a->color[g], b->color[g]);
    }
}

static void test_blank_loads_defaults(void)
{
    for (int i = 0; i < 2; i++) {
        fresh(i ? 0xFF : 0x00);
        posstore_t ps;
        ps_state_t st, d;
        memset(&st, 0x55, sizeof st);
        ps_defaults(&d);
        TEST_ASSERT_FALSE(ps_load(&ps, &mem, &st));
        assert_same(&d, &st);
        TEST_ASSERT_EQUAL_UINT8(0, st.group);
        TEST_ASSERT_EQUAL_UINT8(0, st.volume_att);
        TEST_ASSERT_EQUAL_UINT8(PS_REWIND_DEFAULT_S, st.rewind_s);
        TEST_ASSERT_EQUAL_UINT16(PS_NO_FILE, st.pos[2].slot);
        TEST_ASSERT_EQUAL_STRING("", st.name[3]);
        TEST_ASSERT_EQUAL_UINT32(0, ps.seq);
    }
}

static void test_save_load_roundtrip(void)
{
    fresh(0xFF);
    posstore_t ps;
    ps_state_t st, in, out;
    ps_load(&ps, &mem, &st);
    make_state(&in, 3);
    strcpy(in.name[1], "M\xC3\xA4rchen");
    strcpy(in.name[4], "Krimi");
    TEST_ASSERT_EQUAL_INT(0, ps_save(&ps, &in));
    TEST_ASSERT_EQUAL_UINT32(1, ps.saves);
    posstore_t ps2;
    TEST_ASSERT_TRUE(ps_load(&ps2, &mem, &out));
    assert_same(&in, &out);
    TEST_ASSERT_EQUAL_STRING("M\xC3\xA4rchen", out.name[1]);
}

static void test_alternates_slots_and_newest_wins(void)
{
    fresh(0xFF);
    posstore_t ps;
    ps_state_t st, s1, s2, s3, out;
    ps_load(&ps, &mem, &st);
    make_state(&s1, 1);
    make_state(&s2, 2);
    make_state(&s3, 3);
    ps_save(&ps, &s1);
    TEST_ASSERT_EQUAL_MEMORY("M3PS", fram + PS_SLOT_A, 4);
    TEST_ASSERT_EQUAL_UINT8(0xFF, fram[PS_SLOT_B]);
    ps_save(&ps, &s2);
    TEST_ASSERT_EQUAL_MEMORY("M3PS", fram + PS_SLOT_B, 4);
    ps_save(&ps, &s3);
    TEST_ASSERT_EQUAL_UINT32(3, ps.seq);
    TEST_ASSERT_TRUE(ps_load(&ps, &mem, &out));
    assert_same(&s3, &out);
    TEST_ASSERT_EQUAL_UINT32(3, ps.seq);
}

static void test_cut_during_save_keeps_previous(void)
{
    /* record = header 12 + payload (4 + 10/group + names + colours) + CRC 4; the slot write is 256 bytes */
    const uint32_t rec = 12u + 4u + PS_GROUPS * 10u + PS_GROUPS * PS_GROUP_NAME + PS_GROUPS * 4u + 4u;
    const uint32_t cuts[] = { 1, 10, 100, rec - 1, rec, rec + 4, 199 };
    for (unsigned i = 0; i < sizeof cuts / sizeof cuts[0]; i++) {
        fresh(0xFF);
        posstore_t ps;
        ps_state_t st, s1, s2, s3, out;
        ps_load(&ps, &mem, &st);
        make_state(&s1, 1);
        make_state(&s2, 2);
        make_state(&s3, 3);
        ps_save(&ps, &s1);
        ps_save(&ps, &s2);
        cut_after = cuts[i];
        TEST_ASSERT_EQUAL_INT(-1, ps_save(&ps, &s3));
        cut_after = 0;
        TEST_ASSERT_TRUE(ps_load(&ps, &mem, &out));
        if (cuts[i] < rec) {   /* CRC incomplete: previous state */
            assert_same(&s2, &out);
            TEST_ASSERT_EQUAL_UINT32(2, ps.seq);
        } else {               /* record complete: the new state is valid */
            assert_same(&s3, &out);
            TEST_ASSERT_EQUAL_UINT32(3, ps.seq);
        }
    }
}

static void test_corrupt_slot_falls_back(void)
{
    fresh(0xFF);
    posstore_t ps;
    ps_state_t st, s1, s2, out;
    ps_load(&ps, &mem, &st);
    make_state(&s1, 1);
    make_state(&s2, 2);
    ps_save(&ps, &s1);
    ps_save(&ps, &s2);   /* newest = slot B */
    fram[PS_SLOT_B + 40] ^= 0x01;
    TEST_ASSERT_TRUE(ps_load(&ps, &mem, &out));
    assert_same(&s1, &out);
    fram[PS_SLOT_A + 40] ^= 0x01;
    TEST_ASSERT_FALSE(ps_load(&ps, &mem, &out));
}

static void test_clamps_and_truncates(void)
{
    fresh(0xFF);
    posstore_t ps;
    ps_state_t st, in, out;
    ps_load(&ps, &mem, &st);
    ps_defaults(&in);
    in.group = 7;
    in.rewind_s = 99;
    memset(in.name[1], 'x', PS_GROUP_NAME);   /* 16 bytes, no terminator */
    memset(in.name[2], 'a', 14);
    memcpy(in.name[2] + 14, "\xC3\xA4", 2);   /* 2-byte character straddles the cut */
    memcpy(in.name[3], "abc\xC3\xA4", 6);     /* fits, kept */
    TEST_ASSERT_EQUAL_INT(0, ps_save(&ps, &in));
    TEST_ASSERT_TRUE(ps_load(&ps, &mem, &out));
    TEST_ASSERT_EQUAL_UINT8(0, out.group);
    TEST_ASSERT_EQUAL_UINT8(30, out.rewind_s);
    TEST_ASSERT_EQUAL_STRING("xxxxxxxxxxxxxxx", out.name[1]);
    TEST_ASSERT_EQUAL_STRING("aaaaaaaaaaaaaa", out.name[2]);
    TEST_ASSERT_EQUAL_STRING("abc\xC3\xA4", out.name[3]);
}

static void test_write_error_counts(void)
{
    fresh(0xFF);
    posstore_t ps;
    ps_state_t st, s1, s2, out;
    ps_load(&ps, &mem, &st);
    make_state(&s1, 1);
    make_state(&s2, 2);
    TEST_ASSERT_EQUAL_INT(0, ps_save(&ps, &s1));
    fail_writes = true;
    TEST_ASSERT_EQUAL_INT(-1, ps_save(&ps, &s2));
    fail_writes = false;
    TEST_ASSERT_EQUAL_UINT32(1, ps.save_errors);
    TEST_ASSERT_EQUAL_UINT32(1, ps.saves);
    TEST_ASSERT_EQUAL_UINT32(1, ps.seq);
    TEST_ASSERT_TRUE(ps_load(&ps, &mem, &out));
    assert_same(&s1, &out);
}

static void test_seq_continues_after_load(void)
{
    fresh(0xFF);
    posstore_t ps;
    ps_state_t st, s1, s2, s3, out;
    ps_load(&ps, &mem, &st);
    make_state(&s1, 1);
    make_state(&s2, 2);
    make_state(&s3, 3);
    ps_save(&ps, &s1);
    ps_save(&ps, &s2);   /* newest = B, seq 2 */
    posstore_t p2;
    TEST_ASSERT_TRUE(ps_load(&p2, &mem, &out));
    TEST_ASSERT_EQUAL_UINT32(2, p2.seq);
    TEST_ASSERT_EQUAL_UINT8(0, p2.next);   /* older slot = A */
    TEST_ASSERT_EQUAL_INT(0, ps_save(&p2, &s3));
    TEST_ASSERT_EQUAL_UINT32(3, p2.seq);
    TEST_ASSERT_EQUAL_UINT8(3, fram[PS_SLOT_A + 8]);   /* seq of slot A = 3 */
    TEST_ASSERT_TRUE(ps_load(&p2, &mem, &out));
    assert_same(&s3, &out);
}

void run_posstore_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_blank_loads_defaults);
    RUN_TEST(test_save_load_roundtrip);
    RUN_TEST(test_alternates_slots_and_newest_wins);
    RUN_TEST(test_cut_during_save_keeps_previous);
    RUN_TEST(test_corrupt_slot_falls_back);
    RUN_TEST(test_clamps_and_truncates);
    RUN_TEST(test_write_error_counts);
    RUN_TEST(test_seq_continues_after_load);
}
