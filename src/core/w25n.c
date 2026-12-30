/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* w25n.c - W25N01GV/W25N02KV SPI-NAND command logic over a transport callback. See include/mp3pw/w25n.h. */
#include "mp3pw/w25n.h"

#include <string.h>

#define CHUNK 64u /* compare/scan granularity (stack buffer) */

static uint32_t now(const w25n_t *n)
{
    return n->spi.now_us(n->spi.ctx);
}

static void xfer(w25n_t *n, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len, uint8_t *rx,
                 size_t rx_len)
{
    n->spi.xfer(n->spi.ctx, hdr, hdr_len, tx, tx_len, rx, rx_len);
}

static void command(w25n_t *n, uint8_t op)
{
    xfer(n, &op, 1, NULL, 0, NULL, 0);
}

uint8_t w25n_read_sr(w25n_t *n, uint8_t addr)
{
    const uint8_t h[2] = {W25N_CMD_READ_SR, addr};
    uint8_t v = 0xFF;
    xfer(n, h, 2, NULL, 0, &v, 1);
    return v;
}

static void write_sr(w25n_t *n, uint8_t addr, uint8_t v)
{
    const uint8_t h[3] = {W25N_CMD_WRITE_SR, addr, v};
    xfer(n, h, 3, NULL, 0, NULL, 0);
}

/* Polls status register 3 until BUSY clears: 0 (and SR3 in *sr3), or -1 after timeout_us (the chip counts as busy
 * then: the next operation waits for it first instead of sending a command it would ignore). */
static int wait_ready(w25n_t *n, uint32_t timeout_us, uint8_t *sr3)
{
    uint32_t t0 = now(n);
    for (;;) {
        uint8_t s = w25n_read_sr(n, W25N_SR3);
        if (!(s & W25N_SR3_BUSY)) {
            n->ready = true;
            if (sr3 != NULL)
                *sr3 = s;
            return 0;
        }
        if ((uint32_t)(now(n) - t0) > timeout_us) {
            n->st.timeouts++;
            n->ready = false;
            return -1;
        }
        if (n->spi.poll != NULL)
            n->spi.poll(n->spi.ctx);
    }
}

static bool usable(w25n_t *n)
{
    if (n->init_result != W25N_INIT_OK)
        return false;
    return n->ready || wait_ready(n, W25N_TIMEOUT_READ_US, NULL) == 0;
}

/* Command with a page address: 01GV dummy byte + PA15..0, 02KV PA23..16 (only PA16 used) + PA15..0. */
static void page_command(w25n_t *n, uint8_t op, uint32_t page)
{
    const uint8_t h[4] = {op, (uint8_t)(page >> 16), (uint8_t)(page >> 8), (uint8_t)page};
    xfer(n, h, 4, NULL, 0, NULL, 0);
}

/* Write Enable, checked: a write-disabled chip would ignore the next program/erase without any failure bit. */
static int write_enable(w25n_t *n)
{
    command(n, W25N_CMD_WRITE_ENABLE);
    uint8_t s = w25n_read_sr(n, W25N_SR3);
    if ((s & (W25N_SR3_WEL | W25N_SR3_BUSY)) != W25N_SR3_WEL) {
        n->st.wel_fails++;
        if (s & W25N_SR3_BUSY)
            n->ready = false;
        return -1;
    }
    return 0;
}

w25n_ecc_t w25n_ecc_decode(w25n_model_t model, uint8_t sr3)
{
    switch ((sr3 & (W25N_SR3_ECC1 | W25N_SR3_ECC0)) >> 4) {
    case 0:
        return W25N_ECC_OK;
    case 1:
        return W25N_ECC_CORRECTED;
    case 2:
        return W25N_ECC_FAILED;
    default: /* 01GV: uncorrectable in several pages (continuous read); 02KV: corrected above the threshold */
        return model == W25N_02KV ? W25N_ECC_REFRESH : W25N_ECC_FAILED;
    }
}

/* Page Data Read into the chip's buffer, unless the page is there already. */
static int load_page(w25n_t *n, uint32_t page)
{
    if (n->buf_page == page) {
        n->st.buffer_hits++;
        return 0;
    }
    n->buf_page = W25N_NO_PAGE;
    page_command(n, W25N_CMD_PAGE_DATA_READ, page);
    n->st.page_reads++;
    uint8_t sr3;
    if (wait_ready(n, W25N_TIMEOUT_READ_US, &sr3) < 0)
        return -1;
    n->buf_ecc = w25n_ecc_decode(n->model, sr3);
    n->buf_page = page;
    return 0;
}

