/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* flash_dev.h - raw flash device interface for nandfs (mp3-player-wifi). An SPI-NAND view: 2 KB pages in 128 KB blocks; a page can be programmed only once per erase
 * (NAND only - no NOR flash here). The nandfs file system sits on top. Backends: sim_flash (host/tests) and the SPI-NAND driver w25n (src/core) over the board's SPI transport
 * or the simulated chip (test/unit/sim_w25n_chip.c). Host-testable C11, no globals.
 */
#ifndef MP3PW_FLASH_DEV_H
#define MP3PW_FLASH_DEV_H

#include <stdbool.h>
#include <stdint.h>

/* Return values of read. */
#define FLASH_DEV_ERR (-1)     /* failure (device not responding, bad argument) */
#define FLASH_DEV_ERR_ECC (-2) /* uncorrectable ECC error: the page content is unusable */

typedef struct {
    uint32_t page_size;       /* 2048; a power of two */
    uint32_t pages_per_block; /* 64 (128 KB blocks); a power of two */
    uint32_t num_blocks;
    /* len bytes from offset off of a page. 0 ok, FLASH_DEV_ERR_ECC (-2) uncorrectable ECC error, FLASH_DEV_ERR (-1)
     * other failure. */
    int (*read)(void *ctx, uint32_t page, uint32_t off, uint8_t *buf, uint32_t len);
    /* Program a whole page (page_size bytes), once per erase (a second program would break the page's ECC). 0 ok,
     * <0 failure (the block should be considered bad). */
    int (*prog)(void *ctx, uint32_t page, const uint8_t *buf);
    /* Erase a block (all bytes FFh). 0 ok, <0 failure (the block should be considered bad). */
    int (*erase)(void *ctx, uint32_t block);
    bool (*is_bad)(void *ctx, uint32_t block);
    void (*mark_bad)(void *ctx, uint32_t block);
    bool (*is_free)(void *ctx, uint32_t page); /* page erased (all FFh) */
    void *ctx;
} flash_dev_t;

#endif
