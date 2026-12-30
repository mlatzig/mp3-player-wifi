/* Tests of the flat NAND file system nandfs (nandfs.c) on the simulated SPI-NAND (sim_flash.c, 64 blocks:
 * directory 0-1, data 2-62, bench block 63). */
#include <stdlib.h>
#include <string.h>

#include "mp3pw/nandfs.h"
#include "mp3pw/w25n.h"
#include "sim_flash.h"
#include "test_suites.h"
#include "unity.h"

#define BLOCKS 64u
#define PS 2048u
#define PPB 64u
#define BS (PS * PPB)
#define DATA_BLOCKS (BLOCKS - NFS_FIRST_DATA - NFS_TAIL_RESERVED)

static sim_flash_t sim;
static void *mem;
static flash_dev_t dev;
static nfs_t fs, fs2;

static void fresh(void)
{
    size_t n = sim_flash_mem_size(SIM_FLASH_NAND2G, BLOCKS);
    if (!mem) {
        mem = malloc(n);
        TEST_ASSERT_NOT_NULL(mem);
    }
    TEST_ASSERT_TRUE(sim_flash_init(&sim, SIM_FLASH_NAND2G, BLOCKS, mem, n, true));
    sim_flash_dev(&sim, &dev);
    memset(&fs, 0, sizeof fs);
    memset(&fs2, 0, sizeof fs2);
}

static void fill(uint8_t *buf, uint32_t len, uint32_t seed)
{
    for (uint32_t i = 0; i < len; i++) {
        seed = seed * 1103515245u + 12345u;
        buf[i] = (uint8_t)(seed >> 16);
    }
}

/* Uploads len bytes of fill(seed) in pieces of 777 bytes; returns the slot. */
static uint16_t put(nfs_t *f, const char *name, uint32_t len, uint32_t seed)
{
    static uint8_t data[700000];
    TEST_ASSERT_TRUE(len <= sizeof data);
    fill(data, len, seed);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(f, name, 1));
    for (uint32_t o = 0; o < len; o += 777) {
        uint32_t n = len - o < 777 ? len - o : 777;
        TEST_ASSERT_EQUAL(NFS_OK, nfs_write(f, data + o, n));
    }
    TEST_ASSERT_EQUAL(NFS_OK, nfs_close(f, NULL));
    uint16_t slot = nfs_find(f, name);
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, slot);
    return slot;
}

/* Checks the content of the file in slot against fill(seed). */
static void check(nfs_t *f, uint16_t slot, uint32_t len, uint32_t seed)
{
    static uint8_t data[700000], back[700000];
    fill(data, len, seed);
    memset(back, 0, len);
    TEST_ASSERT_EQUAL_INT32((int32_t)len, nfs_read(f, slot, 0, back, len));
    TEST_ASSERT_EQUAL_MEMORY(data, back, len);
}

/* Reference CRC-32 (bitwise). */
static uint32_t ref_crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static bool bad_bit_in_copy(uint32_t dir_block, uint32_t block)
{
    uint8_t b;
    TEST_ASSERT_EQUAL(0, dev.read(dev.ctx, dir_block * PPB, 64u + block / 8u, &b, 1));
    return (b >> (block % 8u)) & 1u;
}

static void test_mount_blank_is_not_formatted(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_ERR_NOT_FORMATTED, nfs_mount(&fs, &dev));
}

static void test_format_then_mount_empty(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT16(0, nfs_count(&fs2));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS, nfs_free_blocks(&fs2));
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, nfs_slot_at(&fs2, 0));
}

