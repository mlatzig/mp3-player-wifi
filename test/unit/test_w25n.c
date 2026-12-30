/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* Tests of the W25N SPI-NAND driver (w25n.c) against the command-level chip simulation (sim_w25n_chip.c). */
#include <stdlib.h>
#include <string.h>

#include "mp3pw/w25n.h"
#include "sim_w25n_chip.h"
#include "test_suites.h"
#include "unity.h"

static sim_flash_t flash;
static void *mem;
static sim_w25n_chip_t chip;
static w25n_spi_t spi;
static w25n_t n;
static uint8_t data[W25N_PAGE], rd[W25N_PAGE + W25N_SPARE_MAX];

static void make(w25n_model_t model, uint32_t blocks)
{
    sim_flash_kind_t kind = model == W25N_01GV ? SIM_FLASH_NAND1G : SIM_FLASH_NAND2G;
    size_t size = sim_flash_mem_size(kind, blocks);
    free(mem);
    mem = malloc(size);
    TEST_ASSERT_NOT_NULL(mem);
    TEST_ASSERT_TRUE(sim_flash_init(&flash, kind, blocks, mem, size, true));
    TEST_ASSERT_TRUE(sim_w25n_init(&chip, &flash, model));
    sim_w25n_spi(&chip, &spi);
}

static w25n_init_t start_blocks(uint32_t blocks)
{
    w25n_config_t cfg = {.max_blocks = blocks};
    return w25n_init(&n, &spi, &cfg);
}

static w25n_init_t start(void)
{
    return start_blocks(flash.num_blocks);
}

/* Power off and on: the chip's volatile state is lost, the array kept. */
static void power_cycle(void)
{
    sim_flash_power_on(&flash);
    sim_w25n_power_on(&chip);
}

static void fill(uint8_t *buf, uint32_t len, uint32_t seed)
{
    for (uint32_t i = 0; i < len; i++) {
        seed = seed * 1103515245u + 12345u;
        buf[i] = (uint8_t)(seed >> 16);
    }
}

static void program_page(uint32_t page, uint32_t seed)
{
    fill(data, W25N_PAGE, seed);
    TEST_ASSERT_EQUAL(0, w25n_program(&n, page, data));
}

static void check_page(uint32_t page, uint32_t seed)
{
    fill(data, W25N_PAGE, seed);
    TEST_ASSERT_EQUAL(0, w25n_read(&n, page, 0, rd, W25N_PAGE));
    TEST_ASSERT_EQUAL_MEMORY(data, rd, W25N_PAGE);
}

static void no_driver_bugs(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.busy_ignored); /* never a command while BUSY */
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.reset_while_busy);
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.unknown);
    TEST_ASSERT_EQUAL_UINT32(0, flash.stats.violations);  /* once per erase, in ascending order */
}

/* ---- the simulated chip itself ---- */

static void test_sim_chip_rules(void)
{
    make(W25N_01GV, 8);
    uint8_t rx[4];
    /* within tPUW after power-up the status register write is ignored */
    const uint8_t wsr0[3] = {W25N_CMD_WRITE_SR, W25N_SR1, 0};
    sim_w25n_xfer(&chip, wsr0, 3, NULL, 0, NULL, 0);
    TEST_ASSERT_EQUAL_HEX8(0x7C, chip.sr1);
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.puw_ignored);
    chip.now_us += SIM_W25N_PUW_US;
    const uint8_t sr3[2] = {W25N_CMD_READ_SR, W25N_SR3};
    sim_w25n_xfer(&chip, sr3, 2, NULL, 0, rx, 1);
    TEST_ASSERT_EQUAL_HEX8(0x00, rx[0]);
    const uint8_t sr1[2] = {W25N_CMD_READ_SR, W25N_SR1};
    sim_w25n_xfer(&chip, sr1, 2, NULL, 0, rx, 1);
    TEST_ASSERT_EQUAL_HEX8(0x7C, rx[0]); /* power-up: protected */
    const uint8_t id[2] = {W25N_CMD_JEDEC_ID, 0};
    sim_w25n_xfer(&chip, id, 2, NULL, 0, rx, 3);
    TEST_ASSERT_EQUAL_HEX8(0xEF, rx[0]);
    TEST_ASSERT_EQUAL_HEX8(0xAA, rx[1]);
    TEST_ASSERT_EQUAL_HEX8(0x21, rx[2]);
    /* erase without write enable: ignored */
    const uint8_t er[4] = {W25N_CMD_BLOCK_ERASE, 0, 0, 64};
    sim_w25n_xfer(&chip, er, 4, NULL, 0, NULL, 0);
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.wel_ignored);
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.erases);
    /* unprotect, write enable, erase: busy for a while; a page read then is ignored */
    const uint8_t wsr[3] = {W25N_CMD_WRITE_SR, W25N_SR1, 0};
    sim_w25n_xfer(&chip, wsr, 3, NULL, 0, NULL, 0);
    const uint8_t we = W25N_CMD_WRITE_ENABLE;
    sim_w25n_xfer(&chip, &we, 1, NULL, 0, NULL, 0);
    sim_w25n_xfer(&chip, er, 4, NULL, 0, NULL, 0);
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.erases);
    sim_w25n_xfer(&chip, sr3, 2, NULL, 0, rx, 1);
    TEST_ASSERT_EQUAL_HEX8(W25N_SR3_BUSY, rx[0]); /* WEL cleared, busy */
    const uint8_t pdr[4] = {W25N_CMD_PAGE_DATA_READ, 0, 0, 64};
    sim_w25n_xfer(&chip, pdr, 4, NULL, 0, NULL, 0);
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.busy_ignored);
    /* no power: everything reads FFh */
    sim_flash_set_power_cut(&flash, 1);
    TEST_ASSERT_TRUE(sim_flash_erase(&flash, 3) < 0);
    sim_w25n_xfer(&chip, id, 2, NULL, 0, rx, 3);
    TEST_ASSERT_EQUAL_HEX8(0xFF, rx[0]);
    sim_flash_power_on(&flash);
}

