/* (adapted from the author's RP2AT-VGA project, https://github.com/mlatzig/rp2at-vga) */
/* sim_w25n_chip.c - W25N01GV/W25N02KV simulated at command level (see sim_w25n_chip.h). */
#include "sim_w25n_chip.h"

#include <string.h>

#define T_READ_ECC 60u /* tRD2 max */
#define T_READ 25u     /* tRD1 max (ECC off) */
#define T_RD3 7u       /* end of a continuous read */
#define T_PROG 250u    /* tPP typ */
#define T_ERASE 2000u  /* tBE typ */
#define T_RESET 5u
#define T_BBM 250u
#define T_NO_POWER 100u

#define BP_BITS 0x78u /* BP3..BP0 */

static bool powered(const sim_w25n_chip_t *c)
{
    return sim_flash_powered(c->flash);
}

static bool busy(const sim_w25n_chip_t *c)
{
    return c->stuck_busy || c->now_us < c->busy_until;
}

static void set_busy(sim_w25n_chip_t *c, uint32_t us)
{
    c->busy_until = c->now_us + us;
}

static uint32_t total_pages(const sim_w25n_chip_t *c)
{
    return c->flash->num_blocks * c->flash->pages_per_block;
}

static uint32_t buf_size(const sim_w25n_chip_t *c)
{
    return W25N_PAGE + c->spare;
}

bool sim_w25n_init(sim_w25n_chip_t *c, sim_flash_t *flash, w25n_model_t model)
{
    if ((model == W25N_01GV && flash->kind != SIM_FLASH_NAND1G) ||
        (model == W25N_02KV && flash->kind != SIM_FLASH_NAND2G) || model == W25N_NONE)
        return false;
    memset(c, 0, sizeof *c);
    c->flash = flash;
    c->model = model;
    c->spare = model == W25N_01GV ? W25N_SPARE_01GV : W25N_SPARE_02KV;
    c->puw_us = SIM_W25N_PUW_US;
    c->id[0] = 0xEF;
    c->id[1] = 0xAA;
    c->id[2] = model == W25N_01GV ? 0x21 : 0x22;
    sim_w25n_power_on(c);
    return true;
}

/* Logical page -> physical page through the BBM look-up table. */
static uint32_t phys_page(const sim_w25n_chip_t *c, uint32_t page)
{
    uint32_t ppb = c->flash->pages_per_block;
    uint32_t blk = page / ppb;
    for (uint32_t i = 0; i < c->lut_n; i++)
        if ((c->lut_lba[i] & (W25N_LUT_ENABLE | W25N_LUT_INVALID)) == W25N_LUT_ENABLE &&
            (uint32_t)(c->lut_lba[i] & 0x3FFFu) == blk)
            return (uint32_t)c->lut_pba[i] * ppb + page % ppb;
    return page;
}

static uint8_t flips_of(const sim_w25n_chip_t *c, uint32_t page)
{
    for (uint32_t i = 0; i < SIM_W25N_FLIP_SLOTS; i++)
        if (c->flip_bits[i] != 0 && c->flip_page[i] == page)
            return c->flip_bits[i];
    return 0;
}