/* load_page with one retry of an uncorrectable page and the ECC statistics (once per Page Data Read). 0 ok,
 * FLASH_DEV_ERR_ECC, FLASH_DEV_ERR. */
static int open_page(w25n_t *n, uint32_t page)
{
    bool fresh = n->buf_page != page;
    if (load_page(n, page) < 0)
        return FLASH_DEV_ERR;
    if (fresh && n->buf_ecc == W25N_ECC_FAILED) {
        n->st.ecc_retries++;
        n->buf_page = W25N_NO_PAGE;
        if (load_page(n, page) < 0)
            return FLASH_DEV_ERR;
    }
    if (fresh) {
        if (n->buf_ecc == W25N_ECC_CORRECTED)
            n->st.ecc_corrected++;
        else if (n->buf_ecc == W25N_ECC_REFRESH)
            n->st.ecc_refresh++;
        else if (n->buf_ecc == W25N_ECC_FAILED)
            n->st.ecc_failed++;
    }
    return n->buf_ecc == W25N_ECC_FAILED ? FLASH_DEV_ERR_ECC : 0;
}

/* Buffer read mode: column address + 1 dummy byte. */
static void read_buffer(w25n_t *n, uint32_t col, uint8_t *buf, uint32_t len)
{
    const uint8_t h[4] = {n->read_cmd, (uint8_t)(col >> 8), (uint8_t)col, 0x00};
    xfer(n, h, 4, NULL, 0, buf, len);
}

static uint32_t total_pages(const w25n_t *n)
{
    return n->num_blocks * W25N_PAGES_PER_BLOCK;
}

static void set_bad(w25n_t *n, uint32_t block, bool bad)
{
    if (bad)
        n->bad[block / 32u] |= 1u << (block % 32u);
    else
        n->bad[block / 32u] &= ~(1u << (block % 32u));
}

bool w25n_is_bad(const w25n_t *n, uint32_t block)
{
    return block >= n->num_blocks || (n->bad[block / 32u] >> (block % 32u) & 1u) != 0u;
}

int w25n_read(w25n_t *n, uint32_t page, uint32_t col, uint8_t *buf, uint32_t len)
{
    uint32_t size = W25N_PAGE + n->spare_size;
    if (!usable(n) || page >= total_pages(n) || col > size || len > size - col)
        return FLASH_DEV_ERR;
    int rc = open_page(n, page);
    if (rc == FLASH_DEV_ERR)
        return rc;
    if (len != 0u)
        read_buffer(n, col, buf, len);
    n->st.reads++;
    n->st.read_bytes += len;
    return rc;
}

/* Reads the programmed page back and compares it with data. */
static int verify_page(w25n_t *n, uint32_t page, const uint8_t *data)
{
    uint8_t chunk[CHUNK];
    if (open_page(n, page) != 0)
        return -1;
    for (uint32_t off = 0; off < W25N_PAGE; off += CHUNK) {
        read_buffer(n, off, chunk, CHUNK);
        if (memcmp(chunk, data + off, CHUNK) != 0)
            return -1;
    }
    return 0;
}

int w25n_program(w25n_t *n, uint32_t page, const uint8_t *data)
{
    if (!usable(n) || page >= total_pages(n))
        return FLASH_DEV_ERR;
    if (w25n_is_bad(n, page / W25N_PAGES_PER_BLOCK)) {
        n->st.refused++;
        return FLASH_DEV_ERR;
    }
    n->st.programs++;
    if (write_enable(n) < 0)
        return FLASH_DEV_ERR;
    n->buf_page = W25N_NO_PAGE; /* Load Program Data replaces the buffer */
    const uint8_t h[3] = {W25N_CMD_LOAD, 0x00, 0x00};
    xfer(n, h, 3, data, W25N_PAGE, NULL, 0);
    page_command(n, W25N_CMD_PROGRAM_EXECUTE, page);
    uint8_t sr3;
    if (wait_ready(n, W25N_TIMEOUT_PROGRAM_US, &sr3) < 0)
        return FLASH_DEV_ERR;
    if (sr3 & W25N_SR3_P_FAIL) {
        n->st.prog_fails++;
        return FLASH_DEV_ERR;
    }
    if (n->verify && verify_page(n, page, data) < 0) {
        n->st.verify_errors++;
        return FLASH_DEV_ERR;
    }
    return 0;
}