static void test_write_close_read_back(void)
{
    static uint8_t data[300000], back[300000];
    fresh();
    fill(data, sizeof data, 7);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "kapitel01.mp3", 2));
    for (uint32_t o = 0; o < sizeof data; o += 777) {
        uint32_t n = sizeof data - o < 777 ? sizeof data - o : 777;
        TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, data + o, n));
    }
    TEST_ASSERT_EQUAL(NFS_OK, nfs_close(&fs, NULL));
    uint16_t slot = nfs_find(&fs, "kapitel01.mp3");
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, slot);
    TEST_ASSERT_EQUAL_INT32(300000, nfs_read(&fs, slot, 0, back, sizeof back));
    TEST_ASSERT_EQUAL_MEMORY(data, back, sizeof data);
    static const uint32_t offs[] = {0, 2047, 2048, 131071, 131072, 299999};
    for (unsigned i = 0; i < sizeof offs / sizeof offs[0]; i++) {
        uint8_t b[16];
        uint32_t want = 300000u - offs[i] < 16u ? 300000u - offs[i] : 16u;
        TEST_ASSERT_EQUAL_INT32((int32_t)want, nfs_read(&fs, slot, offs[i], b, sizeof b));
        TEST_ASSERT_EQUAL_MEMORY(data + offs[i], b, want);
    }
    uint8_t b[16];
    TEST_ASSERT_EQUAL_INT32(1, nfs_read(&fs, slot, 299999, b, sizeof b));
    TEST_ASSERT_EQUAL_HEX8(data[299999], b[0]);
    TEST_ASSERT_EQUAL_INT32(0, nfs_read(&fs, slot, 300000, b, sizeof b));
    TEST_ASSERT_EQUAL_INT32(0, nfs_read(&fs, slot, 400000, b, sizeof b));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 3u, nfs_free_blocks(&fs));
}

static void test_file_survives_remount(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    put(&fs, "a.mp3", 300000, 3);
    nfs_meta_t extra = {.kbps = 128, .rate_hz_div = 4410, .dur_ms = 18750};
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "b.mp3", 4));
    uint8_t x[100];
    fill(x, sizeof x, 9);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, x, sizeof x));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_close(&fs, &extra));

    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs2));
    uint16_t a = nfs_find(&fs2, "a.mp3"), b = nfs_find(&fs2, "b.mp3");
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, a);
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, b);
    TEST_ASSERT_EQUAL_UINT16(a, nfs_slot_at(&fs2, 0));
    TEST_ASSERT_EQUAL_UINT16(b, nfs_slot_at(&fs2, 1));
    nfs_meta_t m;
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs2, a, &m));
    TEST_ASSERT_EQUAL_STRING("a.mp3", m.name);
    TEST_ASSERT_EQUAL_UINT32(300000, m.size);
    TEST_ASSERT_EQUAL_UINT8(1, m.group);
    TEST_ASSERT_EQUAL_UINT16(0, m.order);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs2, b, &m));
    TEST_ASSERT_EQUAL_UINT32(100, m.size);
    TEST_ASSERT_EQUAL_UINT8(4, m.group);
    TEST_ASSERT_EQUAL_UINT16(1, m.order);
    TEST_ASSERT_EQUAL_UINT16(128, m.kbps);
    TEST_ASSERT_EQUAL_UINT16(4410, m.rate_hz_div);
    TEST_ASSERT_EQUAL_UINT32(18750, m.dur_ms);
    check(&fs2, a, 300000, 3);
    check(&fs2, b, 100, 9);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 4u, nfs_free_blocks(&fs2));
}

static void test_empty_file(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "leer.mp3", 0));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_close(&fs, NULL));
    uint16_t s = nfs_find(&fs, "leer.mp3");
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, s);
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, fs.first[s]);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT16(1, nfs_count(&fs2));
    nfs_meta_t m;
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs2, s, &m));
    TEST_ASSERT_EQUAL_UINT32(0, m.size);
    uint8_t b[4];
    TEST_ASSERT_EQUAL_INT32(0, nfs_read(&fs2, s, 0, b, sizeof b));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS, nfs_free_blocks(&fs2));
}

static void test_abort_frees_blocks(void)
{
    static uint8_t data[200000];
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    fill(data, sizeof data, 1);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "x.mp3", 0));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, data, sizeof data));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 2u, nfs_free_blocks(&fs));
    nfs_abort(&fs);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS, nfs_free_blocks(&fs));
    TEST_ASSERT_EQUAL_UINT16(0, nfs_count(&fs));
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, nfs_find(&fs, "x.mp3"));
    /* the name is free again */
    put(&fs, "x.mp3", 5000, 2);
    check(&fs, nfs_find(&fs, "x.mp3"), 5000, 2);
}

static void test_unclosed_writer_is_freed_at_mount(void)
{
    static uint8_t data[300000];
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    fill(data, sizeof data, 1);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "x.mp3", 0));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, data, sizeof data));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT16(0, nfs_count(&fs2));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS, nfs_free_blocks(&fs2));
}

