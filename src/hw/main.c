#include <stdio.h>
#include <string.h>

#include "hardware/structs/usb.h"
#include "hardware/watchdog.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "tusb.h"

#include "mp3pw/config.h"
#include "mp3pw/api.h"
#include "mp3pw/api_backend.h"
#include "mp3pw/flash_cfg.h"
#include "mp3pw/fram_spi.h"
#include "mp3pw/http_server.h"
#include "mp3pw/led_pattern.h"
#include "mp3pw/line_edit.h"
#include "mp3pw/link_uart.h"
#include "mp3pw/mp3scan.h"
#include "mp3pw/nand_spi.h"
#include "mp3pw/nandfs.h"
#include "mp3pw/player.h"
#include "mp3pw/posstore.h"
#include "mp3pw/radio.h"
#include "mp3pw/radio_net.h"
#include "mp3pw/display.h"
#include "mp3pw/ring.h"
#include "mp3pw/setup.h"
#include "mp3pw/stream_host.h"
#include "mp3pw/w25n.h"
#include "mp3pw/wifi.h"

#define ESC 0x1B
#define STATUS_PERIOD_MS 5000

static mp3pw_config_t cfg;   /* static: lwIP keeps the host name pointer */
static char s_serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];

#define RING_SIZE (64u * 1024u)    /* 4 s at 128 kbit/s; the TLS arena (radio_net.c) needs 48 KB of RAM */
#define TICK_PERIOD_MS 20u

static uint8_t ring_mem[RING_SIZE];
static ring_t ring;
static stream_host_t host;

#if MP3PW_HAS_TEST_MP3
extern const uint8_t mp3pw_test_mp3_start[];
extern const uint8_t mp3pw_test_mp3_end[];
#endif
static const uint8_t *feed_data;      /* embedded test MP3 after a leading ID3v2 tag (key w only) */
static uint32_t feed_total;

/* Stream source = the ring (the player fills it). complete/total are set by the player's finish() under the link
   lock; read/release run in the UART software IRQ. */
static bool s_src_complete;
static uint32_t s_src_total;

static uint32_t src_read(void *ctx, uint32_t off, uint8_t *dst, uint32_t n)
{
    (void)ctx;
    return ring_read(&ring, off, dst, n);
}

static bool src_complete(void *ctx)
{
    (void)ctx;
    return s_src_complete;
}

static uint32_t src_total(void *ctx)
{
    (void)ctx;
    return s_src_total;
}

static void src_release(void *ctx, uint32_t off)
{
    (void)ctx;
    ring_release(&ring, off);
}

static const sh_source_t source = {src_read, src_complete, src_total, src_release, NULL};

/* Skips a leading ID3v2 tag (10-byte header, syncsafe size, optional 10-byte footer) */
static void feed_init(void)
{
#if MP3PW_HAS_TEST_MP3
    const uint8_t *p = mp3pw_test_mp3_start;
    uint32_t len = (uint32_t)(mp3pw_test_mp3_end - mp3pw_test_mp3_start);
    uint32_t skip = 0;
    if (len >= 10 && p[0] == 'I' && p[1] == 'D' && p[2] == '3') {
        skip = 10 + ((((uint32_t)p[6] & 0x7F) << 21) | (((uint32_t)p[7] & 0x7F) << 14) | (((uint32_t)p[8] & 0x7F) << 7) |
                     ((uint32_t)p[9] & 0x7F));
        if (p[5] & 0x10)
            skip += 10;
        if (skip > len)
            skip = len;
    }
    feed_data = p + skip;
    feed_total = len - skip;
#endif
}

/* ---- player stream over stream_host ---- */
#define CMD_WAIT_MS 350u      /* start()/pause(): wait for an answered command (V, S, Z) at most this long */
#define VOL_NONE 0xFFu

static uint8_t s_vol_want;              /* attenuation the player wants */
static uint8_t s_vol_sent = VOL_NONE;   /* last value queued to the device (VOL_NONE: unknown) */
static uint32_t s_vol_failures;         /* host.cmd_failures when s_vol_sent was queued */
static uint32_t s_kick_head;            /* ring head at the last link_uart_kick */

/* sh_play refuses while a command is pending or awaited: wait (bounded) for its answer */
static void wait_cmd_free(void)
{
    uint32_t t0 = to_ms_since_boot(get_absolute_time());
    while (((host.cmd_len && host.cmd[0] != 'X') || (host.await_code && host.await_code != 'X')) &&
           host.state != SH_NO_DEVICE && to_ms_since_boot(get_absolute_time()) - t0 < CMD_WAIT_MS) {
        link_uart_tick();
        sleep_us(500);
    }
}

/* New stream from ring offset 0. reset: the player's ring is empty, reset it again under the lock so no release of
   the old stream lands after it; the radio starts with the ring already prebuffered (reset false). */
static bool stream_begin(bool reset)
{
    wait_cmd_free();
    link_uart_lock();
    if (reset)
        ring_reset(&ring);
    s_src_complete = false;
    s_src_total = 0;
    bool ok = sh_play(&host);
    s_vol_sent = VOL_NONE;   /* the board may have been reset while idle: stream_glue_poll sends V right after the start */
    link_uart_unlock();
    link_uart_kick();
    s_kick_head = 0;
    return ok;
}

