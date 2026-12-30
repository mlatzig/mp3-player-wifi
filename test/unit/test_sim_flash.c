/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_flash.h"
#include "test_suites.h"
#include "unity.h"

#define SIM_BLOCKS 16u
#define SIM_PS 2048u
#define SIM_PPB 64u /* 128 KB blocks */
#define NAND_BLOCKS 4u

static sim_flash_t sim;
static void *mem;

static void make(sim_flash_kind_t kind, uint32_t blocks)
{
    size_t n = sim_flash_mem_size(kind, blocks);
    TEST_ASSERT_NOT_EQUAL(0, n);
    free(mem);
    mem = malloc(n);
    TEST_ASSERT_NOT_NULL(mem);
    memset(mem, 0x5A, n); /* format must not depend on the buffer's previous content */
    TEST_ASSERT_TRUE(sim_flash_init(&sim, kind, blocks, mem, n, true));
}

static void fill(uint8_t *buf, uint32_t n, uint32_t seed)
{
    for (uint32_t i = 0; i < n; i++) {
        seed = seed * 1103515245u + 12345u;
        buf[i] = (uint8_t)(seed >> 16);
    }
}

static bool all_ff(const uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (buf[i] != 0xFF)
            return false;
    return true;
}

static void test_geometry_of_the_chips(void)
{
    uint32_t ps, ppb, nb;
    TEST_ASSERT_TRUE(sim_flash_geometry(SIM_FLASH_NAND1G, &ps, &ppb, &nb));
    TEST_ASSERT_EQUAL_UINT32(2048, ps);
    TEST_ASSERT_EQUAL_UINT32(64, ppb);
    TEST_ASSERT_EQUAL_UINT32(1024, nb); /* 128 MB */
    TEST_ASSERT_TRUE(sim_flash_geometry(SIM_FLASH_NAND2G, &ps, &ppb, &nb));
    TEST_ASSERT_EQUAL_UINT32(2048, ps);
    TEST_ASSERT_EQUAL_UINT32(64, ppb);
    TEST_ASSERT_EQUAL_UINT32(2048, nb); /* 256 MB */
    TEST_ASSERT_FALSE(sim_flash_geometry((sim_flash_kind_t)7, &ps, &ppb, &nb));
    /* the page data dominates the state buffer; 0 blocks = the real chip */
    TEST_ASSERT_TRUE(sim_flash_mem_size(SIM_FLASH_NAND1G, 0) >= 128u * 1024u * 1024u);
    TEST_ASSERT_TRUE(sim_flash_mem_size(SIM_FLASH_NAND1G, 0) < 130u * 1024u * 1024u);
    TEST_ASSERT_TRUE(sim_flash_mem_size(SIM_FLASH_NAND2G, 0) >= 256u * 1024u * 1024u);
    TEST_ASSERT_EQUAL(0, sim_flash_mem_size((sim_flash_kind_t)7, 0));
}

static void test_init_checks_the_buffer(void)
{
    size_t n = sim_flash_mem_size(SIM_FLASH_NAND1G, SIM_BLOCKS);
    uint32_t *buf = malloc(n + 4);
    TEST_ASSERT_FALSE(sim_flash_init(&sim, SIM_FLASH_NAND1G, SIM_BLOCKS, buf, n - 1, true));
    TEST_ASSERT_FALSE(sim_flash_init(&sim, SIM_FLASH_NAND1G, SIM_BLOCKS, (uint8_t *)buf + 1, n, true));
    TEST_ASSERT_TRUE(sim_flash_init(&sim, SIM_FLASH_NAND1G, SIM_BLOCKS, buf, n, true));
    free(buf);
}

static void test_formatted_flash_is_erased(void)
{
    make(SIM_FLASH_NAND1G, SIM_BLOCKS);
    uint8_t buf[SIM_PS];
    for (uint32_t p = 0; p < SIM_BLOCKS * SIM_PPB; p++) {
        TEST_ASSERT_TRUE(sim_flash_is_free(&sim, p));
        TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, p, 0, buf, sizeof buf));
        TEST_ASSERT_TRUE(all_ff(buf, sizeof buf));
    }
    for (uint32_t b = 0; b < SIM_BLOCKS; b++)
        TEST_ASSERT_FALSE(sim_flash_is_bad(&sim, b));
    TEST_ASSERT_TRUE(sim_flash_powered(&sim));
    TEST_ASSERT_EQUAL_UINT32(0, sim_flash_bad_blocks(&sim));
}

