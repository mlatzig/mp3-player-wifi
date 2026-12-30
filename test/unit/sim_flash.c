/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* sim_flash.c - simulated SPI-NAND flash with fault injection (see sim_flash.h). */
#include "sim_flash.h"

#include <stdio.h>
#include <string.h>

#define SIM_FLASH_BLK_FACTORY_BAD 0x01u
#define SIM_FLASH_BLK_MARKED_BAD 0x02u
#define SIM_FLASH_BLK_WORN 0x04u

#define SIM_FLASH_PG_PROGRAMMED 0x01u /* programmed since the last erase */
#define SIM_FLASH_PG_ECC 0x02u        /* reads fail (uncorrectable) until the block is erased */

bool sim_flash_geometry(sim_flash_kind_t kind, uint32_t *page_size, uint32_t *pages_per_block,
                        uint32_t *num_blocks)
{
    switch (kind) {
    case SIM_FLASH_NAND1G: /* W25N01GV: 1024 blocks of 64 x 2 KB */
        *page_size = 2048u;
        *pages_per_block = 64u;
        *num_blocks = 1024u;
        return true;
    case SIM_FLASH_NAND2G: /* W25N02KV: 2048 blocks of 64 x 2 KB */
        *page_size = 2048u;
        *pages_per_block = 64u;
        *num_blocks = 2048u;
        return true;
    }
    return false;
}

/* Byte offsets of the parts of the state buffer: data, erase_count, wear_limit, block_flags, page_flags. */
typedef struct {
    size_t erase_count, wear_limit, block_flags, page_flags, total;
} sim_layout_t;

static bool layout(sim_flash_kind_t kind, uint32_t *num_blocks, uint32_t *page_size, uint32_t *ppb, sim_layout_t *l)
{
    uint32_t chip_blocks;
    if (!sim_flash_geometry(kind, page_size, ppb, &chip_blocks))
        return false;
    if (*num_blocks == 0)
        *num_blocks = chip_blocks;
    size_t pages = (size_t)*num_blocks * *ppb;
    l->erase_count = pages * *page_size; /* a multiple of 4: the counters stay aligned */
    l->wear_limit = l->erase_count + (size_t)*num_blocks * sizeof(uint32_t);
    l->block_flags = l->wear_limit + (size_t)*num_blocks * sizeof(uint32_t);
    l->page_flags = l->block_flags + *num_blocks;
    l->total = l->page_flags + pages;
    return true;
}

size_t sim_flash_mem_size(sim_flash_kind_t kind, uint32_t num_blocks)
{
    uint32_t ps, ppb;
    sim_layout_t l;
    return layout(kind, &num_blocks, &ps, &ppb, &l) ? l.total : 0;
}

bool sim_flash_init(sim_flash_t *s, sim_flash_kind_t kind, uint32_t num_blocks, void *mem, size_t mem_size,
                    bool format)
{
    sim_layout_t l;
    uint32_t ps, ppb;
    if (!s || !mem || ((uintptr_t)mem & 3u) || !layout(kind, &num_blocks, &ps, &ppb, &l) || mem_size < l.total)
        return false;
    uint8_t *m = mem;
    memset(s, 0, sizeof *s);
    s->kind = kind;
    s->page_size = ps;
    s->pages_per_block = ppb;
    s->num_blocks = num_blocks;
    s->data = m;
    s->erase_count = (uint32_t *)(void *)(m + l.erase_count);
    s->wear_limit = (uint32_t *)(void *)(m + l.wear_limit);
    s->block_flags = m + l.block_flags;
    s->page_flags = m + l.page_flags;
    s->mem = mem;
    s->mem_size = l.total;
    s->rng = 1u;
    s->powered = true;
    if (format) {
        memset(m, 0xFF, l.erase_count);
        memset(m + l.erase_count, 0, l.total - l.erase_count);
    }
    return true;
}

static uint32_t rnd(sim_flash_t *s)
{
    uint32_t x = s->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng = x;
    return x;
}

static uint32_t total_pages(const sim_flash_t *s)
{
    return s->num_blocks * s->pages_per_block;
}

static uint8_t *page_data(sim_flash_t *s, uint32_t page)
{
    return s->data + (size_t)page * s->page_size;
}

/* Counts a program/erase operation; true if this one is to be interrupted by the armed power cut. */
static bool cut_now(sim_flash_t *s)
{
    if (s->cut_countdown == 0)
        return false;
    if (--s->cut_countdown != 0)
        return false;
    s->powered = false;
    s->stats.power_cuts++;
    return true;
}

static bool cut_erase_now(sim_flash_t *s)
{
    if (s->cut_erase_countdown == 0 || --s->cut_erase_countdown != 0)
        return false;
    s->powered = false;
    s->stats.power_cuts++;
    return true;
}