static bool st_start(void *ctx)
{
    (void)ctx;
    return stream_begin(true);
}

static void st_stop(void *ctx)
{
    (void)ctx;
    link_uart_lock();
    if ((host.cmd_len && host.cmd[0] == 'V') || host.await_code == 'V')
        s_vol_sent = VOL_NONE;   /* sh_stop drops the V: send it again */
    sh_stop(&host);      /* IDLE: the interrupt side reads/releases no more */
    ring_reset(&ring);
    s_src_complete = false;
    s_src_total = 0;
    link_uart_unlock();
    link_uart_kick();
    s_kick_head = 0;
}

static bool st_pause(void *ctx, bool on)
{
    (void)ctx;
    wait_cmd_free();     /* sh_pause refuses while V/S is pending or awaited */
    link_uart_lock();
    bool ok = sh_pause(&host, on);
    link_uart_unlock();
    link_uart_kick();
    return ok;
}

static void st_volume(void *ctx, uint8_t att_db)
{
    (void)ctx;
    s_vol_want = att_db;   /* queued by vol_poll when no command is pending */
}

static void st_finish(void *ctx)
{
    (void)ctx;
    link_uart_lock();
    s_src_total = ring_head(&ring);
    s_src_complete = true;
    link_uart_unlock();
    link_uart_kick();
}

static bool st_idle(void *ctx)
{
    (void)ctx;
    sh_state_t st = host.state;
    return st == SH_IDLE || st == SH_NO_DEVICE;
}

static uint32_t st_sent(void *ctx)
{
    (void)ctx;
    link_uart_lock();
    uint32_t v = host.sent_new * host.n;
    link_uart_unlock();
    return v;
}

static const pl_stream_t s_stream = {st_start, st_stop, st_pause, st_volume, st_finish, st_idle, st_sent, NULL};

/* ---- internet radio: same stream glue, the source is never complete ---- */
static radio_t s_radio;          /* ~1.8 KB */
static bool s_net_ok;            /* cyw43/lwIP initialised: radio may connect */

static bool rd_start(void *ctx)
{
    (void)ctx;
    return stream_begin(false);   /* the radio prebuffered the ring from offset 0 */
}

static const radio_out_t s_radio_out = {rd_start, st_stop, st_idle, NULL};

static int rd_play(void *ctx, const char *url)
{
    (void)ctx;
    if (!s_net_ok) {
        radio_set_error(&s_radio, "no network");
        return -3;
    }
    return radio_play(&s_radio, url, to_ms_since_boot(get_absolute_time()));
}

static void rd_stop(void *ctx)
{
    (void)ctx;
    radio_stop(&s_radio);
}

/* every live state owns the stream (also while resolving/connecting/retrying); idle and error do not */
static bool rd_active(void *ctx)
{
    (void)ctx;
    radio_state_t st = radio_state(&s_radio);
    return st != RADIO_IDLE && st != RADIO_ERROR;
}

static void rd_error(void *ctx, const char *msg)
{
    (void)ctx;
    radio_set_error(&s_radio, msg);
}

static const pl_radio_t s_pl_radio = {rd_play, rd_stop, rd_active, NULL, rd_error};

/* /api/status: "board":{"state":"<sh state>","fw":"<firmware id>|none"} */
static void board_json(json_out_t *j)
{
    char fw[sizeof host.fw];
    link_uart_lock();
    sh_state_t st = host.state;
    memcpy(fw, host.fw, sizeof fw);
    link_uart_unlock();
    fw[sizeof fw - 1] = 0;
    json_obj_begin(j, "board");
    json_str(j, "state", sh_state_name(st));
    json_str(j, "fw", st == SH_NO_DEVICE || fw[0] == 0 ? "none" : fw);
    json_obj_end(j);
}

/* Main loop: sends a changed volume (again after every start and after lost commands) once no command is pending; kicks TX when the
   player wrote new data into the ring */
static void stream_glue_poll(void)
{
    link_uart_lock();
    if (host.state == SH_NO_DEVICE || host.cmd_failures != s_vol_failures)
        s_vol_sent = VOL_NONE;   /* device lost it, or a command (maybe the V) was given up after its retries */
    if (s_vol_want != s_vol_sent && host.state != SH_NO_DEVICE && host.state != SH_STARTING && host.cmd_len == 0 &&
        host.await_code == 0 && sh_volume(&host, s_vol_want)) {
        s_vol_sent = s_vol_want;
        s_vol_failures = host.cmd_failures;
    }
    link_uart_unlock();
    uint32_t head = ring_head(&ring);
    if (head != s_kick_head) {
        s_kick_head = head;
        link_uart_kick();
    }
}

static void ack(const char *action, bool ok)
{
    if (ok)
        printf("mp3: %s -> ok\r\n", action);
    else
        printf("mp3: %s -> not possible (%s)\r\n", action, sh_state_name(host.state));
}

/* Diagnosis (key u): USB device state as seen by the firmware */
static void print_usb(void)
{
    uint32_t sof1 = usb_hw->sof_rd;
    sleep_ms(20);
    uint32_t sof2 = usb_hw->sof_rd;
    printf("usb: sie_ctrl %08lx sie_status %08lx main_ctrl %08lx pwr %08lx addr %lu sof %lu->%lu mounted %d "
           "suspended %d cdc %d\r\n",
           (unsigned long)usb_hw->sie_ctrl, (unsigned long)usb_hw->sie_status, (unsigned long)usb_hw->main_ctrl,
           (unsigned long)usb_hw->pwr, (unsigned long)(usb_hw->dev_addr_ctrl & 0x7Fu), (unsigned long)sof1,
           (unsigned long)sof2, tud_mounted(), tud_suspended(), stdio_usb_connected());
}