int w25n_erase(w25n_t *n, uint32_t block)
{
    if (!usable(n) || block >= n->num_blocks)
        return FLASH_DEV_ERR;
    if (w25n_is_bad(n, block)) {
        n->st.refused++;
        return FLASH_DEV_ERR;
    }
    n->st.erases++;
    if (write_enable(n) < 0)
        return FLASH_DEV_ERR;
    n->buf_page = W25N_NO_PAGE;
    page_command(n, W25N_CMD_BLOCK_ERASE, block * W25N_PAGES_PER_BLOCK);
    uint8_t sr3;
    if (wait_ready(n, W25N_TIMEOUT_ERASE_US, &sr3) < 0)
        return FLASH_DEV_ERR;
    if (sr3 & W25N_SR3_E_FAIL) {
        n->st.erase_fails++;
        return FLASH_DEV_ERR;
    }
    return 0;
}

void w25n_mark_bad(w25n_t *n, uint32_t block)
{
    if (block >= n->num_blocks)
        return;
    set_bad(n, block, true);
    n->st.marked_bad++;
    /* the marker 00h 00h at columns 800h/801h of the first page; Load Program Data resets the rest of the buffer
     * to FFh, so the main area is not changed (see w25n.h: no erase first) */
    static const uint8_t marker[2] = {0x00, 0x00};
    const uint8_t h[3] = {W25N_CMD_LOAD, (uint8_t)(W25N_MARKER_COL >> 8), (uint8_t)W25N_MARKER_COL};
    uint8_t sr3 = 0;
    if (!usable(n)) {
        n->st.marker_fails++;
        return;
    }
    /* with ECC-E = 0 (raw, as Linux spinand_markbad): the chip programs only the two marker bytes instead of
     * recomputing the parity of all four sectors over page 0's existing parity */
    uint8_t sr2 = w25n_read_sr(n, W25N_SR2);
    write_sr(n, W25N_SR2, (uint8_t)(sr2 & ~W25N_SR2_ECC_E));
    if ((w25n_read_sr(n, W25N_SR2) & W25N_SR2_ECC_E) == 0u && write_enable(n) == 0) {
        n->buf_page = W25N_NO_PAGE;
        xfer(n, h, 3, marker, sizeof marker, NULL, 0);
        page_command(n, W25N_CMD_PROGRAM_EXECUTE, block * W25N_PAGES_PER_BLOCK);
        if (wait_ready(n, W25N_TIMEOUT_PROGRAM_US, &sr3) < 0 || (sr3 & W25N_SR3_P_FAIL))
            n->st.marker_fails++;
    } else {
        n->st.marker_fails++;
    }
    /* ECC back on - without it every later read would go unchecked: if that fails, the device is given up */
    for (int i = 0; i < 3; i++) {
        if (w25n_read_sr(n, W25N_SR2) & W25N_SR2_ECC_E)
            return;
        if (!n->ready && wait_ready(n, W25N_TIMEOUT_PROGRAM_US, NULL) < 0)
            continue;
        write_sr(n, W25N_SR2, (uint8_t)(sr2 | W25N_SR2_ECC_E));
    }
    if (!(w25n_read_sr(n, W25N_SR2) & W25N_SR2_ECC_E))
        n->init_result = W25N_INIT_CONFIG;
}

bool w25n_is_free(w25n_t *n, uint32_t page)
{
    uint8_t chunk[CHUNK];
    if (!usable(n) || page >= total_pages(n) || open_page(n, page) != 0)
        return false;
    uint32_t size = W25N_PAGE + n->spare_size; /* the spare area too: ECC parity of a programmed page */
    for (uint32_t off = 0; off < size; off += CHUNK) {
        read_buffer(n, off, chunk, CHUNK);
        for (uint32_t i = 0; i < CHUNK; i++)
            if (chunk[i] != 0xFF)
                return false;
    }
    return true;
}