/* ---- init ---- */

static void test_init_identifies_01gv(void)
{
    make(W25N_01GV, 16);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_EQUAL(W25N_01GV, n.model);
    TEST_ASSERT_EQUAL_HEX8(0xEF, n.id[0]);
    TEST_ASSERT_EQUAL_HEX8(0xAA, n.id[1]);
    TEST_ASSERT_EQUAL_HEX8(0x21, n.id[2]);
    TEST_ASSERT_EQUAL_UINT32(16, n.num_blocks);
    TEST_ASSERT_EQUAL_UINT32(1024, n.chip_blocks);
    TEST_ASSERT_EQUAL_UINT32(64, n.spare_size);
    TEST_ASSERT_EQUAL_HEX8(0x7C, n.sr_found[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00, w25n_read_sr(&n, W25N_SR1)); /* protection cleared */
    uint8_t sr2 = w25n_read_sr(&n, W25N_SR2);
    TEST_ASSERT_TRUE(sr2 & W25N_SR2_ECC_E);
    TEST_ASSERT_TRUE(sr2 & W25N_SR2_BUF);
    TEST_ASSERT_EQUAL_UINT32(0, n.st.factory_bad);
    no_driver_bugs();
}

static void test_init_identifies_02kv(void)
{
    make(W25N_02KV, 16);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_EQUAL(W25N_02KV, n.model);
    TEST_ASSERT_EQUAL_HEX8(0x22, n.id[2]);
    TEST_ASSERT_EQUAL_UINT32(2048, n.chip_blocks);
    TEST_ASSERT_EQUAL_UINT32(128, n.spare_size);
    uint8_t sr2 = w25n_read_sr(&n, W25N_SR2);
    TEST_ASSERT_EQUAL_HEX8(W25N_SR2_ECC_E | W25N_SR2_BUF | 0x01u, sr2); /* H-DIS kept */
    no_driver_bugs();
}

static void test_init_uses_the_whole_chip_by_default(void)
{
    make(W25N_01GV, 8); /* the simulation has fewer blocks; blocks behind it read FFh (not bad) */
    TEST_ASSERT_EQUAL(W25N_INIT_OK, w25n_init(&n, &spi, NULL));
    TEST_ASSERT_EQUAL_UINT32(1024, n.num_blocks);
    TEST_ASSERT_EQUAL_UINT8(W25N_CMD_FAST_READ, n.read_cmd);
    TEST_ASSERT_FALSE(n.verify);
    w25n_config_t cfg = {.max_blocks = 5000};
    TEST_ASSERT_EQUAL(W25N_INIT_OK, w25n_init(&n, &spi, &cfg));
    TEST_ASSERT_EQUAL_UINT32(1024, n.num_blocks); /* never more than the chip has */
}

static void test_init_fails_without_a_chip(void)
{
    make(W25N_01GV, 8);
    chip.id[1] = 0x40; /* a W25Q NOR answers EF 40 18 */
    chip.id[2] = 0x18;
    TEST_ASSERT_EQUAL(W25N_INIT_NO_CHIP, start());
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_read(&n, 0, 0, rd, 16));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 0, data));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_erase(&n, 0));
    TEST_ASSERT_FALSE(w25n_is_free(&n, 0));
    /* nothing on the bus at all (MISO pulled up: BUSY never clears) */
    make(W25N_01GV, 8);
    sim_flash_set_power_cut(&flash, 1);
    TEST_ASSERT_TRUE(sim_flash_erase(&flash, 0) < 0);
    TEST_ASSERT_NOT_EQUAL(W25N_INIT_OK, start());
    sim_flash_power_on(&flash);
}