/* USB attach watchdog: after a picotool reboot (BOOTSEL -> application) the PC sometimes misses the attach: the
   pull-up is on, but no bus reset and no SOF ever arrive. Re-attaching (pull-up off for 100 ms) fixes it. At most
   USB_FIX_TRIES attempts, so a board without a USB cable stops toggling soon. Non-blocking, called from the loop. */
#define USB_FIX_FIRST_MS 3000u
#define USB_FIX_PERIOD_MS 5000u
#define USB_FIX_OFF_MS 100u
#define USB_FIX_TRIES 3
static uint32_t s_usb_fix_at = USB_FIX_FIRST_MS;
static uint8_t s_usb_fix_tries;
static bool s_usb_fix_off;

static void usb_attach_poll(uint32_t now)
{
    if ((int32_t)(now - s_usb_fix_at) < 0)
        return;
    if (s_usb_fix_off) {
        tud_connect();
        s_usb_fix_off = false;
        s_usb_fix_at = now + USB_FIX_PERIOD_MS;
        printf("usb: not attached by the host, re-attached (try %u)\r\n", s_usb_fix_tries);
        return;
    }
    if (s_usb_fix_tries >= USB_FIX_TRIES || (usb_hw->sie_status & USB_SIE_STATUS_CONNECTED_BITS)) {
        s_usb_fix_at = now + USB_FIX_PERIOD_MS;
        return;
    }
    s_usb_fix_tries++;
    tud_disconnect();
    s_usb_fix_off = true;
    s_usb_fix_at = now + USB_FIX_OFF_MS;
}

/* ---- NAND (W25N02KV on SPI0) + nandfs ---- */
static w25n_t s_nand;
static flash_dev_t s_dev;
static nfs_t s_fs;                    /* ~11 KB */
static int s_fs_rc = NFS_ERR_NOT_FORMATTED;   /* result of the last mount/format */
static uint8_t s_nbuf[2048];          /* bench / verify buffer */
static uint32_t s_format_deadline;    /* ms; 0 = not armed */

#define BENCH_PAGES W25N_PAGES_PER_BLOCK

static bool nand_present(void)
{
    return s_nand.init_result == W25N_INIT_OK;
}

static const char *init_text(w25n_init_t r)
{
    switch (r) {
    case W25N_INIT_OK: return "ok";
    case W25N_INIT_NO_CHIP: return "no chip";
    case W25N_INIT_TIMEOUT: return "timeout";
    case W25N_INIT_PROTECTED: return "protected";
    case W25N_INIT_CONFIG: return "config";
    }
    return "?";
}

static const char *fs_text(int rc)
{
    switch (rc) {
    case NFS_OK: return "ok";
    case NFS_ERR_NOT_FORMATTED: return "not formatted";
    case NFS_ERR_CORRUPT: return "corrupt";
    default: return "io";
    }
}

static bool fs_ready(void)
{
    return nand_present() && s_fs.mounted;
}

/* ---- player files over nandfs ---- */
static uint16_t pf_count(void *ctx)
{
    (void)ctx;
    return fs_ready() ? nfs_count(&s_fs) : 0u;
}

static uint16_t pf_slot_at(void *ctx, uint16_t pos)
{
    (void)ctx;
    return fs_ready() ? nfs_slot_at(&s_fs, pos) : PS_NO_FILE;   /* NFS_NONE == PS_NO_FILE */
}

static bool pf_info(void *ctx, uint16_t slot, uint8_t *group, uint32_t *size, uint32_t *name_crc, uint16_t *kbps,
                    uint32_t *dur_ms, bool *is_stream)
{
    (void)ctx;
    nfs_meta_t m;
    if (!fs_ready() || nfs_stat(&s_fs, slot, &m) != NFS_OK)
        return false;
    *group = m.group;
    *size = m.size;
    *name_crc = config_crc32((const uint8_t *)m.name, strlen(m.name));
    *kbps = m.kbps;
    *dur_ms = m.dur_ms;
    *is_stream = mp3up_is_playlist_name(m.name);
    return true;
}

static int32_t pf_read(void *ctx, uint16_t slot, uint32_t off, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    return fs_ready() ? nfs_read(&s_fs, slot, off, buf, len) : NFS_ERR_ARG;
}

static const pl_files_t s_files = {pf_count, pf_slot_at, pf_info, pf_read, NULL};
static player_t s_pl;

static uint32_t now_ms(void)
{
    return to_ms_since_boot(get_absolute_time());
}

/* After F / w: the file list changed outside the API */
static void files_changed(void)
{
    api_backend_files_changed();
    pl_files_changed(&s_pl, now_ms());
}

static unsigned long free_mb(void)
{
    return (unsigned long)(nfs_free_blocks(&s_fs) * (W25N_PAGE * W25N_PAGES_PER_BLOCK / 1024u) / 1024u);
}