static void test_delete_moves_later_files_up(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t a = put(&fs, "a", 140000, 1), b = put(&fs, "b", 140000, 2), c = put(&fs, "c", 140000, 3);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 6u, nfs_free_blocks(&fs));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_delete(&fs, b));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 4u, nfs_free_blocks(&fs));
    TEST_ASSERT_EQUAL_UINT16(a, nfs_slot_at(&fs, 0));
    TEST_ASSERT_EQUAL_UINT16(c, nfs_slot_at(&fs, 1));
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, nfs_find(&fs, "b"));
    TEST_ASSERT_EQUAL(NFS_ERR_NOT_FOUND, nfs_delete(&fs, b));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs2));
    TEST_ASSERT_EQUAL_UINT16(a, nfs_slot_at(&fs2, 0));
    TEST_ASSERT_EQUAL_UINT16(c, nfs_slot_at(&fs2, 1));
    nfs_meta_t m;
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs2, c, &m));
    TEST_ASSERT_EQUAL_UINT16(1, m.order);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 4u, nfs_free_blocks(&fs2));
    check(&fs2, a, 140000, 1);
    check(&fs2, c, 140000, 3);
}

static void test_move_reorders(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t s[5];
    const char *names[5] = {"f0", "f1", "f2", "f3", "f4"};
    for (int i = 0; i < 5; i++)
        s[i] = put(&fs, names[i], 1000, (uint32_t)i);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_move(&fs, s[4], 1));
    const int want1[5] = {0, 4, 1, 2, 3};
    for (uint16_t p = 0; p < 5; p++)
        TEST_ASSERT_EQUAL_UINT16(s[want1[p]], nfs_slot_at(&fs, p));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_move(&fs, s[0], 4));
    const int want2[5] = {4, 1, 2, 3, 0};
    for (uint16_t p = 0; p < 5; p++)
        TEST_ASSERT_EQUAL_UINT16(s[want2[p]], nfs_slot_at(&fs, p));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_move(&fs, s[0], 5));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    for (uint16_t p = 0; p < 5; p++) {
        TEST_ASSERT_EQUAL_UINT16(s[want2[p]], nfs_slot_at(&fs2, p));
        nfs_meta_t m;
        TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs2, s[want2[p]], &m));
        TEST_ASSERT_EQUAL_UINT16(p, m.order);
    }
}

static void test_set_meta_rename_and_group(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t s = put(&fs, "alt.mp3", 5000, 4);
    nfs_meta_t m = {.name = "neu.mp3", .group = 3, .size = 1, .order = 7, .kbps = 64, .rate_hz_div = 2205,
                    .dur_ms = 1234};
    TEST_ASSERT_EQUAL(NFS_OK, nfs_set_meta(&fs, s, &m));
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, nfs_find(&fs, "alt.mp3"));
    TEST_ASSERT_EQUAL_UINT16(s, nfs_find(&fs, "neu.mp3"));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    nfs_meta_t r;
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs2, s, &r));
    TEST_ASSERT_EQUAL_STRING("neu.mp3", r.name);
    TEST_ASSERT_EQUAL_UINT8(3, r.group);
    TEST_ASSERT_EQUAL_UINT32(5000, r.size);
    TEST_ASSERT_EQUAL_UINT16(0, r.order);
    TEST_ASSERT_EQUAL_UINT16(64, r.kbps);
    TEST_ASSERT_EQUAL_UINT16(2205, r.rate_hz_div);
    TEST_ASSERT_EQUAL_UINT32(1234, r.dur_ms);
    check(&fs2, s, 5000, 4);
    m.group = 5;
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_set_meta(&fs2, s, &m));
    TEST_ASSERT_EQUAL(NFS_ERR_NOT_FOUND, nfs_set_meta(&fs2, (uint16_t)(s + 1u), &r));
}

static void test_duplicate_name_rejected(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t a = put(&fs, "a", 10, 1);
    TEST_ASSERT_EQUAL(NFS_ERR_EXISTS, nfs_create(&fs, "a", 0));
    uint16_t b = put(&fs, "b", 10, 2);
    nfs_meta_t m;
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs, b, &m));
    strcpy(m.name, "a");
    TEST_ASSERT_EQUAL(NFS_ERR_EXISTS, nfs_set_meta(&fs, b, &m));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs, a, &m));
    m.group = 2; /* same name: allowed */
    TEST_ASSERT_EQUAL(NFS_OK, nfs_set_meta(&fs, a, &m));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs));
}