static int read_lut_raw(w25n_t *n, uint16_t *lba, uint16_t *pba, uint32_t max)
{
    uint8_t raw[4u * W25N_LUT_LINKS];
    const uint8_t h[2] = {W25N_CMD_READ_LUT, 0x00};
    xfer(n, h, 2, NULL, 0, raw, sizeof raw);
    int used = 0;
    for (uint32_t i = 0; i < W25N_LUT_LINKS; i++) {
        uint16_t l = (uint16_t)(raw[4u * i] << 8 | raw[4u * i + 1u]);
        uint16_t p = (uint16_t)(raw[4u * i + 2u] << 8 | raw[4u * i + 3u]);
        if (i < max) {
            lba[i] = l;
            pba[i] = p;
        }
        if (l & (W25N_LUT_ENABLE | W25N_LUT_INVALID))
            used++;
    }
    return used;
}

int w25n_read_lut(w25n_t *n, uint16_t *lba, uint16_t *pba, uint32_t max)
{
    if (!usable(n) || n->model != W25N_01GV)
        return -1;
    return read_lut_raw(n, lba, pba, max);
}

int w25n_bbm_swap(w25n_t *n, uint16_t lba, uint16_t pba)
{
    if (!usable(n) || n->model != W25N_01GV || (w25n_read_sr(n, W25N_SR3) & W25N_SR3_LUT_F))
        return -1;
    if (write_enable(n) < 0)
        return -1;
    n->buf_page = W25N_NO_PAGE;
    const uint8_t h[5] = {W25N_CMD_BBM_SWAP, (uint8_t)(lba >> 8), (uint8_t)lba, (uint8_t)(pba >> 8), (uint8_t)pba};
    xfer(n, h, 5, NULL, 0, NULL, 0);
    if (wait_ready(n, W25N_TIMEOUT_PROGRAM_US, NULL) < 0)
        return -1;
    /* the chip now reaches pba through lba: pba must not be used directly */
    if (pba < n->num_blocks)
        set_bad(n, pba, true);
    if (lba < n->num_blocks)
        set_bad(n, lba, false);
    return 0;
}

/* Bad block table: the factory/mark_bad marker in the spare area of each block's first page, then (01GV) the
 * replacement blocks of the look-up table. */
static int scan_bad_blocks(w25n_t *n)
{
    for (uint32_t b = 0; b < n->num_blocks; b++) {
        uint8_t m[2];
        if (load_page(n, b * W25N_PAGES_PER_BLOCK) < 0) /* an ECC result does not matter for the marker */
            return -1;
        read_buffer(n, W25N_MARKER_COL, m, 2);
        if (m[0] != 0xFF || m[1] != 0xFF) {
            set_bad(n, b, true);
            n->st.factory_bad++;
        }
    }
    if (n->model == W25N_01GV) {
        uint16_t lba[W25N_LUT_LINKS], pba[W25N_LUT_LINKS];
        read_lut_raw(n, lba, pba, W25N_LUT_LINKS);
        for (uint32_t i = 0; i < W25N_LUT_LINKS; i++) {
            uint32_t p = pba[i] & 0x3FFu;
            /* enabled links, also ones no longer valid (their block was in use as a replacement) */
            if ((lba[i] & W25N_LUT_ENABLE) && p < n->num_blocks && !w25n_is_bad(n, p)) {
                set_bad(n, p, true);
                n->st.lut_reserved++;
            }
        }
    }
    return 0;
}