static void nand_start(void)
{
    uint32_t hz = nand_spi_init(NAND_SPI_HZ);
    w25n_spi_t spi;
    nand_spi_transport(&spi);
    w25n_config_t c = {0, false, W25N_CMD_FAST_READ};
    w25n_init(&s_nand, &spi, &c);
    if (!nand_present()) {
        printf("nand: none (%s)\r\n", init_text(s_nand.init_result));
        return;
    }
    w25n_flash_dev(&s_nand, &s_dev);
    s_fs_rc = nfs_mount(&s_fs, &s_dev);
    printf("nand: %s id %02X %02X %02X, bad %lu, fs %s, files %u, free %lu MB (spi %lu Hz)\r\n",
           s_nand.model == W25N_02KV ? "W25N02KV" : "W25N01GV", s_nand.id[0], s_nand.id[1], s_nand.id[2],
           (unsigned long)s_nand.st.factory_bad, fs_text(s_fs_rc), s_fs.mounted ? nfs_count(&s_fs) : 0u,
           s_fs.mounted ? free_mb() : 0ul, (unsigned long)hz);
}

/* ---- FRAM (FM25V01 on SPI0, CS GP27) + position store ---- */
static bool s_fram_ok;
static ps_mem_t s_fram_mem;
static posstore_t s_ps;
static ps_state_t s_pstate;

static int null_mem_rw(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    (void)addr;
    (void)buf;
    (void)len;
    return -1;
}

static int null_mem_write(void *ctx, uint32_t addr, const uint8_t *buf, uint32_t len)
{
    (void)ctx;
    (void)addr;
    (void)buf;
    (void)len;
    return -1;
}

static const ps_mem_t s_null_mem = {null_mem_rw, null_mem_write, NULL};   /* no FRAM: saves fail (counted) */

static void print_id(const uint8_t id[9])
{
    for (int i = 0; i < 9; i++)
        printf("%s%02X", i ? " " : "", id[i]);
}

static void fram_start(void)
{
    uint8_t id[9];
    fram_spi_rdid(id);
    s_fram_ok = fram_spi_present();
    if (!s_fram_ok) {
        printf("fram: none (id ");
        print_id(id);
        printf(")\r\n");
        ps_defaults(&s_pstate);
        s_ps.mem = &s_null_mem;
        return;
    }
    fram_spi_mem(&s_fram_mem);
    bool loaded = ps_load(&s_ps, &s_fram_mem, &s_pstate);
    printf("fram: FM25V01 id ");
    print_id(id);
    if (loaded)
        printf(", state stored seq %lu", (unsigned long)s_ps.seq);
    else
        printf(", state defaults");
    printf(", group %u, vol %u dB, pos0 %lu\r\n", s_pstate.group, s_pstate.volume_att,
           (unsigned long)s_pstate.pos[0].pos);
}

/* Key f: FRAM info + bench in the test area 0x3F00-0x3FFF (original content is restored) */
static void fram_bench(void)
{
    if (!s_fram_ok) {
        printf("fram: none\r\n");
        return;
    }
    static uint8_t orig[256], pat[256], back[256];
    uint8_t id[9];
    fram_spi_rdid(id);
    uint8_t sr = fram_spi_rdsr();
    for (unsigned i = 0; i < sizeof pat; i++)
        pat[i] = (uint8_t)(i * 7u + 0x5Au);
    unsigned errors = 0;
    if (fram_spi_read(0x3F00u, orig, sizeof orig) != 0) {
        printf("fram: bench skipped (read failed)\r\n");
        return;
    }
    uint32_t t0 = time_us_32();
    if (fram_spi_write(0x3F00u, pat, sizeof pat) != 0)
        errors++;
    uint32_t tw = time_us_32() - t0;
    t0 = time_us_32();
    if (fram_spi_read(0x3F00u, back, sizeof back) != 0)
        errors++;
    uint32_t tr = time_us_32() - t0;
    for (unsigned i = 0; i < sizeof pat; i++)
        if (back[i] != pat[i])
            errors++;
    if (fram_spi_write(0x3F00u, orig, sizeof orig) != 0)
        errors++;
    printf("fram: id ");
    print_id(id);
    printf(" sr %02X, bench write %lu read %lu us 256 B, errors %u\r\n", sr, (unsigned long)tw, (unsigned long)tr,
           errors);
}

/* Key n: chip and file system info */
static void print_nand(void)
{
    if (!nand_present()) {
        printf("nand: none (%s)\r\n", init_text(s_nand.init_result));
        return;
    }
    const w25n_stats_t *st = &s_nand.st;
    printf("nand: jedec %02X %02X %02X sr1 %02X sr2 %02X sr3 %02X init %s, blocks %lu, factory bad %lu\r\n",
           s_nand.id[0], s_nand.id[1], s_nand.id[2], w25n_read_sr(&s_nand, W25N_SR1), w25n_read_sr(&s_nand, W25N_SR2),
           w25n_read_sr(&s_nand, W25N_SR3), init_text(s_nand.init_result), (unsigned long)s_nand.num_blocks,
           (unsigned long)st->factory_bad);
    printf("nand: ecc corrected %lu refresh %lu failed %lu, prog fails %lu, erase fails %lu, timeouts %lu\r\n",
           (unsigned long)st->ecc_corrected, (unsigned long)st->ecc_refresh, (unsigned long)st->ecc_failed,
           (unsigned long)st->prog_fails, (unsigned long)st->erase_fails, (unsigned long)st->timeouts);
    printf("nand: fs %s, files %u, free %lu MB (%lu blocks)\r\n", fs_text(s_fs_rc), s_fs.mounted ? nfs_count(&s_fs) : 0u,
           s_fs.mounted ? free_mb() : 0ul, s_fs.mounted ? (unsigned long)nfs_free_blocks(&s_fs) : 0ul);
}