static void test_bad_names_rejected(void)
{
    char longname[41];
    memset(longname, 'x', 40);
    longname[40] = 0;
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_create(&fs, "", 0));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_create(&fs, NULL, 0));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_create(&fs, longname, 0));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_create(&fs, "a/b", 0));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_create(&fs, "a\tb", 0));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_create(&fs, "ok", 5));
    longname[39] = 0; /* 39 bytes: allowed */
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, longname, 0));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_close(&fs, NULL));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "\xC3\xA4rger.mp3", 4)); /* UTF-8 */
    TEST_ASSERT_EQUAL(NFS_OK, nfs_close(&fs, NULL));
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, nfs_find(&fs, longname));
}

static void test_full_returns_full(void)
{
    static uint8_t page[PS];
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    fill(page, sizeof page, 5);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "big", 0));
    for (uint32_t i = 0; i < DATA_BLOCKS * PPB; i++)
        TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, page, sizeof page));
    TEST_ASSERT_EQUAL_UINT32(0, nfs_free_blocks(&fs));
    TEST_ASSERT_EQUAL(NFS_ERR_FULL, nfs_write(&fs, page, sizeof page));
    nfs_abort(&fs);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS, nfs_free_blocks(&fs));
    put(&fs, "small", 3000, 1);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 1u, nfs_free_blocks(&fs));
}

static void test_factory_bad_blocks_skipped(void)
{
    fresh();
    sim_flash_set_factory_bad(&sim, NFS_FIRST_DATA);
    sim_flash_set_factory_bad(&sim, 10);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 2u, nfs_free_blocks(&fs));
    TEST_ASSERT_TRUE(bad_bit_in_copy(fs.cur, NFS_FIRST_DATA));
    TEST_ASSERT_TRUE(bad_bit_in_copy(fs.cur, 10));
    uint16_t s = put(&fs, "f", 600000, 8); /* 5 blocks */
    for (uint16_t b = fs.first[s]; b != NFS_NONE; b = fs.next[b])
        TEST_ASSERT_TRUE(b != NFS_FIRST_DATA && b != 10);
    check(&fs, s, 600000, 8);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 7u, nfs_free_blocks(&fs2));
    check(&fs2, s, 600000, 8);
}

static void test_erase_failure_marks_bad(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    sim_flash_set_wear_limit(&sim, NFS_FIRST_DATA, 1);
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, NFS_FIRST_DATA)); /* the next erase of the first data block fails */
    uint16_t s = put(&fs, "f", 3000, 2);
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_bad_new);
    TEST_ASSERT_TRUE(sim_flash_is_bad(&sim, NFS_FIRST_DATA));
    TEST_ASSERT_NOT_EQUAL(NFS_FIRST_DATA, fs.first[s]);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 2u, nfs_free_blocks(&fs));
    TEST_ASSERT_TRUE(bad_bit_in_copy(fs.cur, NFS_FIRST_DATA));
    check(&fs, s, 3000, 2);
}

static void test_program_failure_aborts_upload(void)
{
    static uint8_t data[3 * PS];
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    fill(data, sizeof data, 3);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "f", 0));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, data, 2 * PS));
    uint16_t blk = fs.w_last;
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, blk);
    /* the block fails from now on (the simulator wears a block out only at an erase) */
    sim_flash_set_factory_bad(&sim, blk);
    TEST_ASSERT_EQUAL(NFS_ERR_IO, nfs_write(&fs, data + 2 * PS, PS));
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_bad_new);
    TEST_ASSERT_EQUAL(NFS_ERR_IO, nfs_write(&fs, data, PS)); /* still failing, not counted twice */
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_bad_new);
    nfs_abort(&fs);
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_bad_new);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 1u, nfs_free_blocks(&fs));
    put(&fs, "g", 1000, 4); /* another commit stores the bad list */
    TEST_ASSERT_TRUE(bad_bit_in_copy(fs.cur, blk));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_TRUE((fs2.bad[blk / 32u] >> (blk % 32u)) & 1u);
    TEST_ASSERT_EQUAL_UINT32(DATA_BLOCKS - 2u, nfs_free_blocks(&fs2));
    uint16_t s = put(&fs2, "h", 59u * 1000u, 5);
    for (uint16_t b = fs2.first[s]; b != NFS_NONE; b = fs2.next[b])
        TEST_ASSERT_NOT_EQUAL(blk, b);
}