w25n_init_t w25n_init(w25n_t *n, const w25n_spi_t *spi, const w25n_config_t *cfg)
{
    memset(n, 0, sizeof *n);
    n->spi = *spi;
    n->buf_page = W25N_NO_PAGE;
    n->read_cmd = (cfg != NULL && cfg->read_cmd != 0u) ? cfg->read_cmd : W25N_CMD_FAST_READ;
    n->verify = cfg != NULL && cfg->verify;
    n->init_result = W25N_INIT_TIMEOUT;
    /* a reset aborts a running program/erase (datasheets 8.2.1: check BUSY first) - e.g. after an MCU-only reset;
     * a chip still busy after the erase timeout is reset anyway */
    wait_ready(n, W25N_TIMEOUT_ERASE_US, NULL);
    command(n, W25N_CMD_RESET);
    if (wait_ready(n, W25N_TIMEOUT_RESET_US, NULL) < 0)
        return n->init_result;
    const uint8_t h[2] = {W25N_CMD_JEDEC_ID, 0x00};
    xfer(n, h, 2, NULL, 0, n->id, 3);
    n->init_result = W25N_INIT_NO_CHIP;
    if (n->id[0] != 0xEF || n->id[1] != 0xAA)
        return n->init_result;
    if (n->id[2] == 0x21) {
        n->model = W25N_01GV;
        n->chip_blocks = W25N_BLOCKS_01GV;
        n->spare_size = W25N_SPARE_01GV;
    } else if (n->id[2] == 0x22) {
        n->model = W25N_02KV;
        n->chip_blocks = W25N_BLOCKS_02KV;
        n->spare_size = W25N_SPARE_02KV;
    } else {
        return n->init_result;
    }
    n->num_blocks = n->chip_blocks;
    if (cfg != NULL && cfg->max_blocks != 0u && cfg->max_blocks < n->chip_blocks)
        n->num_blocks = cfg->max_blocks;
    n->sr_found[0] = w25n_read_sr(n, W25N_SR1);
    n->sr_found[1] = w25n_read_sr(n, W25N_SR2);
    n->sr_found[2] = w25n_read_sr(n, W25N_SR3);
    /* write protection off: BP3..0/TB (1 after power-up), WP-E, SRP1/0 */
    /* Within tPUW after power-up the chip ignores Write Status Register (datasheets 6.2; no value given): written and
     * read back until it holds, for at most W25N_TIMEOUT_PUW_US. SR2: internal ECC on, buffer read mode, not in OTP
     * mode; the other bits (02KV: output driver, HOLD) kept. */
    uint32_t t0 = now(n);
    uint8_t want = (uint8_t)((n->sr_found[1] | W25N_SR2_ECC_E | W25N_SR2_BUF) & ~W25N_SR2_OTP_E);
    for (;;) {
        write_sr(n, W25N_SR1, 0x00);
        n->init_result = W25N_INIT_PROTECTED;
        if (!(w25n_read_sr(n, W25N_SR1) & W25N_SR1_BP_TB)) {
            if (w25n_read_sr(n, W25N_SR2) != want)
                write_sr(n, W25N_SR2, want);
            n->init_result = W25N_INIT_CONFIG;
            uint8_t sr2 = w25n_read_sr(n, W25N_SR2);
            if ((sr2 & (W25N_SR2_ECC_E | W25N_SR2_BUF | W25N_SR2_OTP_E)) == (W25N_SR2_ECC_E | W25N_SR2_BUF))
                break;
        }
        if ((uint32_t)(now(n) - t0) > W25N_TIMEOUT_PUW_US)
            return n->init_result;
        n->st.puw_retries++;
        if (n->spi.poll != NULL)
            n->spi.poll(n->spi.ctx);
    }
    n->init_result = W25N_INIT_TIMEOUT;
    if (scan_bad_blocks(n) < 0)
        return n->init_result;
    n->init_result = W25N_INIT_OK;
    return n->init_result;
}

/* ---- flash_dev_t ---- */

static int dev_read(void *ctx, uint32_t page, uint32_t off, uint8_t *buf, uint32_t len)
{
    if (off > W25N_PAGE || len > W25N_PAGE - off)
        return FLASH_DEV_ERR;
    return w25n_read(ctx, page, off, buf, len);
}

static int dev_prog(void *ctx, uint32_t page, const uint8_t *buf)
{
    return w25n_program(ctx, page, buf);
}

static int dev_erase(void *ctx, uint32_t block)
{
    return w25n_erase(ctx, block);
}

static bool dev_is_bad(void *ctx, uint32_t block)
{
    return w25n_is_bad(ctx, block);
}

static void dev_mark_bad(void *ctx, uint32_t block)
{
    w25n_mark_bad(ctx, block);
}

static bool dev_is_free(void *ctx, uint32_t page)
{
    return w25n_is_free(ctx, page);
}

void w25n_flash_dev(w25n_t *n, flash_dev_t *dev)
{
    memset(dev, 0, sizeof *dev);
    dev->page_size = W25N_PAGE;
    dev->pages_per_block = W25N_PAGES_PER_BLOCK;
    dev->num_blocks = n->num_blocks;
    dev->read = dev_read;
    dev->prog = dev_prog;
    dev->erase = dev_erase;
    dev->is_bad = dev_is_bad;
    dev->mark_bad = dev_mark_bad;
    dev->is_free = dev_is_free;
    dev->ctx = n;
}