static void test_init_fails_when_the_protection_stays(void)
{
    make(W25N_01GV, 8);
    chip.sr1_locked = true;
    TEST_ASSERT_EQUAL(W25N_INIT_PROTECTED, start());
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 0, data));
}

/* tPUW: right after power-up the chip ignores the status register writes - init repeats them (bounded). */
static void test_init_waits_for_tpuw(void)
{
    make(W25N_01GV, 8);
    chip.puw_us = 8000;
    sim_w25n_power_on(&chip);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_TRUE(chip.stats.puw_ignored > 0);
    TEST_ASSERT_TRUE(n.st.puw_retries > 0);
    TEST_ASSERT_EQUAL_HEX8(0x00, w25n_read_sr(&n, W25N_SR1));
    no_driver_bugs();
    chip.puw_us = 100000; /* longer than W25N_TIMEOUT_PUW_US: gives up */
    sim_w25n_power_on(&chip);
    TEST_ASSERT_EQUAL(W25N_INIT_PROTECTED, start());
}

/* An MCU-only reset during a chip operation: init waits for BUSY before the Device Reset. */
static void test_init_waits_before_reset(void)
{
    make(W25N_01GV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    uint8_t we = W25N_CMD_WRITE_ENABLE;
    sim_w25n_xfer(&chip, &we, 1, NULL, 0, NULL, 0);
    const uint8_t er[4] = {W25N_CMD_BLOCK_ERASE, 0, 0, 64};
    sim_w25n_xfer(&chip, er, 4, NULL, 0, NULL, 0); /* 2 ms busy */
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.reset_while_busy);
    no_driver_bugs();
}

/* A W25N01GVxxxT powers up in continuous read mode (BUF = 0): init switches to buffer read mode. */
static void test_init_sets_buffer_read_mode(void)
{
    make(W25N_01GV, 8);
    chip.power_up_buf0 = true;
    sim_w25n_power_on(&chip);
    TEST_ASSERT_FALSE(chip.sr2 & W25N_SR2_BUF);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_TRUE(w25n_read_sr(&n, W25N_SR2) & W25N_SR2_BUF);
    program_page(65, 7);
    fill(data, W25N_PAGE, 7);
    TEST_ASSERT_EQUAL(0, w25n_read(&n, 65, 1000, rd, 100));
    TEST_ASSERT_EQUAL_MEMORY(data + 1000, rd, 100);
    no_driver_bugs();
}

/* ---- read / program / erase ---- */

static void test_program_and_read(void)
{
    make(W25N_01GV, 16);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    program_page(70, 1);
    program_page(71, 2);
    check_page(70, 1);
    TEST_ASSERT_EQUAL_UINT32(2, chip.stats.loads);
    TEST_ASSERT_EQUAL_UINT32(2, chip.stats.programs);
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.wel_ignored);
    /* partial reads of the page in the data buffer: no new Page Data Read */
    uint32_t loads = chip.stats.page_reads;
    fill(data, W25N_PAGE, 1);
    TEST_ASSERT_EQUAL(0, w25n_read(&n, 70, 1000, rd, 48));
    TEST_ASSERT_EQUAL_MEMORY(data + 1000, rd, 48);
    TEST_ASSERT_EQUAL(0, w25n_read(&n, 70, 2047, rd, 1));
    TEST_ASSERT_EQUAL_HEX8(data[2047], rd[0]);
    TEST_ASSERT_EQUAL_UINT32(loads, chip.stats.page_reads);
    TEST_ASSERT_TRUE(n.st.buffer_hits >= 2);
    check_page(71, 2);
    TEST_ASSERT_EQUAL_UINT32(loads + 1, chip.stats.page_reads);
    /* the spare area: bad block marker FFh (good block), ECC parity written by the program */
    TEST_ASSERT_EQUAL(0, w25n_read(&n, 70, W25N_PAGE, rd, 64));
    TEST_ASSERT_EQUAL_HEX8(0xFF, rd[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00, rd[8]);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_read(&n, 70, W25N_PAGE, rd, 65)); /* beyond the 01GV spare area */
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_read(&n, 16 * 64, 0, rd, 16));    /* beyond the blocks in use */
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 16 * 64, data));
    /* a program replaces the buffer content: the next read of 70 loads it again */
    program_page(72, 3);
    check_page(70, 1);
    no_driver_bugs();
}