/* flash_dev_t wrapper around the simulator: fails the program of page 0 of the n-th newly started data block
 * (counted from the arming). */
static uint32_t wrap_page0_left;

static int wrap_prog(void *ctx, uint32_t page, const uint8_t *buf)
{
    if (wrap_page0_left && page >= NFS_FIRST_DATA * PPB && page % PPB == 0u && --wrap_page0_left == 0u)
        return -1;
    return sim_flash_prog((sim_flash_t *)ctx, page, buf);
}

static void test_failed_writer_refuses_until_abort(void)
{
    static uint8_t data[BS + 3u * PS];
    fresh();
    flash_dev_t wdev = dev;
    wdev.prog = wrap_prog;
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &wdev));
    uint16_t a = put(&fs, "a", 5000, 1);
    uint32_t free_before = nfs_free_blocks(&fs);
    fill(data, sizeof data, 2);
    wrap_page0_left = 2; /* page 0 of the writer's second block */
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "b", 0));
    TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, data, BS));
    TEST_ASSERT_EQUAL(NFS_ERR_IO, nfs_write(&fs, data + BS, PS));
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_bad_new);
    TEST_ASSERT_EQUAL(NFS_ERR_IO, nfs_write(&fs, data + BS + PS, PS));
    TEST_ASSERT_EQUAL(NFS_ERR_IO, nfs_close(&fs, NULL));
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_bad_new);
    TEST_ASSERT_EQUAL_UINT32(2, fs.stat_commits); /* format + "a" only */
    nfs_abort(&fs);
    TEST_ASSERT_EQUAL_UINT32(free_before - 1u, nfs_free_blocks(&fs)); /* the failed block stays bad */
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &wdev));
    TEST_ASSERT_EQUAL_UINT16(1, nfs_count(&fs2));
    TEST_ASSERT_EQUAL_UINT16(a, nfs_slot_at(&fs2, 0));
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, nfs_find(&fs2, "b"));
    check(&fs2, a, 5000, 1);
    wrap_page0_left = 0;
}

static void test_ecc_error_on_read_reports_ecc(void)
{
    static uint8_t back[200000];
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t s = put(&fs, "f", 200000, 6);
    uint32_t page = (uint32_t)fs.first[s] * PPB + 1u;
    sim_flash_set_ecc_error(&sim, page);
    TEST_ASSERT_EQUAL_INT32(NFS_ERR_ECC, nfs_read(&fs, s, 0, back, sizeof back));
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_ecc);
    TEST_ASSERT_EQUAL_INT32(NFS_ERR_ECC, nfs_read(&fs, s, PS + 5u, back, 10));
    /* the rest of the file is readable */
    TEST_ASSERT_EQUAL_INT32(PS, nfs_read(&fs, s, 0, back, PS));
    TEST_ASSERT_EQUAL_INT32(1000, nfs_read(&fs, s, 2u * PS, back, 1000));
}

/* An uncorrectable entry page of the current copy must not abort a commit (the other copy is already erased). */
static void test_commit_survives_ecc_on_source_entry_page(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t a = put(&fs, "a", 5000, 1);
    put(&fs, "b", 300000, 2);
    sim_flash_set_ecc_error(&sim, (uint32_t)fs.cur * PPB + 1u); /* first entry page of the current copy */
    TEST_ASSERT_EQUAL(NFS_OK, nfs_move(&fs, a, 1)); /* commit without reading an entry first */
    TEST_ASSERT_EQUAL_UINT32(1, fs.stat_ecc);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs2));
    check(&fs2, nfs_find(&fs2, "a"), 5000, 1);
    check(&fs2, nfs_find(&fs2, "b"), 300000, 2);
}

static void test_commit_alternates_and_newest_wins(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    TEST_ASSERT_EQUAL_UINT8(0, fs.cur);
    TEST_ASSERT_EQUAL_UINT32(1, fs.seq);
    uint16_t a = put(&fs, "a", 10, 1);
    TEST_ASSERT_EQUAL_UINT8(1, fs.cur);
    TEST_ASSERT_EQUAL_UINT32(2, fs.seq);
    put(&fs, "b", 10, 2);
    TEST_ASSERT_EQUAL_UINT8(0, fs.cur);
    TEST_ASSERT_EQUAL_UINT32(3, fs.seq);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_delete(&fs, a));
    TEST_ASSERT_EQUAL_UINT8(1, fs.cur);
    TEST_ASSERT_EQUAL_UINT32(4, fs.seq);
    TEST_ASSERT_EQUAL_UINT32(4, fs.stat_commits);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT8(1, fs2.cur);
    TEST_ASSERT_EQUAL_UINT32(4, fs2.seq);
    TEST_ASSERT_EQUAL_UINT16(1, nfs_count(&fs2));
    TEST_ASSERT_NOT_EQUAL(NFS_NONE, nfs_find(&fs2, "b"));
}