int sim_flash_read(sim_flash_t *s, uint32_t page, uint32_t off, uint8_t *buf, uint32_t len)
{
    s->stats.reads++;
    if (!s->powered || page >= total_pages(s) || off > s->page_size || len > s->page_size - off)
        return FLASH_DEV_ERR;
    if (s->page_flags[page] & SIM_FLASH_PG_ECC) {
        s->stats.read_errors++;
        memcpy(buf, page_data(s, page) + off, len); /* like w25n_read: the (uncorrected) data is delivered anyway */
        return FLASH_DEV_ERR_ECC;
    }
    memcpy(buf, page_data(s, page) + off, len);
    return 0;
}

/* The interrupted program: the first L bytes programmed, byte L partially, the rest unchanged. NAND: the page counts
 * as programmed unless nothing changed, and has an ECC error unless nothing or everything changed. */
static void prog_partial(sim_flash_t *s, uint32_t page, const uint8_t *buf)
{
    uint8_t *d = page_data(s, page);
    uint32_t len = rnd(s) % (s->page_size + 1u);
    for (uint32_t i = 0; i < len; i++)
        d[i] &= buf[i];
    if (len < s->page_size)
        d[len] &= (uint8_t)(buf[len] | rnd(s));
    if (len > 0) {
        s->page_flags[page] |= SIM_FLASH_PG_PROGRAMMED;
        if (len < s->page_size)
            s->page_flags[page] |= SIM_FLASH_PG_ECC;
    }
}

int sim_flash_prog(sim_flash_t *s, uint32_t page, const uint8_t *buf)
{
    s->stats.progs++;
    if (!s->powered || page >= total_pages(s))
        return -1;
    uint32_t block = page / s->pages_per_block;
    if (cut_now(s)) {
        if (!(s->block_flags[block] & (SIM_FLASH_BLK_FACTORY_BAD | SIM_FLASH_BLK_WORN)))
            prog_partial(s, page, buf);
        return -1;
    }
    if (s->block_flags[block] & (SIM_FLASH_BLK_FACTORY_BAD | SIM_FLASH_BLK_WORN)) {
        s->stats.prog_fails++;
        return -1;
    }
    /* once per erase, and no page of the block above this one programmed yet */
    uint32_t last = (block + 1u) * s->pages_per_block;
    for (uint32_t p = page; p < last; p++) {
        if (s->page_flags[p] & SIM_FLASH_PG_PROGRAMMED) {
            s->stats.violations++;
            s->stats.prog_fails++;
            return -1;
        }
    }
    s->page_flags[page] |= SIM_FLASH_PG_PROGRAMMED;
    uint8_t *d = page_data(s, page);
    for (uint32_t i = 0; i < s->page_size; i++)
        d[i] &= buf[i];
    return 0;
}

static void erase_page(sim_flash_t *s, uint32_t page)
{
    memset(page_data(s, page), 0xFF, s->page_size);
    s->page_flags[page] = 0;
}

/* The interrupted erase: each page erased, unchanged or partially erased (random bits set, ECC error). */
static void erase_partial(sim_flash_t *s, uint32_t block)
{
    for (uint32_t i = 0; i < s->pages_per_block; i++) {
        uint32_t page = block * s->pages_per_block + i;
        switch (rnd(s) % 3u) {
        case 0:
            erase_page(s, page);
            break;
        case 1:
            break;
        default: {
            uint8_t *d = page_data(s, page);
            for (uint32_t j = 0; j < s->page_size; j++)
                d[j] |= (uint8_t)rnd(s);
            s->page_flags[page] |= SIM_FLASH_PG_ECC;
            break;
        }
        }
    }
}

int sim_flash_erase(sim_flash_t *s, uint32_t block)
{
    s->stats.erases++;
    if (!s->powered || block >= s->num_blocks)
        return -1;
    uint8_t *f = &s->block_flags[block];
    if (!(*f & SIM_FLASH_BLK_FACTORY_BAD) && s->wear_limit[block] != 0 &&
        s->erase_count[block] >= s->wear_limit[block])
        *f |= SIM_FLASH_BLK_WORN;
    bool cut = cut_now(s);
    if (!cut)
        cut = cut_erase_now(s);
    if (cut) {
        if (!(*f & (SIM_FLASH_BLK_FACTORY_BAD | SIM_FLASH_BLK_WORN)))
            erase_partial(s, block);
        return -1;
    }
    if (*f & (SIM_FLASH_BLK_FACTORY_BAD | SIM_FLASH_BLK_WORN)) {
        s->stats.erase_fails++;
        return -1;
    }
    for (uint32_t i = 0; i < s->pages_per_block; i++)
        erase_page(s, block * s->pages_per_block + i);
    s->erase_count[block]++;
    return 0;
}