static void test_ecc_status_decoding(void)
{
    TEST_ASSERT_EQUAL(W25N_ECC_OK, w25n_ecc_decode(W25N_01GV, 0x00));
    TEST_ASSERT_EQUAL(W25N_ECC_OK, w25n_ecc_decode(W25N_01GV, 0x4F)); /* other bits ignored */
    TEST_ASSERT_EQUAL(W25N_ECC_CORRECTED, w25n_ecc_decode(W25N_01GV, 0x10));
    TEST_ASSERT_EQUAL(W25N_ECC_FAILED, w25n_ecc_decode(W25N_01GV, 0x20));
    TEST_ASSERT_EQUAL(W25N_ECC_FAILED, w25n_ecc_decode(W25N_01GV, 0x30)); /* multiple pages (continuous read) */
    TEST_ASSERT_EQUAL(W25N_ECC_OK, w25n_ecc_decode(W25N_02KV, 0x00));
    TEST_ASSERT_EQUAL(W25N_ECC_CORRECTED, w25n_ecc_decode(W25N_02KV, 0x10));
    TEST_ASSERT_EQUAL(W25N_ECC_FAILED, w25n_ecc_decode(W25N_02KV, 0x20));
    TEST_ASSERT_EQUAL(W25N_ECC_REFRESH, w25n_ecc_decode(W25N_02KV, 0x30)); /* corrected, above the threshold */
}

static void test_uncorrectable_read_is_an_ecc_error(void)
{
    make(W25N_01GV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    program_page(10, 4);
    sim_flash_set_ecc_error(&flash, 10);
    uint32_t loads = chip.stats.page_reads;
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, w25n_read(&n, 10, 0, rd, 32));
    TEST_ASSERT_EQUAL_UINT32(loads + 2, chip.stats.page_reads); /* one retry */
    TEST_ASSERT_EQUAL_UINT32(1, n.st.ecc_failed);
    TEST_ASSERT_EQUAL_UINT32(1, n.st.ecc_retries);
    fill(data, W25N_PAGE, 4);
    TEST_ASSERT_EQUAL_MEMORY(data, rd, 32); /* the (raw) data comes anyway */
    /* again from the buffer: still an error */
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, w25n_read(&n, 10, 100, rd, 32));
    flash_dev_t dev;
    w25n_flash_dev(&n, &dev);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, dev.read(dev.ctx, 10, 0, rd, 16));
    no_driver_bugs();
}

static void test_corrected_reads(void)
{
    make(W25N_01GV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    program_page(3, 1);
    program_page(4, 2);
    TEST_ASSERT_TRUE(sim_w25n_set_flips(&chip, 3, 1));
    TEST_ASSERT_TRUE(sim_w25n_set_flips(&chip, 4, 2)); /* 01GV: 1 bit per sector correctable */
    check_page(3, 1);
    TEST_ASSERT_EQUAL_UINT32(1, n.st.ecc_corrected);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, w25n_read(&n, 4, 0, rd, 16));
    make(W25N_02KV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    program_page(3, 1);
    program_page(4, 2);
    program_page(5, 3);
    TEST_ASSERT_TRUE(sim_w25n_set_flips(&chip, 3, 3));
    TEST_ASSERT_TRUE(sim_w25n_set_flips(&chip, 4, 6)); /* above the threshold of 4: corrected, refresh advised */
    TEST_ASSERT_TRUE(sim_w25n_set_flips(&chip, 5, 9)); /* beyond 8 bits */
    check_page(3, 1);
    check_page(4, 2);
    TEST_ASSERT_EQUAL_UINT32(1, n.st.ecc_corrected);
    TEST_ASSERT_EQUAL_UINT32(1, n.st.ecc_refresh);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, w25n_read(&n, 5, 0, rd, 16));
    no_driver_bugs();
}