/* Page Data Read: physical page into the buffer, ECC status into SR3. */
static void load_page(sim_w25n_chip_t *c, uint32_t page)
{
    uint32_t phys = phys_page(c, page);
    uint32_t ecc = 0; /* ECC-1/ECC-0 */
    c->stats.page_reads++;
    memset(c->buf, 0xFF, sizeof c->buf);
    if (phys < total_pages(c)) {
        int rc = sim_flash_read(c->flash, phys, 0, c->buf, W25N_PAGE);
        if (rc == FLASH_DEV_ERR_ECC) {
            memcpy(c->buf, c->flash->data + (size_t)phys * W25N_PAGE, W25N_PAGE); /* raw, uncorrected */
            ecc = 2;
        }
        uint32_t blk = phys / c->flash->pages_per_block;
        if (phys % c->flash->pages_per_block == 0 && sim_flash_is_bad(c->flash, blk)) {
            c->buf[W25N_MARKER_COL] = 0x00;
            c->buf[W25N_MARKER_COL + 1] = 0x00;
        }
        if (!sim_flash_is_free(c->flash, phys)) { /* programmed: ECC parity bytes in the spare area */
            for (uint32_t s = 0; s < 4; s++) {
                if (c->model == W25N_01GV)
                    memset(c->buf + 0x808 + 16u * s, 0x00, 8); /* EPC 808h-80Fh, ... */
                else
                    memset(c->buf + 0x840 + 16u * s, 0x00, 13); /* EPC 840h-84Ch, ... */
            }
        }
        uint8_t f = flips_of(c, phys);
        if (ecc == 0 && f != 0) {
            if (c->model == W25N_01GV)
                ecc = f == 1 ? 1u : 2u;
            else
                ecc = f <= 4 ? 1u : f <= 8 ? 3u : 2u;
        }
    }
    if (!(c->sr2 & W25N_SR2_ECC_E))
        ecc = 0;
    if (ecc == 2)
        c->last_ecc_fail = page;
    c->sr3 = (uint8_t)((c->sr3 & ~(W25N_SR3_ECC1 | W25N_SR3_ECC0 | W25N_SR3_WEL)) | ecc << 4);
    c->buf_page = phys;
    set_busy(c, (c->sr2 & W25N_SR2_ECC_E) ? T_READ_ECC : T_READ);
}

static uint32_t page_address(const sim_w25n_chip_t *c, const uint8_t *in)
{
    uint32_t pa = (uint32_t)in[2] << 8 | in[3];
    if (c->model == W25N_02KV)
        pa |= (uint32_t)(in[1] & 1u) << 16; /* PA[23:17] ignored */
    return pa;
}

static bool take_wel(sim_w25n_chip_t *c)
{
    if (!(c->sr3 & W25N_SR3_WEL)) {
        c->stats.wel_ignored++;
        return false;
    }
    return true;
}

static void program_execute(sim_w25n_chip_t *c, uint32_t page)
{
    if (!take_wel(c))
        return;
    c->sr3 &= (uint8_t)~(W25N_SR3_WEL | W25N_SR3_P_FAIL);
    c->stats.programs++;
    set_busy(c, T_PROG);
    uint32_t phys = phys_page(c, page);
    if ((c->sr1 & BP_BITS) || phys >= total_pages(c)) {
        c->stats.protected_rejects += (c->sr1 & BP_BITS) ? 1u : 0u;
        c->sr3 |= W25N_SR3_P_FAIL;
        return;
    }
    uint32_t ppb = c->flash->pages_per_block;
    bool main_ff = true;
    for (uint32_t i = 0; i < W25N_PAGE && main_ff; i++)
        main_ff = c->buf[i] == 0xFF;
    bool marker = c->buf[W25N_MARKER_COL] != 0xFF || c->buf[W25N_MARKER_COL + 1] != 0xFF;
    if (main_ff && marker && phys % ppb == 0) {
        bool was_programmed = !sim_flash_is_free(c->flash, phys);
        c->stats.marker_programs++;
        sim_flash_mark_bad(c->flash, phys / ppb);
        if (was_programmed && (c->sr2 & W25N_SR2_ECC_E)) /* with ECC the parity of all sectors is reprogrammed */
            sim_flash_set_ecc_error(c->flash, phys);
        if (!(c->sr2 & W25N_SR2_ECC_E))
            c->stats.marker_programs_raw++;
        return;
    }
    if (sim_flash_prog(c->flash, phys, c->buf) < 0 && powered(c))
        c->sr3 |= W25N_SR3_P_FAIL;
}