/* NAND work blocks the main loop: only with the stream standing and the radio off */
static bool stream_idle(void)
{
    return (host.state == SH_IDLE || host.state == SH_NO_DEVICE) && !rd_active(NULL);
}

/* Key b: erase / program / read the bench block (the chip's last block, outside the file system) at three clocks */
static void nand_bench(void)
{
    static const uint32_t speeds[] = {20800000u, 31250000u, 62500000u};
    if (!nand_present()) {
        printf("bench: no nand\r\n");
        return;
    }
    if (!stream_idle()) {
        printf("bench: stop playback first\r\n");
        return;
    }
    uint32_t block = s_nand.num_blocks - 1u;
    uint32_t page0 = block * W25N_PAGES_PER_BLOCK;
    if (w25n_is_bad(&s_nand, block)) {
        printf("bench: block %lu is bad\r\n", (unsigned long)block);
        return;
    }
    for (unsigned k = 0; k < sizeof speeds / sizeof speeds[0]; k++) {
        uint32_t hz = nand_spi_set_hz(speeds[k]);
        uint32_t ecc0 = s_nand.st.ecc_corrected + s_nand.st.ecc_refresh;
        unsigned errors = 0;
        uint32_t t0 = time_us_32();
        int rc = w25n_erase(&s_nand, block);
        uint32_t t_erase = time_us_32() - t0;
        if (rc != 0) {
            printf("bench: %lu Hz erase failed (%d)\r\n", (unsigned long)hz, rc);
            continue;
        }
        uint32_t t_prog = 0;
        for (uint32_t i = 0; i < BENCH_PAGES; i++) {
            for (uint32_t j = 0; j < W25N_PAGE; j++)
                s_nbuf[j] = (uint8_t)(i * 31u + j * 7u);
            t0 = time_us_32();
            rc = w25n_program(&s_nand, page0 + i, s_nbuf);
            t_prog += time_us_32() - t0;
            if (rc != 0)
                errors++;
        }
        uint32_t t_read = 0;
        for (uint32_t i = 0; i < BENCH_PAGES; i++) {
            t0 = time_us_32();
            rc = w25n_read(&s_nand, page0 + i, 0, s_nbuf, W25N_PAGE);
            t_read += time_us_32() - t0;
            if (rc != 0)
                errors++;
            for (uint32_t j = 0; j < W25N_PAGE; j++)
                if (s_nbuf[j] != (uint8_t)(i * 31u + j * 7u))
                    errors++;
        }
        const unsigned long kb = BENCH_PAGES * W25N_PAGE / 1024u;
        printf("bench: %lu Hz erase %lu ms prog %lu KB/s read %lu KB/s errors %u ecc %lu\r\n", (unsigned long)hz,
               (unsigned long)(t_erase / 1000u), t_prog ? (unsigned long)((uint64_t)kb * 1000000u / t_prog) : 0ul,
               t_read ? (unsigned long)((uint64_t)kb * 1000000u / t_read) : 0ul, errors,
               (unsigned long)(s_nand.st.ecc_corrected + s_nand.st.ecc_refresh - ecc0));
    }
    nand_spi_set_hz(NAND_SPI_HZ);
}

/* Key F (twice within 3 s): format */
static void nand_format_key(uint32_t now)
{
    if (!nand_present()) {
        printf("nand: none\r\n");
        return;
    }
    if (!stream_idle()) {
        printf("nand: stop playback first\r\n");
        return;
    }
    if (s_fs.mounted && s_fs.w_open) {
        printf("nand: upload running\r\n");
        return;
    }
    if (s_format_deadline == 0 || (int32_t)(now - s_format_deadline) >= 0) {
        s_format_deadline = now + 3000u;
        if (s_format_deadline == 0)
            s_format_deadline = 1;
        printf("nand: press F again within 3 s to format\r\n");
        return;
    }
    s_format_deadline = 0;
    uint32_t t0 = to_ms_since_boot(get_absolute_time());
    s_fs_rc = nfs_format(&s_fs, &s_dev);
    printf("nand: format -> %s (%d) in %lu ms, free %lu MB\r\n", fs_text(s_fs_rc), s_fs_rc,
           (unsigned long)(to_ms_since_boot(get_absolute_time()) - t0), s_fs.mounted ? free_mb() : 0ul);
    files_changed();
}