static void test_erase_and_failures(void)
{
    make(W25N_01GV, 8);
    sim_flash_set_wear_limit(&flash, 2, 1); /* block 2: the second erase fails, programs fail from then on */
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    for (uint32_t p = 64; p < 70; p++)
        program_page(p, p);
    TEST_ASSERT_FALSE(w25n_is_free(&n, 64));
    TEST_ASSERT_EQUAL(0, w25n_erase(&n, 1));
    TEST_ASSERT_TRUE(w25n_is_free(&n, 64));
    TEST_ASSERT_TRUE(w25n_is_free(&n, 69));
    TEST_ASSERT_EQUAL(0, w25n_read(&n, 64, 0, rd, W25N_PAGE));
    for (uint32_t i = 0; i < W25N_PAGE; i++)
        TEST_ASSERT_EQUAL_HEX8(0xFF, rd[i]);
    TEST_ASSERT_EQUAL(0, w25n_erase(&n, 2));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_erase(&n, 2)); /* E-FAIL */
    TEST_ASSERT_EQUAL_UINT32(1, n.st.erase_fails);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 128, data)); /* P-FAIL */
    TEST_ASSERT_EQUAL_UINT32(1, n.st.prog_fails);
    /* a protected array (BP bits set again): program and erase fail */
    const uint8_t wsr[3] = {W25N_CMD_WRITE_SR, W25N_SR1, 0x78};
    sim_w25n_xfer(&chip, wsr, 3, NULL, 0, NULL, 0);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 192, data));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_erase(&n, 3));
    TEST_ASSERT_EQUAL_UINT32(2, chip.stats.protected_rejects);
    no_driver_bugs();
}

/* A write-disabled chip ignores Program Execute without P-FAIL: the driver checks WEL first. */
static void test_write_enable_is_checked(void)
{
    make(W25N_01GV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    chip.ignore_write_enable = true;
    fill(data, W25N_PAGE, 1);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 5, data));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_erase(&n, 1));
    TEST_ASSERT_EQUAL_UINT32(2, n.st.wel_fails);
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.programs);
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.erases);
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.wel_ignored); /* nothing sent that needs WEL */
}

static uint32_t polls;
static void count_poll(void *ctx)
{
    (void)ctx;
    polls++;
}

static void test_busy_polling_and_timeout(void)
{
    make(W25N_01GV, 8);
    spi.poll = count_poll;
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    polls = 0;
    TEST_ASSERT_EQUAL(0, w25n_erase(&n, 1)); /* 2 ms busy */
    TEST_ASSERT_TRUE(polls > 10);
    chip.stuck_busy = true;
    uint32_t t = chip.stats.transactions;
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_read(&n, 70, 0, rd, 16));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_erase(&n, 2));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 64, data));
    TEST_ASSERT_TRUE(n.st.timeouts >= 3);
    TEST_ASSERT_TRUE(chip.stats.transactions - t < 100000u); /* bounded by the timeouts */
    /* only the first command went to the busy chip; after the timeout the driver waits for ready first */
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.busy_ignored);
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.erases);
    chip.stuck_busy = false;
    TEST_ASSERT_EQUAL(0, w25n_erase(&n, 2)); /* the chip recovered */
}

/* ---- bad blocks ---- */

static void test_factory_bad_blocks_are_scanned(void)
{
    make(W25N_01GV, 16);
    sim_flash_set_factory_bad(&flash, 3);
    sim_flash_set_factory_bad(&flash, 9);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_EQUAL_UINT32(2, n.st.factory_bad);
    TEST_ASSERT_TRUE(w25n_is_bad(&n, 3));
    TEST_ASSERT_TRUE(w25n_is_bad(&n, 9));
    TEST_ASSERT_FALSE(w25n_is_bad(&n, 4));
    TEST_ASSERT_TRUE(w25n_is_bad(&n, 16)); /* outside the blocks in use */
    uint32_t erases = chip.stats.erases, programs = chip.stats.programs;
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_erase(&n, 3)); /* never erased: the marker would be lost */
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 9 * 64, data));
    TEST_ASSERT_EQUAL_UINT32(erases, chip.stats.erases);
    TEST_ASSERT_EQUAL_UINT32(programs, chip.stats.programs);
    TEST_ASSERT_EQUAL_UINT32(2, n.st.refused);
    /* user data with 00h in byte 0 of a block's first page is no marker */
    program_page(4 * 64, 1);
    fill(data, W25N_PAGE, 1);
    data[0] = 0x00;
    TEST_ASSERT_EQUAL(0, w25n_program(&n, 5 * 64, data));
    power_cycle();
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_FALSE(w25n_is_bad(&n, 5));
    TEST_ASSERT_EQUAL_UINT32(2, n.st.factory_bad);
    no_driver_bugs();
}

/* mark_bad: persistent marker in the spare area of the first page, without erasing the block (nandfs may still read
 * its checkpoint pages). */