static void test_read_part_of_a_page(void)
{
    make(SIM_FLASH_NAND1G, SIM_BLOCKS);
    uint8_t a[SIM_PS], r[16];
    fill(a, sizeof a, 7);
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 3, a));
    TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 3, 100, r, sizeof r));
    TEST_ASSERT_EQUAL_MEMORY(a + 100, r, sizeof r);
    TEST_ASSERT_TRUE(sim_flash_read(&sim, 3, SIM_PS - 12u, r, sizeof r) < 0);          /* beyond the page */
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, sim_flash_read(&sim, SIM_BLOCKS * SIM_PPB, 0, r, 1));     /* beyond the chip */
    TEST_ASSERT_TRUE(sim_flash_prog(&sim, SIM_BLOCKS * SIM_PPB, a) < 0);
    TEST_ASSERT_TRUE(sim_flash_erase(&sim, SIM_BLOCKS) < 0);
}

static void test_nand_page_once_per_erase(void)
{
    make(SIM_FLASH_NAND1G, NAND_BLOCKS);
    static uint8_t a[2048], r[2048];
    memset(a, 0xFF, sizeof a); /* even an all-FFh program counts: the page is not free any more */
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 0, a));
    TEST_ASSERT_FALSE(sim_flash_is_free(&sim, 0));
    fill(a, sizeof a, 3);
    TEST_ASSERT_TRUE(sim_flash_prog(&sim, 0, a) < 0);
    TEST_ASSERT_EQUAL_UINT32(1, sim.stats.violations);
    TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 0, 0, r, sizeof r));
    TEST_ASSERT_TRUE(all_ff(r, sizeof r)); /* the rejected program changed nothing */
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 0));
    TEST_ASSERT_TRUE(sim_flash_is_free(&sim, 0));
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 0, a));
    TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 0, 0, r, sizeof r));
    TEST_ASSERT_EQUAL_MEMORY(a, r, sizeof r);
}

static void test_nand_pages_in_ascending_order(void)
{
    make(SIM_FLASH_NAND1G, NAND_BLOCKS);
    static uint8_t a[2048];
    fill(a, sizeof a, 4);
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 64 + 5, a));     /* skipping pages is fine */
    TEST_ASSERT_TRUE(sim_flash_prog(&sim, 64 + 2, a) < 0);     /* going back is not */
    TEST_ASSERT_EQUAL_UINT32(1, sim.stats.violations);
    TEST_ASSERT_TRUE(sim_flash_is_free(&sim, 64 + 2));
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 64 + 6, a));
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 2, a));          /* another block: independent */
}

static void test_factory_bad_block(void)
{
    make(SIM_FLASH_NAND1G, NAND_BLOCKS);
    static uint8_t a[2048];
    fill(a, sizeof a, 5);
    sim_flash_set_factory_bad(&sim, 2);
    TEST_ASSERT_TRUE(sim_flash_is_bad(&sim, 2));
    TEST_ASSERT_FALSE(sim_flash_is_bad(&sim, 1));
    TEST_ASSERT_TRUE(sim_flash_erase(&sim, 2) < 0);
    TEST_ASSERT_TRUE(sim_flash_prog(&sim, 2 * 64, a) < 0);
    TEST_ASSERT_EQUAL_UINT32(1, sim_flash_bad_blocks(&sim));
    TEST_ASSERT_EQUAL_UINT32(0, sim.stats.violations);
}

