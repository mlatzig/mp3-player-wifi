/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* w25n.h - command logic of the Winbond SPI-NAND W25N01GV (1 Gbit) and W25N02KV (2 Gbit) for nandfs (mp3-player-wifi). The chip is reached through a transport
 * callback (w25n_spi_t): on the board a SPI transport, test/unit/sim_w25n_chip.c (a
 * simulated chip at command level) on the host. Host-testable C11, no globals.
 *
 * Datasheets: W25N01GV Rev R (2023-07-03), W25N02KVxxIR/U Rev N (2025-04-24). Both chips: 2048-byte pages + spare
 * (01GV 64 bytes, 02KV 128 bytes), 64 pages per 128 KB block, 1024 (01GV) / 2048 (02KV) blocks, internal ECC on
 * by default (01GV 1 bit, 02KV 8 bits per 512-byte sector), all commands single SPI (mode 0) here.
 *
 *   init     BUSY awaited (a reset aborts a running program/erase), Device Reset FFh, JEDEC ID 9Fh + 1 dummy byte (EFh AAh 21h = 01GV, EFh AAh 22h = 02KV), then the
 *            write protection is cleared (status register 1 = 00h: BP3..0/TB are 1 after power-up = whole array
 *            protected) and ECC-E and BUF (buffer read mode) are set in status register 2 - both read back and
 *            repeated for up to W25N_TIMEOUT_PUW_US (within tPUW after power-up the writes are ignored). Then
 *            the bad block table in RAM is built: a block is bad if the first byte of the spare area of its first
 *            page (column 800h, the factory bad block marker; also used by mark_bad) is not FFh. The main-array
 *            byte 0 is not checked (it holds user data once the block is in use). 01GV: the active links of the
 *            chip's BBM look-up table are read (A5h) - their replacement blocks (PBA) are reserved as bad, since
 *            the chip already reaches them through the logical (bad) block address.
 *   read     Page Data Read 13h (PA, then BUSY polled, tRD 60 us max with ECC), then Fast Read 0Bh (or Read 03h)
 *            with the column address from the data buffer (buffer read mode: column + 1 dummy byte). The page in
 *            the buffer and its ECC result are remembered: further reads of the same page skip the 13h. ECC status
 *            (status register 3, ECC-1/ECC-0):
 *              01GV: 00 ok, 01 1 bit corrected, 10 uncorrectable, 11 uncorrectable (continuous read only);
 *              02KV: 00 ok, 01 corrected, 10 uncorrectable, 11 corrected but above the bit-flip threshold
 *                    (refresh advised).
 *            Uncorrectable: one more Page Data Read, then FLASH_DEV_ERR_ECC (-2).
 *   prog     Write Enable 06h (WEL read back - a write-disabled chip ignores the program silently), Load Program
 *            Data 02h (column 0, 2048 bytes; the spare area is reset to FFh), Program Execute 10h, BUSY polled
 *            (tPP 700 us max), P-FAIL checked. Optional: read back and compare (w25n_config_t.verify).
 *   erase    Write Enable, 128 KB Block Erase D8h, BUSY polled (tBE 10 ms max), E-FAIL checked.
 *   is_free  the whole page including the spare area reads FFh (a programmed page has ECC parity bytes in its
 *            spare area, also with all-FFh data) and has no uncorrectable ECC error.
 *   mark_bad RAM table, plus the marker 00h 00h at columns 800h/801h of the block's first page (Load Program Data at
 *            column 800h + Program Execute, best effort) with ECC-E = 0 for that program (raw: only the two marker
 *            bytes in the unprotected UD2 area change, page 0's ECC parity stays), ECC-E restored and read back
 *            (if that fails the device is given up). No erase first: nandfs may still read the checkpoint pages of a
 *            block it just marked (the garbage collector at the journal tail). The marker program is an extra partial
 *            program (NoP 4) of page 0 after later pages - against the ascending-order rule, accepted for a retired
 *            block (to be confirmed on the real chip).
 *   NAND rules kept: every page is programmed once per erase and in ascending order (nandfs does so); blocks in the
 *            bad table are never programmed or erased (factory markers must not be erased).
 * BUSY polling calls w25n_spi_t.poll between status reads (the hardware transport's hook, e.g. to keep
 * USB served); a timeout (chip missing, MISO stuck high = BUSY forever, power gone) fails the operation with -1. The
 * driver never sends a command while the chip is busy.
 */
#ifndef MP3PW_W25N_H
#define MP3PW_W25N_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mp3pw/flash_dev.h"

/* Commands */
#define W25N_CMD_RESET 0xFFu
#define W25N_CMD_JEDEC_ID 0x9Fu
#define W25N_CMD_READ_SR 0x0Fu        /* also 05h */
#define W25N_CMD_WRITE_SR 0x1Fu       /* also 01h */
#define W25N_CMD_WRITE_ENABLE 0x06u
#define W25N_CMD_WRITE_DISABLE 0x04u
#define W25N_CMD_BBM_SWAP 0xA1u       /* 01GV only: LBA, PBA (16 bits each) */
#define W25N_CMD_READ_LUT 0xA5u       /* 01GV only: 1 dummy byte, then 20 x (LBA, PBA) */
#define W25N_CMD_LAST_ECC_FAIL 0xA9u  /* 01GV only */
#define W25N_CMD_BLOCK_ERASE 0xD8u    /* 1 dummy (01GV) / PA23-16 (02KV), PA15-8, PA7-0 */
#define W25N_CMD_LOAD 0x02u           /* CA15-8, CA7-0, data; the rest of the buffer is reset to FFh */
#define W25N_CMD_RANDOM_LOAD 0x84u    /* the same, the rest of the buffer kept */
#define W25N_CMD_PROGRAM_EXECUTE 0x10u
#define W25N_CMD_PAGE_DATA_READ 0x13u
#define W25N_CMD_READ 0x03u           /* buffer read mode: CA15-8, CA7-0, 1 dummy byte */
#define W25N_CMD_FAST_READ 0x0Bu      /* buffer read mode: the same header */

/* Status register addresses */
#define W25N_SR1 0xA0u /* protection */
#define W25N_SR2 0xB0u /* configuration */
#define W25N_SR3 0xC0u /* status */
/* SR1 */
#define W25N_SR1_SRP0 0x80u
#define W25N_SR1_BP_TB 0x7Cu  /* BP3..BP0, TB: all 1 after power-up */
#define W25N_SR1_WPE 0x02u
#define W25N_SR1_SRP1 0x01u
/* SR2 */
#define W25N_SR2_OTP_L 0x80u
#define W25N_SR2_OTP_E 0x40u
#define W25N_SR2_SR1_L 0x20u
#define W25N_SR2_ECC_E 0x10u
#define W25N_SR2_BUF 0x08u
/* SR3 */
#define W25N_SR3_LUT_F 0x40u  /* 01GV only */
#define W25N_SR3_ECC1 0x20u
#define W25N_SR3_ECC0 0x10u
#define W25N_SR3_P_FAIL 0x08u
#define W25N_SR3_E_FAIL 0x04u
#define W25N_SR3_WEL 0x02u
#define W25N_SR3_BUSY 0x01u

/* Geometry */
#define W25N_PAGE 2048u
#define W25N_PAGES_PER_BLOCK 64u
#define W25N_SPARE_01GV 64u
#define W25N_SPARE_02KV 128u
#define W25N_SPARE_MAX W25N_SPARE_02KV
#define W25N_BLOCKS_01GV 1024u
#define W25N_BLOCKS_02KV 2048u
#define W25N_BLOCKS_MAX W25N_BLOCKS_02KV
#define W25N_MARKER_COL 0x800u        /* bad block marker: first spare byte(s) of a block's first page */
#define W25N_LUT_LINKS 20u            /* 01GV BBM look-up table */
#define W25N_LUT_ENABLE 0x8000u       /* LBA[15]: link enabled */
#define W25N_LUT_INVALID 0x4000u      /* LBA[14]: link no longer valid */
#define W25N_NO_PAGE 0xFFFFFFFFu

/* Timeouts for the BUSY polling (datasheet maximum with headroom). */
#define W25N_TIMEOUT_RESET_US 5000u   /* tRST max 500 us */
#define W25N_TIMEOUT_READ_US 1000u    /* tRD2 max 60 us */
#define W25N_TIMEOUT_PROGRAM_US 5000u /* tPP max 700 us (also BBM) */
#define W25N_TIMEOUT_ERASE_US 50000u  /* tBE max 10 ms */
#define W25N_TIMEOUT_PUW_US 20000u    /* tPUW after power-up: no value in the datasheets (Winbond NOR: 1-10 ms) */

typedef enum { W25N_NONE = 0, W25N_01GV, W25N_02KV } w25n_model_t;

typedef enum {
    W25N_ECC_OK = 0,
    W25N_ECC_CORRECTED, /* bit flips corrected */
    W25N_ECC_REFRESH,   /* 02KV: corrected, but more flips than the threshold - the data should be moved */
    W25N_ECC_FAILED     /* uncorrectable */
} w25n_ecc_t;

typedef enum {
    W25N_INIT_OK = 0,
    W25N_INIT_NO_CHIP,   /* unknown JEDEC ID */
    W25N_INIT_TIMEOUT,   /* BUSY did not clear after the reset */
    W25N_INIT_PROTECTED, /* the write protection (SR1) could not be cleared (e.g. OTP-locked) */
    W25N_INIT_CONFIG     /* ECC-E/BUF could not be set */
} w25n_init_t;

/* Transport. xfer: one transaction - CS low, hdr_len header bytes, then tx_len bytes from tx, then rx_len bytes
 * into rx (00h sent), CS high (tx and rx not both used). now_us: a free-running microsecond counter (wraps).
 * poll: called between two status reads while the chip is busy (may be NULL). */
typedef struct {
    void (*xfer)(void *ctx, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len, uint8_t *rx,
                 size_t rx_len);
    uint32_t (*now_us)(void *ctx);
    void (*poll)(void *ctx);
    void *ctx;
} w25n_spi_t;

typedef struct {
    uint32_t max_blocks; /* use only the first max_blocks blocks (0 = the whole chip) */
    bool verify;         /* read every programmed page back and compare */
    uint8_t read_cmd;    /* W25N_CMD_FAST_READ (0 = default) or W25N_CMD_READ */
} w25n_config_t;

typedef struct {
    uint32_t page_reads;    /* Page Data Read commands */
    uint32_t buffer_hits;   /* reads served from the page already in the data buffer */
    uint32_t reads, read_bytes;
    uint32_t ecc_corrected, ecc_refresh, ecc_failed, ecc_retries;
    uint32_t programs, prog_fails, verify_errors;
    uint32_t erases, erase_fails;
    uint32_t wel_fails;     /* write enable did not set WEL */
    uint32_t timeouts;
    uint32_t refused;       /* program/erase of a block in the bad table */
    uint32_t factory_bad;   /* blocks with a bad block marker at init */
    uint32_t lut_reserved;  /* replacement blocks of LUT links reserved at init */
    uint32_t marked_bad, marker_fails;
    uint32_t puw_retries;   /* status register writes repeated at init (tPUW after power-up) */
} w25n_stats_t;

typedef struct {
    w25n_spi_t spi;
    w25n_model_t model;
    uint8_t id[3];
    uint8_t sr_found[3];    /* status registers 1-3 after the reset at init */
    w25n_init_t init_result;
    bool ready;             /* BUSY was clear at the end of the last operation (false after a timeout) */
    uint32_t num_blocks;    /* blocks in use (max_blocks) */
    uint32_t chip_blocks;   /* blocks of the chip */
    uint32_t spare_size;
    bool verify;
    uint8_t read_cmd;
    uint32_t buf_page;      /* page in the chip's data buffer (W25N_NO_PAGE: unknown) */
    w25n_ecc_t buf_ecc;     /* its ECC result */
    uint32_t bad[W25N_BLOCKS_MAX / 32u];
    w25n_stats_t st;
} w25n_t;

/* Resets and identifies the chip, clears the write protection, sets ECC-E/BUF, builds the bad block table. cfg may
 * be NULL (defaults). Returns the result (also in n->init_result); on failure every later operation fails. */
w25n_init_t w25n_init(w25n_t *n, const w25n_spi_t *spi, const w25n_config_t *cfg);
/* Fills dev (2048-byte pages, 64 pages per block, num_blocks) with n as ctx. */
void w25n_flash_dev(w25n_t *n, flash_dev_t *dev);

/* ECC result of status register 3 for the model (pure). */
w25n_ecc_t w25n_ecc_decode(w25n_model_t model, uint8_t sr3);
uint8_t w25n_read_sr(w25n_t *n, uint8_t addr);

/* flash_dev_t operations (also callable directly). read: col + len up to 2048 + spare (spare bytes too); 0 ok,
 * FLASH_DEV_ERR_ECC (-2) uncorrectable (the data is copied anyway), FLASH_DEV_ERR (-1) failure. */
int w25n_read(w25n_t *n, uint32_t page, uint32_t col, uint8_t *buf, uint32_t len);
int w25n_program(w25n_t *n, uint32_t page, const uint8_t *data);
int w25n_erase(w25n_t *n, uint32_t block);
bool w25n_is_bad(const w25n_t *n, uint32_t block);
void w25n_mark_bad(w25n_t *n, uint32_t block);
bool w25n_is_free(w25n_t *n, uint32_t page);

/* 01GV BBM look-up table. swap: links the bad block lba to the good block pba (non-volatile, at most 20 links, the
 * chip then reaches pba through lba); 0 ok, -1 failure (02KV: not supported, LUT full, timeout). read_lut: up to max
 * links (LBA with its status bits W25N_LUT_*, PBA) in table order; returns the number of used links (LBA status
 * bits not 00), or -1 (02KV / no chip). Not used by nandfs. */
int w25n_bbm_swap(w25n_t *n, uint16_t lba, uint16_t pba);
int w25n_read_lut(w25n_t *n, uint16_t *lba, uint16_t *pba, uint32_t max);

#endif