static void test_mark_bad_is_persistent(void)
{
    make(W25N_01GV, 16);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    for (uint32_t p = 128; p < 144; p++)
        program_page(p, p);
    uint32_t erases = chip.stats.erases;
    w25n_mark_bad(&n, 2);
    TEST_ASSERT_TRUE(w25n_is_bad(&n, 2));
    TEST_ASSERT_EQUAL_UINT32(1, n.st.marked_bad);
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.marker_programs);
    TEST_ASSERT_EQUAL_UINT32(erases, chip.stats.erases);
    check_page(143, 143); /* the checkpoint page of the block's first group is intact */
    power_cycle();
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_TRUE(w25n_is_bad(&n, 2));
    TEST_ASSERT_EQUAL_UINT32(1, n.st.factory_bad);
    check_page(143, 143);
    check_page(128, 128); /* page 0 too: the marker was programmed with ECC off (parity untouched) */
    TEST_ASSERT_EQUAL_UINT32(1, chip.stats.marker_programs_raw);
    TEST_ASSERT_TRUE(w25n_read_sr(&n, W25N_SR2) & W25N_SR2_ECC_E); /* ECC back on */
    /* also on an unprogrammed block */
    w25n_mark_bad(&n, 7);
    power_cycle();
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_TRUE(w25n_is_bad(&n, 7));
    w25n_mark_bad(&n, 99); /* out of range: ignored */
    no_driver_bugs();
}

static void test_is_free(void)
{
    make(W25N_02KV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_TRUE(w25n_is_free(&n, 64));
    program_page(64, 5);
    TEST_ASSERT_FALSE(w25n_is_free(&n, 64));
    memset(data, 0xFF, W25N_PAGE); /* programmed with all-FFh data: its ECC parity makes it non-free */
    TEST_ASSERT_EQUAL(0, w25n_program(&n, 65, data));
    TEST_ASSERT_FALSE(w25n_is_free(&n, 65));
    TEST_ASSERT_TRUE(w25n_is_free(&n, 66));
    sim_flash_set_ecc_error(&flash, 66);
    TEST_ASSERT_TRUE(w25n_is_free(&n, 67)); /* another page into the chip's buffer first */
    TEST_ASSERT_FALSE(w25n_is_free(&n, 66));
    TEST_ASSERT_FALSE(w25n_is_free(&n, 8 * 64)); /* out of range */
    no_driver_bugs();
}

/* ---- BBM look-up table (01GV) ---- */

static void test_bbm_lut_01gv(void)
{
    make(W25N_01GV, 32);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    uint16_t lba[W25N_LUT_LINKS], pba[W25N_LUT_LINKS];
    TEST_ASSERT_EQUAL(0, w25n_read_lut(&n, lba, pba, W25N_LUT_LINKS));
    TEST_ASSERT_EQUAL(0, w25n_bbm_swap(&n, 5, 12));
    TEST_ASSERT_EQUAL(1, w25n_read_lut(&n, lba, pba, W25N_LUT_LINKS));
    TEST_ASSERT_EQUAL_HEX16(W25N_LUT_ENABLE | 5u, lba[0]);
    TEST_ASSERT_EQUAL_HEX16(12, pba[0]);
    /* block 5 is now reached at block 12 */
    program_page(5 * 64, 77);
    TEST_ASSERT_EQUAL(0, sim_flash_read(&flash, 12 * 64, 0, rd, W25N_PAGE));
    fill(data, W25N_PAGE, 77);
    TEST_ASSERT_EQUAL_MEMORY(data, rd, W25N_PAGE);
    check_page(5 * 64, 77);
    /* 20 links at most */
    for (uint16_t i = 1; i < W25N_LUT_LINKS; i++)
        TEST_ASSERT_EQUAL(0, w25n_bbm_swap(&n, (uint16_t)(20 + i), (uint16_t)(1000 + i)));
    TEST_ASSERT_TRUE(w25n_read_sr(&n, W25N_SR3) & W25N_SR3_LUT_F);
    TEST_ASSERT_EQUAL(-1, w25n_bbm_swap(&n, 6, 13));
    TEST_ASSERT_EQUAL(20, w25n_read_lut(&n, lba, pba, W25N_LUT_LINKS));
    no_driver_bugs();
}

/* Links set up before (by the factory): their replacement blocks are taken out of use - the chip reaches them through
 * the bad block's address already. */
static void test_lut_links_reserve_their_replacement_blocks(void)
{
    make(W25N_01GV, 32);
    TEST_ASSERT_TRUE(sim_w25n_add_lut(&chip, 7, 30));
    sim_flash_set_factory_bad(&flash, 7);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_TRUE(w25n_is_bad(&n, 30));
    TEST_ASSERT_FALSE(w25n_is_bad(&n, 7)); /* the marker read goes to block 30 */
    TEST_ASSERT_EQUAL_UINT32(1, n.st.lut_reserved);
    TEST_ASSERT_EQUAL_UINT32(0, n.st.factory_bad);
    program_page(7 * 64, 3);
    check_page(7 * 64, 3);
    no_driver_bugs();
}

static void test_no_bbm_on_02kv(void)
{
    make(W25N_02KV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    uint16_t lba[4], pba[4];
    TEST_ASSERT_EQUAL(-1, w25n_bbm_swap(&n, 1, 2));
    TEST_ASSERT_EQUAL(-1, w25n_read_lut(&n, lba, pba, 4));
    TEST_ASSERT_EQUAL_UINT32(0, chip.stats.unknown); /* nothing sent */
}

/* ---- command bytes ---- */

static uint8_t last_hdr[8];
static size_t last_hdr_len;
static void record_xfer(void *ctx, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len, uint8_t *rx,
                        size_t rx_len)
{
    if (hdr[0] != W25N_CMD_READ_SR) {
        memcpy(last_hdr, hdr, hdr_len < sizeof last_hdr ? hdr_len : sizeof last_hdr);
        last_hdr_len = hdr_len;
    }
    sim_w25n_xfer(ctx, hdr, hdr_len, tx, tx_len, rx, rx_len);
}

static void expect_hdr(uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3)
{
    TEST_ASSERT_EQUAL_UINT(4, last_hdr_len);
    TEST_ASSERT_EQUAL_HEX8(b0, last_hdr[0]);
    TEST_ASSERT_EQUAL_HEX8(b1, last_hdr[1]);
    TEST_ASSERT_EQUAL_HEX8(b2, last_hdr[2]);
    TEST_ASSERT_EQUAL_HEX8(b3, last_hdr[3]);
}

/* 02KV: 17-bit page address (PA16 in the byte that is a dummy byte on the 01GV). */
static void test_page_address_bytes(void)
{
    make(W25N_02KV, 8);
    spi.xfer = record_xfer;
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start_blocks(0));
    w25n_read(&n, 131071, 0, rd, 1); /* behind the simulated array: reads FFh */
    expect_hdr(W25N_CMD_FAST_READ, 0x00, 0x00, 0x00);
    w25n_erase(&n, 2047);
    expect_hdr(W25N_CMD_BLOCK_ERASE, 0x01, 0xFF, 0xC0);
    w25n_program(&n, 131071, data);
    expect_hdr(W25N_CMD_PROGRAM_EXECUTE, 0x01, 0xFF, 0xFF);
    make(W25N_01GV, 8);
    spi.xfer = record_xfer;
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start_blocks(0));
    w25n_erase(&n, 1023);
    expect_hdr(W25N_CMD_BLOCK_ERASE, 0x00, 0xFF, 0xC0);
    w25n_read(&n, 70, 300, rd, 1);
    expect_hdr(W25N_CMD_FAST_READ, 0x01, 0x2C, 0x00); /* column 300, 1 dummy byte */
}