/* Key w: write the embedded test MP3 as test.mp3 (group 1), read it back and compare */
static void nand_write_test(void)
{
    if (!fs_ready()) {
        printf("nand: no file system (format with F)\r\n");
        return;
    }
    if (!stream_idle()) {
        printf("nand: stop playback first\r\n");
        return;
    }
    if (feed_total == 0) {
        printf("nand: no test mp3 built in\r\n");
        return;
    }
    if (s_fs.w_open) {
        printf("nand: upload in progress\r\n");
        return;
    }
    uint16_t old = nfs_find(&s_fs, "test.mp3");
    if (old != NFS_NONE) {
        int drc = nfs_delete(&s_fs, old);
        files_changed();
        if (drc != NFS_OK) {
            printf("nand: delete old test.mp3 failed (%d)\r\n", drc);
            return;
        }
    }
    uint32_t t0 = to_ms_since_boot(get_absolute_time());
    int rc = nfs_create(&s_fs, "test.mp3", 1);
    if (rc != NFS_OK) {   /* no writer of ours open: never nfs_abort here (it would kill another writer) */
        printf("nand: create failed (%d)\r\n", rc);
        return;
    }
    for (uint32_t off = 0; rc == NFS_OK && off < feed_total;) {
        uint32_t n = feed_total - off;
        if (n > 4096u)
            n = 4096u;
        rc = nfs_write(&s_fs, feed_data + off, n);
        off += n;
    }
    if (rc != NFS_OK) {
        nfs_abort(&s_fs);
        printf("nand: write failed (%d)\r\n", rc);
        return;
    }
    rc = nfs_close(&s_fs, NULL);
    uint32_t ms = to_ms_since_boot(get_absolute_time()) - t0;
    if (rc != NFS_OK) {
        nfs_abort(&s_fs);   /* a failed close can leave the writer open */
        printf("nand: close failed (%d)\r\n", rc);
        return;
    }
    files_changed();
    uint16_t slot = nfs_find(&s_fs, "test.mp3");
    uint32_t diff = 0;
    if (slot == NFS_NONE) {
        printf("nand: test.mp3 not found after close\r\n");
        return;
    }
    for (uint32_t off = 0; off < feed_total; off += sizeof s_nbuf) {
        uint32_t n = feed_total - off;
        if (n > sizeof s_nbuf)
            n = sizeof s_nbuf;
        int32_t got = nfs_read(&s_fs, slot, off, s_nbuf, n);
        if (got < 0 || (uint32_t)got != n) {
            diff += n;
            continue;
        }
        for (uint32_t j = 0; j < n; j++)
            if (s_nbuf[j] != feed_data[off + j])
                diff++;
    }
    printf("nand: test.mp3 %lu bytes written in %lu ms (%lu KB/s), verify ", (unsigned long)feed_total,
           (unsigned long)ms, ms ? (unsigned long)((uint64_t)feed_total * 1000u / 1024u / ms) : 0ul);
    if (diff)
        printf("%lu bytes differ\r\n", (unsigned long)diff);
    else
        printf("ok\r\n");
}

/* Key l: list by list position */
static void nand_list(void)
{
    if (!fs_ready()) {
        printf("nand: no file system\r\n");
        return;
    }
    uint16_t n = nfs_count(&s_fs);
    printf("nand: %u files\r\n", n);
    for (uint16_t pos = 0; pos < n; pos++) {
        uint16_t slot = nfs_slot_at(&s_fs, pos);
        nfs_meta_t m;
        if (slot == NFS_NONE || nfs_stat(&s_fs, slot, &m) != NFS_OK)
            continue;
        printf("%u %u %u %lu %s\r\n", pos, slot, m.group, (unsigned long)m.size, m.name);
    }
}

static bool s_status_wait;
static uint32_t s_status_deadline;

/* Position of the current file in its group's list (1-based, 0 = none) and the group's file count */
static void group_place(uint16_t *pos, uint16_t *count)
{
    *pos = *count = 0;
    uint16_t n = pf_count(NULL);
    for (uint16_t i = 0; i < n; i++) {
        uint16_t slot = nfs_slot_at(&s_fs, i);
        nfs_meta_t m;
        if (slot == NFS_NONE || nfs_stat(&s_fs, slot, &m) != NFS_OK)
            continue;
        if (s_pl.st.group != 0 && m.group != s_pl.st.group)
            continue;
        (*count)++;
        if (slot == s_pl.slot)
            *pos = *count;
    }
}

/* "pl <state> g<group> <pos>/<count> <mm:ss>/<mm:ss> <name>" (name cut to 24 bytes) */
static void player_text(char *out, size_t size)
{
    uint16_t pos, count;
    group_place(&pos, &count);
    char name[25] = "-";
    nfs_meta_t m;
    if (s_pl.slot != PS_NO_FILE && fs_ready() && nfs_stat(&s_fs, s_pl.slot, &m) == NFS_OK) {
        size_t l = strnlen(m.name, sizeof name - 1);
        memcpy(name, m.name, l);
        name[l] = 0;
    }
    uint32_t t = pl_time_ms(&s_pl) / 1000u, d = s_pl.dur_ms / 1000u;
    snprintf(out, size, "pl %s g%u %u/%u %02lu:%02lu/%02lu:%02lu %s", pl_state_name(s_pl.state), s_pl.st.group, pos,
             count, (unsigned long)(t / 60u), (unsigned long)(t % 60u), (unsigned long)(d / 60u),
             (unsigned long)(d % 60u), name);
}

static void player_ack(const char *action)
{
    char t[96];
    player_text(t, sizeof t);
    printf("%s -> %s\r\n", action, t);
}