static void test_wear_out_after_n_erases(void)
{
    make(SIM_FLASH_NAND1G, SIM_BLOCKS);
    uint8_t a[SIM_PS];
    fill(a, sizeof a, 6);
    sim_flash_set_wear_limit(&sim, 3, 2);
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 3));
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 3));
    TEST_ASSERT_TRUE(sim_flash_erase(&sim, 3) < 0); /* the third erase fails */
    TEST_ASSERT_TRUE(sim_flash_prog(&sim, 3 * SIM_PPB, a) < 0);
    TEST_ASSERT_FALSE(sim_flash_is_bad(&sim, 3)); /* until the FTL marks it */
    TEST_ASSERT_EQUAL_UINT32(1, sim_flash_bad_blocks(&sim));
    sim_flash_mark_bad(&sim, 3);
    TEST_ASSERT_TRUE(sim_flash_is_bad(&sim, 3));
    TEST_ASSERT_EQUAL_UINT32(1, sim_flash_bad_blocks(&sim));
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 4)); /* other blocks unaffected */
    /* all blocks at once */
    sim_flash_set_wear_limit(&sim, SIM_FLASH_ALL_BLOCKS, 1);
    TEST_ASSERT_TRUE(sim_flash_erase(&sim, 4) < 0); /* block 4 has one erase already */
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 5));
    TEST_ASSERT_TRUE(sim_flash_erase(&sim, 5) < 0);
}

static void test_ecc_error_until_erase(void)
{
    make(SIM_FLASH_NAND1G, NAND_BLOCKS);
    static uint8_t a[2048], r[2048];
    fill(a, sizeof a, 8);
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 70, a));
    sim_flash_set_ecc_error(&sim, 70);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, sim_flash_read(&sim, 70, 0, r, sizeof r));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, sim_flash_read(&sim, 70, 10, r, 4));
    TEST_ASSERT_EQUAL_UINT32(2, sim.stats.read_errors);
    TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 71, 0, r, sizeof r));
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 1));
    TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 70, 0, r, sizeof r));
    TEST_ASSERT_TRUE(all_ff(r, sizeof r));
}

static void test_power_cut_state(void)
{
    make(SIM_FLASH_NAND1G, SIM_BLOCKS);
    uint8_t a[SIM_PS], r[SIM_PS];
    fill(a, sizeof a, 9);
    sim_flash_set_power_cut(&sim, 3);
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 0, a));
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 5));
    TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 0, 0, r, sizeof r)); /* reads do not count */
    TEST_ASSERT_TRUE(sim_flash_powered(&sim));
    TEST_ASSERT_TRUE(sim_flash_prog(&sim, 1, a) < 0); /* the third operation is interrupted */
    TEST_ASSERT_FALSE(sim_flash_powered(&sim));
    TEST_ASSERT_EQUAL_UINT32(1, sim.stats.power_cuts);
    /* every later operation fails (reads: not an ECC error) */
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, sim_flash_read(&sim, 0, 0, r, sizeof r));
    TEST_ASSERT_TRUE(sim_flash_prog(&sim, 2, a) < 0);
    TEST_ASSERT_TRUE(sim_flash_erase(&sim, 6) < 0);
    TEST_ASSERT_FALSE(sim_flash_is_free(&sim, 3));
    TEST_ASSERT_FALSE(sim_flash_is_bad(&sim, 6));
    sim_flash_mark_bad(&sim, 6);
    sim_flash_power_on(&sim);
    TEST_ASSERT_TRUE(sim_flash_powered(&sim));
    TEST_ASSERT_FALSE(sim_flash_is_bad(&sim, 6)); /* mark_bad was ignored without power */
    TEST_ASSERT_TRUE(sim_flash_is_free(&sim, 2));
    TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 0, 0, r, sizeof r));
    TEST_ASSERT_EQUAL_MEMORY(a, r, sizeof r);
    /* the cut is disarmed after power-on */
    for (int i = 0; i < 10; i++)
        TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 7));
}