static void test_corrupt_newest_copy_falls_back(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    put(&fs, "a", 10, 1); /* seq 2 in block 1 */
    put(&fs, "b", 10, 2); /* seq 3 in block 0 */
    sim_flash_set_ecc_error(&sim, 0u * PPB + 35u);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT8(1, fs2.cur);
    TEST_ASSERT_EQUAL_UINT32(2, fs2.seq);
    TEST_ASSERT_EQUAL_UINT16(1, nfs_count(&fs2));
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, nfs_find(&fs2, "b"));
    /* a later commit overwrites the broken copy */
    put(&fs2, "c", 10, 3);
    TEST_ASSERT_EQUAL_UINT8(0, fs2.cur);
    TEST_ASSERT_EQUAL_UINT32(3, fs2.seq);
    memset(&fs, 0, sizeof fs);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs, &dev));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs));
    /* both copies broken */
    sim_flash_set_ecc_error(&sim, 0u * PPB + 35u);
    sim_flash_set_ecc_error(&sim, 1u * PPB + 3u);
    TEST_ASSERT_EQUAL(NFS_ERR_NOT_FORMATTED, nfs_mount(&fs2, &dev));
}

static void test_busy_while_writer_open(void)
{
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t a = put(&fs, "a", 3000, 1);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "b", 0));
    uint8_t x[100];
    fill(x, sizeof x, 1);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, x, sizeof x));
    nfs_meta_t m;
    TEST_ASSERT_EQUAL(NFS_OK, nfs_stat(&fs, a, &m));
    TEST_ASSERT_EQUAL(NFS_ERR_BUSY, nfs_delete(&fs, a));
    TEST_ASSERT_EQUAL(NFS_ERR_BUSY, nfs_set_meta(&fs, a, &m));
    TEST_ASSERT_EQUAL(NFS_ERR_BUSY, nfs_move(&fs, a, 0));
    TEST_ASSERT_EQUAL(NFS_ERR_BUSY, nfs_create(&fs, "c", 0));
    TEST_ASSERT_EQUAL(NFS_ERR_BUSY, nfs_format(&fs, &dev));
    check(&fs, a, 3000, 1);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_close(&fs, NULL));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs));
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_write(&fs, x, sizeof x)); /* no writer */
    TEST_ASSERT_EQUAL(NFS_ERR_ARG, nfs_close(&fs, NULL));
}

/* Two files a/b, then sim_flash_set_power_cut(k) and a third upload "c" of 300 000 bytes; after power on a fresh
 * mount must show a and b intact and all blocks of c free. */
static void power_cut_case(uint32_t k, bool cut_in_commit)
{
    static uint8_t data[300000];
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    uint16_t a = put(&fs, "a", 140000, 1), b = put(&fs, "b", 5000, 2);
    uint32_t free_before = nfs_free_blocks(&fs);
    fill(data, sizeof data, 3);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_create(&fs, "c", 0));
    if (cut_in_commit) {
        TEST_ASSERT_EQUAL(NFS_OK, nfs_write(&fs, data, sizeof data));
        sim_flash_set_power_cut(&sim, k); /* 1 = last data page, 2 = directory erase, 3.. = directory pages */
        TEST_ASSERT_NOT_EQUAL(NFS_OK, nfs_close(&fs, NULL));
    } else {
        sim_flash_set_power_cut(&sim, k);
        int rc = NFS_OK;
        for (uint32_t o = 0; o < sizeof data && rc == NFS_OK; o += 1000)
            rc = nfs_write(&fs, data + o, 1000);
        TEST_ASSERT_NOT_EQUAL(NFS_OK, rc);
        nfs_abort(&fs);
    }
    TEST_ASSERT_FALSE(sim_flash_powered(&sim));
    sim_flash_power_on(&sim);
    TEST_ASSERT_EQUAL(NFS_OK, nfs_mount(&fs2, &dev));
    TEST_ASSERT_EQUAL_UINT16(2, nfs_count(&fs2));
    TEST_ASSERT_EQUAL_UINT16(a, nfs_slot_at(&fs2, 0));
    TEST_ASSERT_EQUAL_UINT16(b, nfs_slot_at(&fs2, 1));
    TEST_ASSERT_EQUAL_UINT16(NFS_NONE, nfs_find(&fs2, "c"));
    check(&fs2, a, 140000, 1);
    check(&fs2, b, 5000, 2);
    TEST_ASSERT_EQUAL_UINT32(free_before, nfs_free_blocks(&fs2));
    put(&fs2, "c", 300000, 3);
    check(&fs2, nfs_find(&fs2, "c"), 300000, 3);
}