static void block_erase(sim_w25n_chip_t *c, uint32_t page)
{
    if (!take_wel(c))
        return;
    c->sr3 &= (uint8_t)~(W25N_SR3_WEL | W25N_SR3_E_FAIL);
    c->stats.erases++;
    set_busy(c, T_ERASE);
    uint32_t phys = phys_page(c, page);
    if ((c->sr1 & BP_BITS) || phys >= total_pages(c)) {
        c->stats.protected_rejects += (c->sr1 & BP_BITS) ? 1u : 0u;
        c->sr3 |= W25N_SR3_E_FAIL;
        return;
    }
    uint32_t blk = phys / c->flash->pages_per_block;
    if (c->buf_page != W25N_NO_PAGE && c->buf_page / c->flash->pages_per_block == blk)
        c->buf_page = W25N_NO_PAGE;
    if (sim_flash_erase(c->flash, blk) < 0 && powered(c))
        c->sr3 |= W25N_SR3_E_FAIL;
}

static void write_sr(sim_w25n_chip_t *c, uint8_t addr, uint8_t v)
{
    switch (addr & 0xF0u) {
    case W25N_SR1:
        if (!c->sr1_locked)
            c->sr1 = v;
        break;
    case W25N_SR2: {
        uint8_t mask = W25N_SR2_OTP_E | W25N_SR2_ECC_E | W25N_SR2_BUF;
        if (c->model == W25N_02KV)
            mask |= 0x07u; /* ODS-1, ODS-0, H-DIS */
        c->sr2 = (uint8_t)((c->sr2 & ~mask) | (v & mask));
        break;
    }
    default: /* SR3 is read-only; 02KV extended ECC registers: ignored */
        break;
    }
}

static uint8_t read_sr(const sim_w25n_chip_t *c, uint8_t addr)
{
    switch (addr & 0xF0u) {
    case W25N_SR1:
        return c->sr1;
    case W25N_SR2:
        return c->sr2;
    case W25N_SR3: {
        uint8_t s = c->sr3;
        if (c->model == W25N_01GV && c->lut_n >= SIM_W25N_LUT_MAX)
            s |= W25N_SR3_LUT_F;
        return busy(c) ? (uint8_t)(s | W25N_SR3_BUSY) : s;
    }
    case 0x10u: /* 02KV BFD */
        return c->model == W25N_02KV ? 0x40u : 0x00u;
    default:
        return 0x00u;
    }
}

void sim_w25n_power_on(sim_w25n_chip_t *c)
{
    c->sr1 = W25N_SR1_BP_TB;
    c->sr2 = W25N_SR2_ECC_E | (c->power_up_buf0 ? 0u : W25N_SR2_BUF);
    if (c->model == W25N_02KV)
        c->sr2 |= 0x01u; /* H-DIS */
    c->sr3 = 0;
    c->busy_until = c->now_us;
    c->power_on_us = c->now_us;
    c->buf_page = W25N_NO_PAGE;
    if (powered(c)) {
        load_page(c, 0); /* page 0 is loaded at power-up */
        c->sr3 = 0;
        c->busy_until = c->now_us;
    }
}

/* Byte pos of the transaction as sent by the master: header, then tx data, then 00h. */
static uint8_t in_byte(const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len, size_t pos)
{
    if (pos < hdr_len)
        return hdr[pos];
    if (pos - hdr_len < tx_len)
        return tx[pos - hdr_len];
    return 0x00u;
}