static uint32_t page_read_pa;
static void record_page_read(void *ctx, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len,
                             uint8_t *rx, size_t rx_len)
{
    if (hdr[0] == W25N_CMD_PAGE_DATA_READ && hdr_len == 4)
        page_read_pa = (uint32_t)hdr[1] << 16 | (uint32_t)hdr[2] << 8 | hdr[3];
    sim_w25n_xfer(ctx, hdr, hdr_len, tx, tx_len, rx, rx_len);
}

static void test_page_data_read_address(void)
{
    make(W25N_02KV, 8);
    spi.xfer = record_page_read;
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start_blocks(0));
    w25n_read(&n, 131071, 0, rd, 1);
    TEST_ASSERT_EQUAL_HEX32(0x1FFFF, page_read_pa);
    w25n_read(&n, 65600, 0, rd, 1);
    TEST_ASSERT_EQUAL_HEX32(65600, page_read_pa);
}

static void test_read_command_option(void)
{
    make(W25N_01GV, 8);
    spi.xfer = record_xfer;
    w25n_config_t cfg = {.max_blocks = 8, .read_cmd = W25N_CMD_READ};
    TEST_ASSERT_EQUAL(W25N_INIT_OK, w25n_init(&n, &spi, &cfg));
    program_page(9, 3);
    check_page(9, 3);
    TEST_ASSERT_EQUAL_HEX8(W25N_CMD_READ, last_hdr[0]);
    no_driver_bugs();
}