bool sim_flash_is_bad(sim_flash_t *s, uint32_t block)
{
    if (!s->powered || block >= s->num_blocks)
        return false;
    return (s->block_flags[block] & (SIM_FLASH_BLK_FACTORY_BAD | SIM_FLASH_BLK_MARKED_BAD)) != 0;
}

void sim_flash_mark_bad(sim_flash_t *s, uint32_t block)
{
    if (s->powered && block < s->num_blocks)
        s->block_flags[block] |= SIM_FLASH_BLK_MARKED_BAD;
}

bool sim_flash_is_free(sim_flash_t *s, uint32_t page)
{
    if (!s->powered || page >= total_pages(s))
        return false;
    if (s->page_flags[page] & SIM_FLASH_PG_PROGRAMMED)
        return false;
    const uint8_t *d = page_data(s, page);
    for (uint32_t i = 0; i < s->page_size; i++)
        if (d[i] != 0xFF)
            return false;
    return true;
}

static int dev_read(void *ctx, uint32_t page, uint32_t off, uint8_t *buf, uint32_t len)
{
    return sim_flash_read(ctx, page, off, buf, len);
}

static int dev_prog(void *ctx, uint32_t page, const uint8_t *buf)
{
    return sim_flash_prog(ctx, page, buf);
}

static int dev_erase(void *ctx, uint32_t block)
{
    return sim_flash_erase(ctx, block);
}

static bool dev_is_bad(void *ctx, uint32_t block)
{
    return sim_flash_is_bad(ctx, block);
}

static void dev_mark_bad(void *ctx, uint32_t block)
{
    sim_flash_mark_bad(ctx, block);
}

static bool dev_is_free(void *ctx, uint32_t page)
{
    return sim_flash_is_free(ctx, page);
}

void sim_flash_dev(sim_flash_t *s, flash_dev_t *dev)
{
    dev->page_size = s->page_size;
    dev->pages_per_block = s->pages_per_block;
    dev->num_blocks = s->num_blocks;
    dev->read = dev_read;
    dev->prog = dev_prog;
    dev->erase = dev_erase;
    dev->is_bad = dev_is_bad;
    dev->mark_bad = dev_mark_bad;
    dev->is_free = dev_is_free;
    dev->ctx = s;
}

void sim_flash_seed(sim_flash_t *s, uint32_t seed)
{
    s->rng = seed ? seed : 1u;
}

void sim_flash_set_factory_bad(sim_flash_t *s, uint32_t block)
{
    if (block < s->num_blocks)
        s->block_flags[block] |= SIM_FLASH_BLK_FACTORY_BAD;
}

void sim_flash_set_wear_limit(sim_flash_t *s, uint32_t block, uint32_t erases)
{
    if (block == SIM_FLASH_ALL_BLOCKS) {
        for (uint32_t b = 0; b < s->num_blocks; b++)
            s->wear_limit[b] = erases;
    } else if (block < s->num_blocks) {
        s->wear_limit[block] = erases;
    }
}

void sim_flash_set_ecc_error(sim_flash_t *s, uint32_t page)
{
    if (page < total_pages(s))
        s->page_flags[page] |= SIM_FLASH_PG_ECC;
}

void sim_flash_set_power_cut(sim_flash_t *s, uint32_t k)
{
    s->cut_countdown = k;
}

void sim_flash_set_power_cut_erase(sim_flash_t *s, uint32_t k)
{
    s->cut_erase_countdown = k;
}

bool sim_flash_powered(const sim_flash_t *s)
{
    return s->powered;
}

void sim_flash_power_on(sim_flash_t *s)
{
    s->powered = true;
    s->cut_countdown = 0;
    s->cut_erase_countdown = 0;
}

uint32_t sim_flash_bad_blocks(const sim_flash_t *s)
{
    uint32_t n = 0;
    for (uint32_t b = 0; b < s->num_blocks; b++)
        if (s->block_flags[b] & (SIM_FLASH_BLK_FACTORY_BAD | SIM_FLASH_BLK_MARKED_BAD | SIM_FLASH_BLK_WORN))
            n++;
    return n;
}

int sim_flash_save(const sim_flash_t *s, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    size_t n = fwrite(s->mem, 1, s->mem_size, f);
    int rc = fclose(f);
    return (n == s->mem_size && rc == 0) ? 0 : -1;
}

int sim_flash_load(sim_flash_t *s, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    int rc = -1;
    if (fseek(f, 0, SEEK_END) == 0 && ftell(f) == (long)s->mem_size && fseek(f, 0, SEEK_SET) == 0 &&
        fread(s->mem, 1, s->mem_size, f) == s->mem_size)
        rc = 0;
    fclose(f);
    return rc;
}