void sim_w25n_xfer(sim_w25n_chip_t *c, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len,
                   uint8_t *rx, size_t rx_len)
{
    size_t in_len = hdr_len + tx_len;
    size_t total = in_len + rx_len;
    c->stats.transactions++;
    if (rx_len)
        memset(rx, 0xFF, rx_len);
    if (!powered(c)) {
        c->now_us += T_NO_POWER;
        return;
    }
    c->now_us += 1u + total / 4u;
    if (total == 0)
        return;
    uint8_t in[6];
    for (size_t i = 0; i < sizeof in; i++)
        in[i] = in_byte(hdr, hdr_len, tx, tx_len, i);
    uint8_t op = in[0];
    bool is_status = op == W25N_CMD_READ_SR || op == 0x05u;
    if (busy(c) && op == W25N_CMD_RESET)
        c->stats.reset_while_busy++; /* accepted: aborts the operation (not modelled - it already took effect) */
    if (busy(c) && !is_status && op != W25N_CMD_JEDEC_ID && op != W25N_CMD_RESET) {
        c->stats.busy_ignored++;
        return;
    }
    /* tPUW after power-up: write-related instructions are not accepted yet */
    bool puw = c->now_us < c->power_on_us + c->puw_us;
    if (puw && (op == W25N_CMD_WRITE_ENABLE || op == W25N_CMD_WRITE_SR || op == 0x01u ||
                op == W25N_CMD_PROGRAM_EXECUTE || op == W25N_CMD_BLOCK_ERASE)) {
        c->stats.puw_ignored++;
        return;
    }
    bool gv = c->model == W25N_01GV;
    switch (op) {
    case W25N_CMD_RESET:
        c->sr3 &= (uint8_t)~(W25N_SR3_ECC1 | W25N_SR3_ECC0 | W25N_SR3_P_FAIL | W25N_SR3_E_FAIL | W25N_SR3_WEL);
        c->sr2 &= (uint8_t)~W25N_SR2_OTP_E;
        set_busy(c, T_RESET);
        break;
    case W25N_CMD_JEDEC_ID:
        for (size_t i = 0; i < rx_len; i++) {
            size_t pos = in_len + i;
            if (pos >= 2 && pos < 5)
                rx[i] = c->id[pos - 2];
        }
        break;
    case W25N_CMD_READ_SR:
    case 0x05u:
        c->stats.status_reads++;
        for (size_t i = 0; i < rx_len; i++)
            if (in_len + i >= 2)
                rx[i] = read_sr(c, in[1]);
        break;
    case W25N_CMD_WRITE_SR:
    case 0x01u:
        if (in_len >= 3)
            write_sr(c, in[1], in[2]);
        break;
    case W25N_CMD_WRITE_ENABLE:
        if (!c->ignore_write_enable)
            c->sr3 |= W25N_SR3_WEL;
        break;
    case W25N_CMD_WRITE_DISABLE:
        c->sr3 &= (uint8_t)~W25N_SR3_WEL;
        break;
    case W25N_CMD_PAGE_DATA_READ:
        if (in_len >= 4)
            load_page(c, page_address(c, in));
        break;
    case W25N_CMD_PROGRAM_EXECUTE:
        if (in_len >= 4)
            program_execute(c, page_address(c, in));
        break;
    case W25N_CMD_BLOCK_ERASE:
        if (in_len >= 4)
            block_erase(c, page_address(c, in));
        break;
    case W25N_CMD_LOAD:
    case W25N_CMD_RANDOM_LOAD: {
        if (in_len < 3 || !take_wel(c))
            break;
        c->stats.loads++;
        if (op == W25N_CMD_LOAD)
            memset(c->buf, 0xFF, sizeof c->buf);
        c->buf_page = W25N_NO_PAGE;
        uint32_t col = ((uint32_t)in[1] << 8 | in[2]) & 0xFFFu;
        for (size_t pos = 3; pos < in_len; pos++, col++)
            if (col < buf_size(c))
                c->buf[col] = in_byte(hdr, hdr_len, tx, tx_len, pos);
        break;
    }
    case W25N_CMD_READ:
    case W25N_CMD_FAST_READ:
        if (c->sr2 & W25N_SR2_BUF) {
            uint32_t col = ((uint32_t)in[1] << 8 | in[2]) & 0xFFFu;
            for (size_t i = 0; i < rx_len; i++) {
                size_t pos = in_len + i;
                if (pos >= 4 && col + (pos - 4) < buf_size(c))
                    rx[i] = c->buf[col + (pos - 4)];
            }
        } else { /* continuous read: from column 0 on, through the following pages' main areas */
            size_t first = op == W25N_CMD_READ ? 4u : 5u;
            uint32_t page = c->buf_page;
            uint32_t off = 0;
            for (size_t i = 0; i < rx_len; i++) {
                if (in_len + i < first)
                    continue;
                if (off == W25N_PAGE) {
                    if (page != W25N_NO_PAGE && page + 1u < total_pages(c))
                        load_page(c, ++page);
                    off = 0;
                }
                rx[i] = c->buf[off++];
            }
            c->buf_page = W25N_NO_PAGE; /* the buffer is unreliable after a continuous read */
            set_busy(c, T_RD3);
        }
        break;
    case W25N_CMD_BBM_SWAP:
        if (!gv) {
            c->stats.unknown++;
            break;
        }
        if (in_len < 5 || !take_wel(c))
            break;
        c->sr3 &= (uint8_t)~W25N_SR3_WEL;
        set_busy(c, T_BBM);
        if (c->lut_n < SIM_W25N_LUT_MAX) {
            c->lut_lba[c->lut_n] = (uint16_t)(W25N_LUT_ENABLE | (((uint32_t)in[1] << 8 | in[2]) & 0x3FFu));
            c->lut_pba[c->lut_n] = (uint16_t)(((uint32_t)in[3] << 8 | in[4]) & 0x3FFu);
            c->lut_n++;
        }
        break;
    case W25N_CMD_READ_LUT:
        if (!gv) {
            c->stats.unknown++;
            break;
        }
        for (size_t i = 0; i < rx_len; i++) {
            size_t pos = in_len + i;
            if (pos < 2)
                continue;
            uint32_t link = (uint32_t)(pos - 2) / 4u, b = (uint32_t)(pos - 2) % 4u;
            uint16_t v = 0;
            if (link < c->lut_n)
                v = b < 2 ? c->lut_lba[link] : c->lut_pba[link];
            rx[i] = link < SIM_W25N_LUT_MAX ? (uint8_t)((b % 2u) ? v : v >> 8) : 0x00u;
        }
        break;
    case W25N_CMD_LAST_ECC_FAIL:
        if (!gv) {
            c->stats.unknown++;
            break;
        }
        for (size_t i = 0; i < rx_len; i++) {
            size_t pos = in_len + i;
            if (pos == 2)
                rx[i] = (uint8_t)(c->last_ecc_fail >> 8);
            else if (pos == 3)
                rx[i] = (uint8_t)c->last_ecc_fail;
        }
        break;
    default:
        c->stats.unknown++;
        break;
    }
}