/* A power cut armed for erases only: programs do not count. */
static void test_power_cut_on_erase_only(void)
{
    make(SIM_FLASH_NAND1G, SIM_BLOCKS);
    static uint8_t a[SIM_PS];
    fill(a, sizeof a, 12);
    sim_flash_set_power_cut_erase(&sim, 2);
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 0, a));
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 3));
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 1, a));
    TEST_ASSERT_TRUE(sim_flash_powered(&sim));
    TEST_ASSERT_TRUE(sim_flash_erase(&sim, 4) < 0);
    TEST_ASSERT_FALSE(sim_flash_powered(&sim));
    TEST_ASSERT_EQUAL_UINT32(1, sim.stats.power_cuts);
    sim_flash_power_on(&sim);
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 4));
}

/* Interrupted NAND program: unchanged and free, or complete, or partially programmed with an ECC error. */
static void test_power_cut_nand_program(void)
{
    static uint8_t a[2048], r[2048];
    int ecc = 0;
    for (uint32_t seed = 1; seed <= 50; seed++) {
        make(SIM_FLASH_NAND1G, NAND_BLOCKS);
        sim_flash_seed(&sim, seed);
        fill(a, sizeof a, seed + 100);
        sim_flash_set_power_cut(&sim, 1);
        TEST_ASSERT_TRUE(sim_flash_prog(&sim, 64, a) < 0);
        sim_flash_power_on(&sim);
        if (sim_flash_is_free(&sim, 64))
            continue; /* cut before anything changed */
        if (sim_flash_read(&sim, 64, 0, r, sizeof r) == 0) {
            TEST_ASSERT_EQUAL_MEMORY(a, r, sizeof r); /* complete */
        } else {
            ecc++;
        }
        TEST_ASSERT_TRUE(sim_flash_prog(&sim, 64, a) < 0); /* programmed (partially): not again */
    }
    TEST_ASSERT_TRUE(ecc > 25);
}

/* Interrupted erase: each page erased, unchanged or partially erased (an ECC error). */
static void test_power_cut_erase(void)
{
    static uint8_t a[SIM_PS], r[SIM_PS];
    int erased = 0, unchanged = 0, partial = 0;
    for (uint32_t seed = 1; seed <= 20; seed++) {
        make(SIM_FLASH_NAND1G, SIM_BLOCKS);
        sim_flash_seed(&sim, seed);
        fill(a, sizeof a, seed);
        for (uint32_t p = 2 * SIM_PPB; p < 3 * SIM_PPB; p++)
            TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, p, a));
        sim_flash_set_power_cut(&sim, 1);
        TEST_ASSERT_TRUE(sim_flash_erase(&sim, 2) < 0);
        sim_flash_power_on(&sim);
        for (uint32_t p = 2 * SIM_PPB; p < 3 * SIM_PPB; p++) {
            int rc = sim_flash_read(&sim, p, 0, r, sizeof r);
            if (rc == FLASH_DEV_ERR_ECC) {
                partial++;
                TEST_ASSERT_FALSE(sim_flash_is_free(&sim, p));
            } else {
                TEST_ASSERT_EQUAL(0, rc);
                if (all_ff(r, sizeof r)) {
                    erased++;
                    TEST_ASSERT_TRUE(sim_flash_is_free(&sim, p));
                } else {
                    TEST_ASSERT_EQUAL_MEMORY(a, r, sizeof r);
                    unchanged++;
                }
            }
        }
        TEST_ASSERT_EQUAL(0, sim_flash_read(&sim, 3 * SIM_PPB, 0, r, sizeof r)); /* next block untouched */
        TEST_ASSERT_TRUE(all_ff(r, sizeof r));
    }
    TEST_ASSERT_TRUE(erased > 0);
    TEST_ASSERT_TRUE(unchanged > 0);
    TEST_ASSERT_TRUE(partial > 0);
}