static void test_verify_option(void)
{
    make(W25N_01GV, 8);
    w25n_config_t cfg = {.max_blocks = 8, .verify = true};
    TEST_ASSERT_EQUAL(W25N_INIT_OK, w25n_init(&n, &spi, &cfg));
    program_page(9, 3);
    check_page(9, 3);
    TEST_ASSERT_TRUE(sim_w25n_set_flips(&chip, 10, 2)); /* reads back uncorrectable */
    fill(data, W25N_PAGE, 4);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 10, data));
    TEST_ASSERT_EQUAL_UINT32(1, n.st.verify_errors);
    no_driver_bugs();
}

/* ---- flash_dev_t ---- */

static void test_flash_dev_contract(void)
{
    make(W25N_01GV, 16);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    flash_dev_t dev;
    memset(&dev, 0, sizeof dev);
    w25n_flash_dev(&n, &dev);
    TEST_ASSERT_EQUAL_UINT32(2048, dev.page_size);
    TEST_ASSERT_EQUAL_UINT32(64, dev.pages_per_block);
    TEST_ASSERT_EQUAL_UINT32(16, dev.num_blocks);
    TEST_ASSERT_EQUAL_PTR(&n, dev.ctx);
    fill(data, W25N_PAGE, 9);
    TEST_ASSERT_EQUAL(0, dev.prog(dev.ctx, 3, data));
    TEST_ASSERT_EQUAL(0, dev.read(dev.ctx, 3, 0, rd, W25N_PAGE));
    TEST_ASSERT_EQUAL_MEMORY(data, rd, W25N_PAGE);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, dev.read(dev.ctx, 3, 2000, rd, 49)); /* flash_dev: main area only */
    TEST_ASSERT_FALSE(dev.is_free(dev.ctx, 3));
    TEST_ASSERT_TRUE(dev.is_free(dev.ctx, 4));
    TEST_ASSERT_EQUAL(0, dev.erase(dev.ctx, 0));
    TEST_ASSERT_TRUE(dev.is_free(dev.ctx, 3));
    TEST_ASSERT_FALSE(dev.is_bad(dev.ctx, 5));
    dev.mark_bad(dev.ctx, 5);
    TEST_ASSERT_TRUE(dev.is_bad(dev.ctx, 5));
    no_driver_bugs();
}

/* No power (a power cut): every operation fails quickly. */
static void test_power_cut_fails_fast(void)
{
    make(W25N_01GV, 8);
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    sim_flash_set_power_cut(&flash, 1);
    uint32_t t = chip.stats.transactions;
    fill(data, W25N_PAGE, 2);
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_program(&n, 1, data));
    TEST_ASSERT_FALSE(sim_flash_powered(&flash));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_read(&n, 1, 0, rd, 16));
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR, w25n_erase(&n, 1));
    TEST_ASSERT_FALSE(w25n_is_free(&n, 2));
    TEST_ASSERT_TRUE(chip.stats.transactions - t < 2000u);
    power_cycle();
    TEST_ASSERT_EQUAL(W25N_INIT_OK, start());
    TEST_ASSERT_EQUAL(FLASH_DEV_ERR_ECC, w25n_read(&n, 1, 0, rd, 16)); /* the cut program left an ECC page */
}

void run_w25n_tests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(test_sim_chip_rules);
    RUN_TEST(test_init_identifies_01gv);
    RUN_TEST(test_init_identifies_02kv);
    RUN_TEST(test_init_uses_the_whole_chip_by_default);
    RUN_TEST(test_init_fails_without_a_chip);
    RUN_TEST(test_init_fails_when_the_protection_stays);
    RUN_TEST(test_init_sets_buffer_read_mode);
    RUN_TEST(test_init_waits_for_tpuw);
    RUN_TEST(test_init_waits_before_reset);
    RUN_TEST(test_program_and_read);
    RUN_TEST(test_ecc_status_decoding);
    RUN_TEST(test_uncorrectable_read_is_an_ecc_error);
    RUN_TEST(test_corrected_reads);
    RUN_TEST(test_erase_and_failures);
    RUN_TEST(test_write_enable_is_checked);
    RUN_TEST(test_busy_polling_and_timeout);
    RUN_TEST(test_factory_bad_blocks_are_scanned);
    RUN_TEST(test_mark_bad_is_persistent);
    RUN_TEST(test_is_free);
    RUN_TEST(test_bbm_lut_01gv);
    RUN_TEST(test_lut_links_reserve_their_replacement_blocks);
    RUN_TEST(test_no_bbm_on_02kv);
    RUN_TEST(test_page_address_bytes);
    RUN_TEST(test_page_data_read_address);
    RUN_TEST(test_read_command_option);
    RUN_TEST(test_verify_option);
    RUN_TEST(test_flash_dev_contract);
    RUN_TEST(test_power_cut_fails_fast);
    free(mem);
    mem = NULL;
}