static void spi_xfer(void *ctx, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len, uint8_t *rx,
                     size_t rx_len)
{
    sim_w25n_xfer(ctx, hdr, hdr_len, tx, tx_len, rx, rx_len);
}

static uint32_t spi_now(void *ctx)
{
    return (uint32_t)((sim_w25n_chip_t *)ctx)->now_us;
}

void sim_w25n_spi(sim_w25n_chip_t *c, w25n_spi_t *spi)
{
    spi->xfer = spi_xfer;
    spi->now_us = spi_now;
    spi->poll = NULL;
    spi->ctx = c;
}

bool sim_w25n_set_flips(sim_w25n_chip_t *c, uint32_t page, uint8_t bits)
{
    for (uint32_t i = 0; i < SIM_W25N_FLIP_SLOTS; i++)
        if (c->flip_bits[i] != 0 && c->flip_page[i] == page) {
            c->flip_bits[i] = bits;
            return true;
        }
    if (bits == 0)
        return true;
    for (uint32_t i = 0; i < SIM_W25N_FLIP_SLOTS; i++)
        if (c->flip_bits[i] == 0) {
            c->flip_page[i] = page;
            c->flip_bits[i] = bits;
            return true;
        }
    return false;
}

bool sim_w25n_add_lut(sim_w25n_chip_t *c, uint16_t lba, uint16_t pba)
{
    if (c->model != W25N_01GV || c->lut_n >= SIM_W25N_LUT_MAX)
        return false;
    c->lut_lba[c->lut_n] = (uint16_t)(W25N_LUT_ENABLE | (lba & 0x3FFu));
    c->lut_pba[c->lut_n] = (uint16_t)(pba & 0x3FFu);
    c->lut_n++;
    return true;
}
