#include "mp3pw/display.h"

#include <stdio.h>
#include <string.h>

#include "mp3pw/disp.h"
#include "mp3pw/oled.h"
#include "mp3pw/wifi.h"
#include "pico/stdlib.h"

#define DISPLAY_PERIOD_MS 100u

static struct {
    player_t *pl;
    const radio_t *radio;
    nfs_t *fs;
    bool (*fs_ready)(void);
    disp_t d;
    disp_model_t m;
    uint32_t next_ms;
    bool activity;
    bool panel_on;        /* last power command sent */
    /* nfs_stat and the group walk read the NAND: done only when the file, the group or the file count changed or
       after an operation (rename, move), not on every poll */
    bool refresh;
    uint16_t cache_slot;
    uint8_t cache_group;
    uint16_t cache_files;
    bool cache_ok;
    char cache_name[40];
    int32_t index, count;
} s;

static void model(void)
{
    disp_model_t *m = &s.m;
    memset(m, 0, sizeof *m);
    snprintf(m->version, sizeof m->version, "%s", MP3PW_VERSION);
    uint8_t ip[4];
    wifi_ip(ip);
    m->wifi_up = ip[0] != 0 || ip[1] != 0 || ip[2] != 0 || ip[3] != 0;
    if (m->wifi_up)
        snprintf(m->ip, sizeof m->ip, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    else
        wifi_state_text(m->wifi_text, sizeof m->wifi_text);

    player_t *pl = s.pl;
    uint8_t g = pl->st.group;
    m->group_id = g;
    if (g > 0 && g < PS_GROUPS)
        snprintf(m->group, sizeof m->group, "%s", pl->st.name[g]);
    m->state = pl->state == PL_PLAYING ? DISP_PLAYING : pl->state == PL_PAUSED ? DISP_PAUSED : DISP_STOPPED;
    m->volume_att = pl->st.volume_att;
    if (!s.fs_ready() || pl->slot == PS_NO_FILE)
        return;
    uint16_t files = nfs_count(s.fs);
    if (s.refresh || pl->slot != s.cache_slot || g != s.cache_group || files != s.cache_files) {
        s.refresh = false;
        s.cache_slot = pl->slot;
        s.cache_group = g;
        s.cache_files = files;
        nfs_meta_t meta;
        s.cache_ok = nfs_stat(s.fs, pl->slot, &meta) == NFS_OK;
        snprintf(s.cache_name, sizeof s.cache_name, "%s", s.cache_ok ? meta.name : "");
        s.index = pl_group_place(pl, &s.count);
    }
    m->have_file = s.cache_ok;
    if (!m->have_file)
        return;
    snprintf(m->name, sizeof m->name, "%s", s.cache_name);
    m->index = s.index;
    m->count = s.count;
    m->station = pl->station;
    if (m->station) {
        snprintf(m->radio_state, sizeof m->radio_state, "%s", radio_state_name(radio_state(s.radio)));
        snprintf(m->title, sizeof m->title, "%s", radio_title(s.radio));
        snprintf(m->radio_error, sizeof m->radio_error, "%s", radio_error(s.radio));
        m->buffer_kb = radio_buffered(s.radio) / 1024u;
    } else {
        m->time_ms = pl_time_ms(pl);
        m->dur_ms = pl->dur_ms;
    }
}

void display_start(player_t *pl, const radio_t *radio, nfs_t *fs, bool (*fs_ready)(void), uint32_t now_ms)
{
    s.pl = pl;
    s.radio = radio;
    s.fs = fs;
    s.fs_ready = fs_ready;
    s.cache_slot = PS_NO_FILE;
    s.index = -1;
    oled_start();
    disp_init(&s.d, now_ms);
    s.next_ms = now_ms;
}

void display_activity(void)
{
    s.activity = true;
}

void display_poll(uint32_t now_ms)
{
    if ((int32_t)(now_ms - s.next_ms) < 0)
        return;
    s.next_ms = now_ms + DISPLAY_PERIOD_MS;
    if (s.activity) {
        s.activity = false;
        s.refresh = true;
        disp_wake(&s.d, now_ms);
    }
    model();
    if (!disp_update(&s.d, &s.m, now_ms))
        return;
    if (s.d.on)
        oled_frame(s.d.fb);   /* frame first: the panel shows no stale picture when it comes on */
    if (s.d.on != s.panel_on) {
        oled_power(s.d.on);
        s.panel_on = s.d.on;
    }
}