static void test_flash_dev_callbacks(void)
{
    make(SIM_FLASH_NAND1G, SIM_BLOCKS);
    flash_dev_t dev;
    sim_flash_dev(&sim, &dev);
    TEST_ASSERT_EQUAL_UINT32(SIM_PS, dev.page_size);
    TEST_ASSERT_EQUAL_UINT32(SIM_PPB, dev.pages_per_block);
    TEST_ASSERT_EQUAL_UINT32(SIM_BLOCKS, dev.num_blocks);
    TEST_ASSERT_EQUAL_PTR(&sim, dev.ctx);
    uint8_t a[SIM_PS], r[SIM_PS];
    fill(a, sizeof a, 10);
    TEST_ASSERT_TRUE(dev.is_free(dev.ctx, SIM_PPB + 12u));
    TEST_ASSERT_EQUAL(0, dev.prog(dev.ctx, SIM_PPB + 12u, a));
    TEST_ASSERT_FALSE(dev.is_free(dev.ctx, SIM_PPB + 12u));
    TEST_ASSERT_EQUAL(0, dev.read(dev.ctx, SIM_PPB + 12u, 0, r, sizeof r));
    TEST_ASSERT_EQUAL_MEMORY(a, r, sizeof r);
    TEST_ASSERT_EQUAL(0, dev.erase(dev.ctx, 1));
    TEST_ASSERT_TRUE(dev.is_free(dev.ctx, SIM_PPB + 12u));
    dev.mark_bad(dev.ctx, 1);
    TEST_ASSERT_TRUE(dev.is_bad(dev.ctx, 1));
}

static void test_save_and_load_file(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s%s", MP3PW_TEST_TMP_PREFIX, "sim_flash.bin");
    make(SIM_FLASH_NAND1G, SIM_BLOCKS);
    uint8_t a[SIM_PS], r[SIM_PS];
    fill(a, sizeof a, 11);
    TEST_ASSERT_EQUAL(0, sim_flash_prog(&sim, 20, a));
    sim_flash_mark_bad(&sim, 7);
    TEST_ASSERT_EQUAL(0, sim_flash_erase(&sim, 9));
    TEST_ASSERT_EQUAL(0, sim_flash_save(&sim, path));

    size_t n = sim_flash_mem_size(SIM_FLASH_NAND1G, SIM_BLOCKS);
    void *mem2 = malloc(n);
    sim_flash_t s2;
    TEST_ASSERT_TRUE(sim_flash_init(&s2, SIM_FLASH_NAND1G, SIM_BLOCKS, mem2, n, true));
    TEST_ASSERT_EQUAL(0, sim_flash_load(&s2, path));
    TEST_ASSERT_EQUAL(0, sim_flash_read(&s2, 20, 0, r, sizeof r));
    TEST_ASSERT_EQUAL_MEMORY(a, r, sizeof r);
    TEST_ASSERT_TRUE(sim_flash_is_bad(&s2, 7));
    TEST_ASSERT_EQUAL_UINT32(1, s2.erase_count[9]);
    free(mem2);

    /* a file of another size is rejected */
    sim_flash_t s3;
    size_t n3 = sim_flash_mem_size(SIM_FLASH_NAND1G, SIM_BLOCKS * 2u);
    void *mem3 = malloc(n3);
    TEST_ASSERT_TRUE(sim_flash_init(&s3, SIM_FLASH_NAND1G, SIM_BLOCKS * 2u, mem3, n3, true));
    TEST_ASSERT_TRUE(sim_flash_load(&s3, path) < 0);
    free(mem3);
    remove(path);
    TEST_ASSERT_TRUE(sim_flash_load(&sim, path) < 0); /* missing file */
}

void run_sim_flash_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_geometry_of_the_chips);
    RUN_TEST(test_init_checks_the_buffer);
    RUN_TEST(test_formatted_flash_is_erased);
    RUN_TEST(test_read_part_of_a_page);
    RUN_TEST(test_nand_page_once_per_erase);
    RUN_TEST(test_nand_pages_in_ascending_order);
    RUN_TEST(test_factory_bad_block);
    RUN_TEST(test_wear_out_after_n_erases);
    RUN_TEST(test_ecc_error_until_erase);
    RUN_TEST(test_power_cut_state);
    RUN_TEST(test_power_cut_on_erase_only);
    RUN_TEST(test_power_cut_nand_program);
    RUN_TEST(test_power_cut_erase);
    RUN_TEST(test_flash_dev_callbacks);
    RUN_TEST(test_save_and_load_file);
    free(mem);
    mem = NULL;
}