static void test_power_cut_during_upload(void)
{
    power_cut_case(80, false); /* in the second block of c */
}

static void test_power_cut_during_commit(void)
{
    power_cut_case(12, true); /* an entry page of the new directory copy */
}

static void test_ram_budget(void)
{
    TEST_ASSERT_LESS_OR_EQUAL(12288 - sizeof(w25n_t), sizeof(nfs_t));
}

static void test_crc32_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, ref_crc32(0xFFFFFFFFu, (const uint8_t *)"123456789", 9) ^ 0xFFFFFFFFu);
    fresh();
    TEST_ASSERT_EQUAL(NFS_OK, nfs_format(&fs, &dev));
    static uint8_t pg[PS];
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t p = 0; p < 35; p++) {
        TEST_ASSERT_EQUAL(0, dev.read(dev.ctx, p, 0, pg, PS));
        crc = ref_crc32(crc, pg, PS);
    }
    crc ^= 0xFFFFFFFFu;
    TEST_ASSERT_EQUAL(0, dev.read(dev.ctx, 35, 0, pg, PS));
    TEST_ASSERT_EQUAL_MEMORY("M3FC", pg, 4);
    uint32_t seq = (uint32_t)pg[4] | (uint32_t)pg[5] << 8 | (uint32_t)pg[6] << 16 | (uint32_t)pg[7] << 24;
    uint32_t stored = (uint32_t)pg[8] | (uint32_t)pg[9] << 8 | (uint32_t)pg[10] << 16 | (uint32_t)pg[11] << 24;
    TEST_ASSERT_EQUAL_UINT32(1, seq);
    TEST_ASSERT_EQUAL_HEX32(crc, stored);
    TEST_ASSERT_EQUAL(0, dev.read(dev.ctx, 0, 0, pg, PS));
    TEST_ASSERT_EQUAL_MEMORY("M3FS", pg, 4);
    TEST_ASSERT_TRUE(sim_flash_is_free(&sim, 1u * PPB)); /* copy B erased */
}

void run_nandfs_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_mount_blank_is_not_formatted);
    RUN_TEST(test_format_then_mount_empty);
    RUN_TEST(test_write_close_read_back);
    RUN_TEST(test_file_survives_remount);
    RUN_TEST(test_empty_file);
    RUN_TEST(test_abort_frees_blocks);
    RUN_TEST(test_unclosed_writer_is_freed_at_mount);
    RUN_TEST(test_delete_moves_later_files_up);
    RUN_TEST(test_move_reorders);
    RUN_TEST(test_set_meta_rename_and_group);
    RUN_TEST(test_duplicate_name_rejected);
    RUN_TEST(test_bad_names_rejected);
    RUN_TEST(test_full_returns_full);
    RUN_TEST(test_factory_bad_blocks_skipped);
    RUN_TEST(test_erase_failure_marks_bad);
    RUN_TEST(test_program_failure_aborts_upload);
    RUN_TEST(test_failed_writer_refuses_until_abort);
    RUN_TEST(test_ecc_error_on_read_reports_ecc);
    RUN_TEST(test_commit_survives_ecc_on_source_entry_page);
    RUN_TEST(test_commit_alternates_and_newest_wins);
    RUN_TEST(test_corrupt_newest_copy_falls_back);
    RUN_TEST(test_busy_while_writer_open);
    RUN_TEST(test_power_cut_during_upload);
    RUN_TEST(test_power_cut_during_commit);
    RUN_TEST(test_ram_budget);
    RUN_TEST(test_crc32_check_value);
    free(mem);
    mem = NULL;
}
