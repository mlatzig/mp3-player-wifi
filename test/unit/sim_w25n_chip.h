/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* sim_w25n_chip.h - a W25N01GV / W25N02KV SPI-NAND simulated at command level, the host transport of
 * w25n.h. The memory array is a sim_flash_t of kind SIM_FLASH_NAND1G/NAND2G (main 2048 bytes per page, with its
 * fault injection: factory bad and worn blocks, ECC errors, power cuts, program-order rules); the chip adds what the
 * commands see: status registers 1-3 with their power-up defaults, the data buffer (2048 + 64/128 bytes), Write
 * Enable latch, BUSY with datasheet timings on a virtual microsecond clock, ECC status bits, block protection, the
 * bad block markers and (01GV) the BBM look-up table.
 *
 * Model and simplifications:
 *   - Commands while BUSY (except status read 0Fh/05h and JEDEC ID) are ignored and counted (busy_ignored). Device
 *     Reset FFh while BUSY is accepted and counted (reset_while_busy); the abort of the operation is not modelled.
 *   - tPUW: for puw_us after sim_w25n_power_on (default SIM_W25N_PUW_US; the datasheets give no value) Write Enable,
 *     Write Status Register, Program Execute and Block Erase are ignored (puw_ignored).
 *   - Write Enable is needed by Load Program Data, Program Execute, Block Erase and BBM; Program Execute, Block
 *     Erase, Page Data Read and BBM clear WEL. Without WEL the command is ignored (wel_ignored).
 *   - Protection: any of BP3..BP0 set protects the whole array (the driver clears them all): Program Execute and
 *     Block Erase then set P-FAIL/E-FAIL and change nothing.
 *   - Spare area: only the bad block marker is stored (the sim_flash block flags: factory bad or marked bad = 00h at
 *     columns 800h/801h of the block's first page). ECC parity bytes read 00h on a
 *     programmed page (sim_flash: programmed since the last erase), FFh otherwise; other spare bytes read FFh. A
 *     Program Execute with an all-FFh main area and a non-FFh marker byte on a block's first page is a marker
 *     program: the block is marked bad (sim_flash_mark_bad) and, if that page was programmed and ECC-E is set, it gets
 *     an ECC error (the chip reprograms the parity of all sectors). With ECC-E = 0 only the marker bytes change
 *     (marker_programs_raw). Other spare data is not stored; marker programs are not hit by sim_flash power cuts.
 *   - ECC status of a Page Data Read (ECC-E = 1): sim_flash ECC error = uncorrectable (10b); corrected bit flips per
 *     page (sim_w25n_set_flips): 01GV 1 bit = 01b, more = 10b; 02KV up to 4 bits = 01b, 5-8 = 11b (above the
 *     default threshold BFD = 4), more = 10b.
 *   - Read 03h/0Bh in buffer mode (BUF = 1): column + 1 dummy byte, data up to the end of the buffer, then FFh. In
 *     continuous/sequential mode (BUF = 0) the column is ignored and the output runs from column 0 through the next
 *     pages' main areas (03h: 3 dummy bytes, 0Bh: 4).
 *   - No power (sim_flash unpowered, e.g. after a power cut): every read gives FFh (pull-up: BUSY stuck), commands do
 *     nothing, each transaction takes 100 us. sim_w25n_power_on restores the power-up state (after
 *     sim_flash_power_on).
 *   - The BBM LUT (01GV, 20 links) redirects Page Data Read, Program Execute and Block Erase of a linked logical
 *     block to its physical block. It lives in this struct only (not in the sim_flash buffer/file).
 * Timing: each transaction takes 1 us + 0.25 us per byte; tRD 60 us (25 us without ECC), tPP 250 us, tBE 2 ms,
 * reset 5 us, BBM 250 us.
 */
#ifndef MP3PW_SIM_W25N_CHIP_H
#define MP3PW_SIM_W25N_CHIP_H

#include <stdbool.h>
#include <stdint.h>

#include "sim_flash.h"
#include "mp3pw/w25n.h"

#define SIM_W25N_FLIP_SLOTS 8u
#define SIM_W25N_LUT_MAX 20u
#define SIM_W25N_PUW_US 1000u /* default tPUW of the simulation */

typedef struct {
    uint32_t transactions;
    uint32_t page_reads, programs, erases, loads;
    uint32_t busy_ignored;  /* commands sent while BUSY (a driver bug) */
    uint32_t reset_while_busy; /* FFh while BUSY (aborts a program/erase - the driver waits first) */
    uint32_t puw_ignored;   /* write instructions within tPUW after power-up */
    uint32_t marker_programs_raw; /* marker programs with ECC-E = 0 */
    uint32_t wel_ignored;   /* write commands without WEL */
    uint32_t protected_rejects;
    uint32_t marker_programs;
    uint32_t unknown;       /* unknown commands */
    uint32_t status_reads;
} sim_w25n_stats_t;

typedef struct {
    sim_flash_t *flash;
    w25n_model_t model;
    uint32_t spare;          /* spare bytes per page */
    uint8_t sr1, sr2, sr3;   /* SR3 without BUSY (computed from busy_until) */
    uint8_t buf[W25N_PAGE + W25N_SPARE_MAX];
    uint32_t buf_page;       /* physical page loaded (W25N_NO_PAGE: none) */
    uint32_t last_ecc_fail;  /* A9h */
    uint64_t now_us, busy_until;
    /* options (tests) */
    bool power_up_buf0;      /* power-up BUF = 0 (01GV "T" part: continuous read mode) */
    bool sr1_locked;         /* SR1 not writable (OTP-locked) */
    bool ignore_write_enable;/* 06h has no effect */
    bool stuck_busy;         /* BUSY never clears */
    uint32_t puw_us;         /* tPUW (default SIM_W25N_PUW_US) */
    uint64_t power_on_us;
    uint8_t id[3];           /* JEDEC ID answered */
    /* corrected bit flips per page */
    uint32_t flip_page[SIM_W25N_FLIP_SLOTS];
    uint8_t flip_bits[SIM_W25N_FLIP_SLOTS];
    /* BBM look-up table */
    uint16_t lut_lba[SIM_W25N_LUT_MAX], lut_pba[SIM_W25N_LUT_MAX];
    uint32_t lut_n;
    sim_w25n_stats_t stats;
} sim_w25n_chip_t;

/* Sets up the chip on flash (kind NAND1G for 01GV, NAND2G for 02KV - any block count) and powers it up. */
bool sim_w25n_init(sim_w25n_chip_t *c, sim_flash_t *flash, w25n_model_t model);
/* Power-up state: SR1 = 7Ch (protected), SR2 = ECC-E + BUF (02KV also H-DIS), SR3 = 0, page 0 in the buffer. */
void sim_w25n_power_on(sim_w25n_chip_t *c);
/* w25n transport over the chip (ctx = c). */
void sim_w25n_spi(sim_w25n_chip_t *c, w25n_spi_t *spi);
void sim_w25n_xfer(sim_w25n_chip_t *c, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len,
                   uint8_t *rx, size_t rx_len);
/* Corrected bit flips on a physical page (bits = 0 removes them); false if all slots are used. */
bool sim_w25n_set_flips(sim_w25n_chip_t *c, uint32_t page, uint8_t bits);
/* A link the "factory" set up (01GV); false if the table is full. */
bool sim_w25n_add_lut(sim_w25n_chip_t *c, uint16_t lba, uint16_t pba);

#endif