static void mp3_key(int ch)
{
    bool ok;
    uint32_t now = now_ms();
    switch (ch) {
    case 'p':
        pl_play(&s_pl, now);
        player_ack("play");
        break;
    case 'z':
        pl_pause(&s_pl, now);
        player_ack("pause");
        break;
    case 's':
        pl_stop(&s_pl, now);
        player_ack("stop");
        break;
    case '.':
    case ',':
        pl_skip(&s_pl, ch == '.' ? 1 : -1, now);
        player_ack(ch == '.' ? "next" : "prev");
        break;
    case '>':
    case '<':
        pl_seek(&s_pl, ch == '>' ? 30 : -30, now);
        player_ack(ch == '>' ? "+30 s" : "-30 s");
        break;
    case '+':
    case '-': {
        int v = s_pl.st.volume_att + (ch == '+' ? -3 : 3);   /* attenuation in dB: + = louder */
        if (v < 0)
            v = 0;
        if (v > 60)
            v = 60;
        pl_set_volume(&s_pl, (uint8_t)v, now);
        printf("volume %d dB att\r\n", v);
        break;
    }
    case 'g':
        pl_set_group(&s_pl, (uint8_t)((s_pl.st.group + 1u) % PS_GROUPS), now);
        player_ack("group");
        break;
    case 'i':
        link_uart_lock();
        ok = sh_query_status(&host);
        link_uart_unlock();
        link_uart_kick();
        ack("status", ok);
        if (ok) {
            s_status_wait = true;
            s_status_deadline = to_ms_since_boot(get_absolute_time()) + 1000;
        }
        break;
    case 'u':
        print_usb();
        break;
    case 'n':
        print_nand();
        break;
    case 'b':
        nand_bench();
        break;
    case 'F':
        nand_format_key(to_ms_since_boot(get_absolute_time()));
        break;
    case 'w':
        nand_write_test();
        break;
    case 'l':
        nand_list();
        break;
    case 'f':
        fram_bench();
        break;
    default:
        break;
    }
}

/* Prints the S answer once the command is no longer pending */
static void status_poll(uint32_t now)
{
    if (!s_status_wait)
        return;
    link_uart_lock();
    bool pending = host.cmd_len || host.await_code;
    uint8_t len = host.status_len;
    uint8_t res = host.last_result;
    uint8_t data[sizeof host.status];
    memcpy(data, host.status, sizeof data);
    link_uart_unlock();
    if (pending && (int32_t)(now - s_status_deadline) < 0)
        return;
    s_status_wait = false;
    if (pending) {
        printf("mp3: status answer missing\r\n");
        return;
    }
    printf("mp3: S result %u data", res);
    for (uint8_t i = 0; i < len; i++)
        printf(" %02X", data[i]);
    printf("\r\n");
}

/* Setup X: stop the stream and wait for it to stand before the program flash is written */
static void stop_for_flash(void)
{
    pl_stop(&s_pl, now_ms());   /* saves the position */
    link_uart_lock();
    sh_stop(&host);
    link_uart_unlock();
    link_uart_kick();
    uint32_t t0 = to_ms_since_boot(get_absolute_time());
    while ((host.cmd_len || host.await_code || host.x_outstanding) && to_ms_since_boot(get_absolute_time()) - t0 < 300) {
        link_uart_tick();
        sleep_ms(2);
    }
    link_uart_tick();
    link_uart_wait_tx_idle();
}


static void fill_view(api_view_t *v)
{
    v->cfg = &cfg;
    v->net = wifi_conn();
    v->serial = s_serial;
    v->uptime_s = (uint32_t)(time_us_64() / 1000000u);
    wifi_ip(v->ip);
    v->rssi = wifi_rssi();
}

static void print_status(void)
{
    char st[40], ip[16];
    uint8_t a[4];
    wifi_ip(a);
    config_ip_text(a, ip);
    wifi_state_text(st, sizeof st);
    printf("mp3pw " MP3PW_VERSION " alive %lu s, wifi %s, ip %s, rssi %ld, host %s", (unsigned long)(time_us_64() / 1000000u),
           st, ip, (long)wifi_rssi(), cfg.hostname);
    char pt[96];
    player_text(pt, sizeof pt);
    printf(" %s", pt);
    if (s_pl.station) {   /* title cut to 24 bytes at a UTF-8 character boundary */
        const char *title = radio_title(&s_radio);
        size_t l = strnlen(title, 25);
        if (l > 24) {
            l = 24;
            while (l > 0 && ((uint8_t)title[l] & 0xC0u) == 0x80u)
                l--;
        }
        printf(" radio %s \"%.*s\" held %lu", radio_state_name(radio_state(&s_radio)), (int)l, title,
               (unsigned long)radio_net_held());   /* bytes held back in lwIP pbufs (pool pressure) */
    }
    printf(" dev %s sent %lu KB resent %lu ring %lu KB wait %lu rxerr %lu",
           host.state == SH_NO_DEVICE || host.fw[0] == 0 ? "none" : host.fw,
           (unsigned long)((uint64_t)host.sent_new * host.n / 1024u), (unsigned long)host.resent,
           (unsigned long)((ring_head(&ring) - ring_tail(&ring)) / 1024u), (unsigned long)host.underrun_waits,
           (unsigned long)link_uart_rx_errors());
    if (!nand_present())
        printf(" nand none");
    else if (!s_fs.mounted)
        printf(" nand no-fs");
    else
        printf(" nand %uf %luMB", nfs_count(&s_fs), free_mb());
    printf(" fram %s\r\n", s_fram_ok ? "ok" : "none");
}

