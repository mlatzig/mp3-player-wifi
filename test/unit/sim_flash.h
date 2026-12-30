/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* sim_flash.h - simulated SPI-NAND flash behind flash_dev_t (adapted,
 * without its NOR kind), with fault injection: factory bad blocks, blocks wearing out
 * after N erases, uncorrectable ECC errors on read and a power cut at the K-th program/erase.
 *
 * Behaviour:
 *   - NAND (W25N01GV/W25N02KV, 2 KB pages, 128 KB blocks): a page can be programmed once per erase and the pages of
 *     a block only in ascending order; a violation fails the program and is counted (stats.violations). is_free =
 *     not programmed since the last erase and all bytes FFh.
 *   - Factory bad block: is_bad, every program/erase of it fails. Worn-out block (wear limit reached): the erase after
 *     the N-th fails, and every program of the block fails from then on; is_bad only after mark_bad (as on a chip).
 *   - ECC error on a page: its reads fail with FLASH_DEV_ERR_ECC until the block is erased. Any other failing read
 *     (no power, out of range) returns FLASH_DEV_ERR.
 *   - Power cut: the K-th program/erase after sim_flash_set_power_cut(K) is interrupted - it fails and leaves a
 *     partial result: program = the first L bytes programmed, byte L partially (random bits), the rest unchanged,
 *     plus a permanent ECC error on the page unless nothing (L = 0) or everything changed;
 *     erase = each page of the block either erased, unchanged or partially erased (random bits set to 1,
 *     with an ECC error). From then on every operation fails (reads too, is_free/is_bad report false, mark_bad is
 *     ignored) until sim_flash_power_on.
 *
 * Storage: everything (page data, erase counters, wear limits, block/page flags) lives in one caller buffer of
 * sim_flash_mem_size() bytes (4-byte aligned), the page data at its start. sim_flash_save/sim_flash_load copy that
 * buffer to/from a host file (the NAND file of the host build's NAND file). Host-testable C11, no globals.
 */
#ifndef MP3PW_SIM_FLASH_H
#define MP3PW_SIM_FLASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mp3pw/flash_dev.h"

typedef enum { SIM_FLASH_NAND1G, SIM_FLASH_NAND2G } sim_flash_kind_t;

#define SIM_FLASH_ALL_BLOCKS 0xFFFFFFFFu

typedef struct {
    uint32_t reads;      /* read calls (successful or not) */
    uint32_t progs;      /* program calls */
    uint32_t erases;     /* erase calls */
    uint32_t read_errors;/* reads failed by an ECC error */
    uint32_t prog_fails; /* programs failed by a bad/worn block or a violation */
    uint32_t erase_fails;/* erases failed by a bad/worn block */
    uint32_t violations; /* program of a programmed page or out of order */
    uint32_t power_cuts; /* interrupted operations */
} sim_flash_stats_t;

typedef struct {
    sim_flash_kind_t kind;
    uint32_t page_size;
    uint32_t pages_per_block;
    uint32_t num_blocks;
    uint8_t *data;          /* num_blocks * pages_per_block * page_size bytes */
    uint32_t *erase_count;  /* per block: successful erases */
    uint32_t *wear_limit;   /* per block: erases until worn out, 0 = never */
    uint8_t *block_flags;   /* per block: SIM_FLASH_BLK_* (sim_flash.c) */
    uint8_t *page_flags;    /* per page: SIM_FLASH_PG_* (sim_flash.c) */
    void *mem;
    size_t mem_size;
    uint32_t rng;           /* xorshift32 state for the partial results */
    uint32_t cut_countdown; /* program/erase operations until the cut (the K-th is interrupted), 0 = none armed */
    uint32_t cut_erase_countdown; /* the same counting erases only */
    bool powered;
    sim_flash_stats_t stats;
} sim_flash_t;

/* Page size, pages per block and block count of the real chip; false for an unknown kind. */
bool sim_flash_geometry(sim_flash_kind_t kind, uint32_t *page_size, uint32_t *pages_per_block,
                        uint32_t *num_blocks);
/* Bytes of caller memory for a chip of this kind with num_blocks blocks (0 = the real chip's count); 0 if unknown. */
size_t sim_flash_mem_size(sim_flash_kind_t kind, uint32_t num_blocks);
/* Sets up s on mem (mem_size >= sim_flash_mem_size(kind, num_blocks), 4-byte aligned). format = true: all blocks
 * erased (FFh), counters and fault injections cleared; false: the buffer's content is kept (e.g. loaded from a file
 * before). Powered on, no power cut armed, rng seeded with 1. false on a bad argument. */
bool sim_flash_init(sim_flash_t *s, sim_flash_kind_t kind, uint32_t num_blocks, void *mem, size_t mem_size,
                    bool format);
/* Fills dev with s's geometry and callbacks (dev->ctx = s). */
void sim_flash_dev(sim_flash_t *s, flash_dev_t *dev);

/* flash_dev_t operations (also callable directly). */
int sim_flash_read(sim_flash_t *s, uint32_t page, uint32_t off, uint8_t *buf, uint32_t len);
int sim_flash_prog(sim_flash_t *s, uint32_t page, const uint8_t *buf);
int sim_flash_erase(sim_flash_t *s, uint32_t block);
bool sim_flash_is_bad(sim_flash_t *s, uint32_t block);
void sim_flash_mark_bad(sim_flash_t *s, uint32_t block);
bool sim_flash_is_free(sim_flash_t *s, uint32_t page);

/* Fault injection. */
void sim_flash_seed(sim_flash_t *s, uint32_t seed);                      /* partial-result generator (0 -> 1) */
void sim_flash_set_factory_bad(sim_flash_t *s, uint32_t block);
void sim_flash_set_wear_limit(sim_flash_t *s, uint32_t block, uint32_t erases); /* or SIM_FLASH_ALL_BLOCKS */
void sim_flash_set_ecc_error(sim_flash_t *s, uint32_t page);
void sim_flash_set_power_cut(sim_flash_t *s, uint32_t k);                /* k = 0 disarms */
void sim_flash_set_power_cut_erase(sim_flash_t *s, uint32_t k);          /* the k-th erase (programs not counted) */
bool sim_flash_powered(const sim_flash_t *s);
void sim_flash_power_on(sim_flash_t *s);                                 /* power back, cut disarmed */
/* Blocks that are factory bad, marked bad or worn out. */
uint32_t sim_flash_bad_blocks(const sim_flash_t *s);

/* The whole state buffer to/from a host file (size must match exactly on load). 0 ok, -1 error. */
int sim_flash_save(const sim_flash_t *s, const char *path);
int sim_flash_load(sim_flash_t *s, const char *path);

#endif