static mp3pw_led_mode_t led_mode(bool in_setup, uint8_t *code)
{
    *code = 0;
    if (in_setup)
        return MP3PW_LED_ON;
    if (s_pl.state == PL_PLAYING)
        return MP3PW_LED_ON;
    return wifi_conn()->state == NET_ST_CONNECTED ? MP3PW_LED_HEARTBEAT : MP3PW_LED_OFF;
}

/* Firmware: console on UART0 + USB-CDC, ESC = setup, WiFi + mDNS + HTTP, UART1 link to the MP3 board,
   W25N NAND + nandfs, FRAM position store, plus the player (keys p z s . , > < + - g), the HTTP API with uploads
   straight to the NAND (api_backend) and internet radio for station files (.m3u/.m3u8/.pls, radio + radio_net). */
int main(void)
{
    stdio_init_all();

    pico_get_unique_board_id_string(s_serial, sizeof s_serial);

    int rc = cyw43_arch_init();
    sleep_ms(1500); /* give the host time to open the CDC port */

    feed_init();
    ring_init(&ring, ring_mem, RING_SIZE);
    sh_init(&host, &source, to_ms_since_boot(get_absolute_time()));
    link_uart_start(&host);
    printf("mp3pw uart1 921600 -> actual %lu baud, test mp3 %lu bytes\r\n", (unsigned long)link_uart_baud(),
           (unsigned long)feed_total);

    nand_start();
    fram_start();
    radio_net_t rnet;
    radio_net_bind(&s_radio, &rnet);
    radio_init(&s_radio, &rnet, &s_radio_out, &ring);
    s_net_ok = rc == 0;
    pl_init(&s_pl, &s_files, &s_stream, &s_pl_radio, &s_ps, &s_pstate, &ring, now_ms());
    player_ack("player");
    const api_backend_t *backend = api_backend_init(&s_fs, &s_pl, &s_radio, fs_ready, board_json, display_activity);
    display_start(&s_pl, &s_radio, &s_fs, fs_ready, now_ms());

    bool stored = flash_cfg_load(&cfg);
    printf("mp3pw " MP3PW_VERSION " start, board pico_w, serial %s, config %s\r\n", s_serial, stored ? "stored" : "defaults");
    if (rc == 0) {
        wifi_start(&cfg);
        http_server_start(fill_view, backend);
    }

    bool led = false;
    bool in_setup = false;
    setup_t setup;
    line_edit_t edit;
    char answer[512];
    uint32_t next_status = to_ms_since_boot(get_absolute_time()) + STATUS_PERIOD_MS;
    uint32_t next_tick = 0;

    for (;;) {
        uint32_t now = to_ms_since_boot(get_absolute_time());
        if (rc == 0)
            radio_net_poll(now);   /* re-offers held stream data whenever the ring has room again */
        radio_poll(&s_radio, now);
        pl_poll(&s_pl, now);
        display_poll(now);
        stream_glue_poll();
        usb_attach_poll(now);
        if ((int32_t)(now - next_tick) >= 0) {
            next_tick = now + TICK_PERIOD_MS;
            link_uart_tick();
        }
        status_poll(now);
        if (rc == 0) {
            cyw43_arch_poll();
            wifi_task(now);
            uint8_t code;
            mp3pw_led_mode_t mode = led_mode(in_setup, &code);
            bool want = led_pattern_level(mode, code, now);
            if (want != led) {
                cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, want);
                led = want;
            }
        }

        if (!in_setup && (int32_t)(now - next_status) >= 0) {
            next_status += STATUS_PERIOD_MS;
            if (rc == 0)
                print_status();
            else
                printf("cyw43 init failed (%d)\r\n", rc);
        }

        int ch;
        while ((ch = getchar_timeout_us(0)) >= 0) {
            if (!in_setup) {
                if (ch == ESC) {
                    in_setup = true;
                    wifi_set_quiet(true);
                    setup_begin(&setup, &cfg);
                    line_edit_reset(&edit);
                    fputs("\r\nSetup - ? = help\r\n> ", stdout);
                    fflush(stdout);
                } else {
                    mp3_key(ch);
                }
                continue;
            }
            switch (line_edit_feed(&edit, ch)) {
            case LINE_ECHO:
                putchar(ch);
                break;
            case LINE_ERASE:
                fputs("\b \b", stdout);
                break;
            case LINE_DONE: {
                fputs("\r\n", stdout);
                setup_result_t r = setup_line(&setup, edit.buf, answer, sizeof answer);
                fputs(answer, stdout);
                if (r == SETUP_QUIT) {
                    in_setup = false;
                    wifi_set_quiet(false);
                    next_status = to_ms_since_boot(get_absolute_time()) + STATUS_PERIOD_MS;
                } else if (r == SETUP_SAVE) {
                    stop_for_flash();
                    if (flash_cfg_save(&setup.cfg)) {
                        stdio_flush();
                        sleep_ms(100);
                        watchdog_reboot(0, 0, 0);
                        for (;;)
                            tight_loop_contents();
                    }
                    fputs("Error: saving failed\r\n> ", stdout);
                } else {
                    fputs("> ", stdout);
                }
                break;
            }
            default:
                break;
            }
            fflush(stdout);
        }
        if (rc == 0)
            cyw43_arch_wait_for_work_until(make_timeout_time_ms(5));
        else
            sleep_ms(5);
    }
}
