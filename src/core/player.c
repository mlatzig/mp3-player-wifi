#include "mp3pw/player.h"

#include "mp3pw/mp3scan.h"
#include "mp3pw/radio_proto.h"

/* ---- file list helpers ---- */

static bool file_info(const player_t *p, uint16_t slot, uint8_t *group, uint32_t *size, uint32_t *crc,
                      uint16_t *kbps, uint32_t *dur, bool *is_stream)
{
    return slot != PS_NO_FILE && p->files->info(p->files->ctx, slot, group, size, crc, kbps, dur, is_stream);
}

static bool in_group(uint8_t file_group, uint8_t g)
{
    return g == 0 || file_group == g;
}

/* Slot at index idx of group g's list (PS_NO_FILE if none); *n = number of files in the group if n != NULL */
static uint16_t group_slot(const player_t *p, uint8_t g, int32_t idx, int32_t *n)
{
    uint16_t found = PS_NO_FILE;
    int32_t k = 0;
    uint16_t cnt = p->files->count(p->files->ctx);
    for (uint16_t i = 0; i < cnt; i++) {
        uint16_t s = p->files->slot_at(p->files->ctx, i);
        uint8_t fg;
        uint32_t size, crc, dur;
        uint16_t kbps;
        bool st;
        if (!file_info(p, s, &fg, &size, &crc, &kbps, &dur, &st) || !in_group(fg, g))
            continue;
        if (k == idx)
            found = s;
        k++;
    }
    if (n)
        *n = k;
    return found;
}

/* Index of slot in group g's list, -1 if not in it */
static int32_t group_index(const player_t *p, uint8_t g, uint16_t slot)
{
    int32_t k = 0;
    uint16_t cnt = p->files->count(p->files->ctx);
    for (uint16_t i = 0; i < cnt; i++) {
        uint16_t s = p->files->slot_at(p->files->ctx, i);
        uint8_t fg;
        uint32_t size, crc, dur;
        uint16_t kbps;
        bool st;
        if (!file_info(p, s, &fg, &size, &crc, &kbps, &dur, &st) || !in_group(fg, g))
            continue;
        if (s == slot)
            return k;
        k++;
    }
    return -1;
}

/* Makes slot the current file of the current group at position pos (PS_NO_FILE = none) */
static void set_file(player_t *p, uint16_t slot, uint32_t pos)
{
    ps_pos_t *pp = &p->st.pos[p->st.group];
    uint8_t g;
    uint32_t crc;
    uint16_t kbps;
    if (!file_info(p, slot, &g, &p->size, &crc, &kbps, &p->dur_ms, &p->station)) {
        p->station = false;
        p->slot = PS_NO_FILE;
        p->cur_idx = -1;
        p->size = p->dur_ms = 0;
        p->kbps = 0;
        pp->slot = PS_NO_FILE;
        pp->name_crc = 0;
        pp->pos = 0;
        return;
    }
    p->slot = slot;
    p->cur_idx = group_index(p, p->st.group, slot);
    p->kbps = p->dur_ms > 0 ? (uint16_t)((uint64_t)p->size * 8u / p->dur_ms) : kbps;
    pp->slot = slot;
    pp->name_crc = crc;
    pp->pos = pos < p->size && !p->station ? pos : 0;
}

/* Remembered place of the current group if still valid, else its first file at 0 */
static void restore_place(player_t *p)
{
    const ps_pos_t *pp = &p->st.pos[p->st.group];
    uint8_t g;
    uint32_t size, crc, dur;
    uint16_t kbps;
    bool st;
    if (file_info(p, pp->slot, &g, &size, &crc, &kbps, &dur, &st) && in_group(g, p->st.group) &&
        crc == pp->name_crc)
        set_file(p, pp->slot, pp->pos);
    else
        set_file(p, group_slot(p, p->st.group, 0, NULL), 0);
}

/* ---- ring and stream ---- */

/* Last frame start <= x found in one page ending just after x; x itself if none */
static uint32_t frame_floor(player_t *p, uint32_t x)
{
    if (x == 0)
        return 0;
    uint32_t start = x > PL_PAGE - 4 ? x - (PL_PAGE - 4) : 0;
    uint32_t len = p->size - start < PL_PAGE ? p->size - start : PL_PAGE;
    int32_t r = p->files->read(p->files->ctx, p->slot, start, p->buf, len);
    uint32_t n = r < 0 ? len : (uint32_t)r;
    if (r < 0)
        p->read_errors++;
    int32_t o = mp3_find_frame(p->buf, n);
    if (o < 0 || start + (uint32_t)o > x)
        return x;
    uint32_t at = (uint32_t)o;
    for (;;) {
        mp3_hdr_t h, nh;
        mp3_parse(p->buf + at, &h);
        uint32_t nx = at + h.frame_len;
        if (start + nx > x || nx + 4 > n || !mp3_parse(p->buf + nx, &nh))
            break;
        at = nx;
    }
    return start + at;
}

static void refill(player_t *p)
{
    while (p->fill < p->size && ring_free(p->ring) >= PL_PAGE) {
        uint32_t len = p->size - p->fill < PL_PAGE ? p->size - p->fill : PL_PAGE;
        int32_t r = p->files->read(p->files->ctx, p->slot, p->fill, p->buf, len);
        uint32_t n = len;
        if (r < 0)
            p->read_errors++;   /* ECC error: use the data anyway */
        else
            n = (uint32_t)r < len ? (uint32_t)r : len;
        if (n == 0)
            break;
        ring_write(p->ring, p->buf, n);
        p->fill += n;
        if (p->fill == p->size)
            p->stream->finish(p->stream->ctx);
    }
}

static bool stream_live(const player_t *p)
{
    return p->state == PL_PLAYING || p->stream_paused;
}

/* Stops the current file's stream, for a station the radio */
static void stream_stop(player_t *p)
{
    if (p->station) {
        if (p->state == PL_PLAYING && p->radio)
            p->radio->stop(p->radio->ctx);
    } else if (stream_live(p)) {
        p->stream->stop(p->stream->ctx);
    }
    p->stream_paused = false;
}

/* New stream of the current file from the frame boundary <= x; state PLAYING. A refused start keeps the state and
 * position, except a restart from PLAYING (skip/seek/next file), which becomes PAUSED at the new place. */
static bool start_at(player_t *p, uint32_t x)
{
    ring_reset(p->ring);
    p->base = frame_floor(p, x);
    p->fill = p->base;
    p->stream_paused = false;
    p->stream->volume(p->stream->ctx, p->st.volume_att);
    if (!p->stream->start(p->stream->ctx)) {
        if (p->state == PL_PLAYING) {
            p->st.pos[p->st.group].pos = p->base;
            p->state = PL_PAUSED;
        }
        return false;
    }
    p->state = PL_PLAYING;
    refill(p);
    return true;
}

/* Station file: URL from the file's first PL_PAGE bytes (m3u rules, else pls) to the radio; PLAYING if it took it,
 * else PAUSED */
static bool station_start(player_t *p)
{
    char url[PL_URL_MAX];
    bool ok = false;
    p->base = p->fill = 0;
    p->stream_paused = false;
    if (p->radio) {
        uint32_t len = p->size < PL_PAGE ? p->size : PL_PAGE;
        int32_t r = p->files->read(p->files->ctx, p->slot, 0, p->buf, len);
        uint32_t n = len;
        if (r < 0)
            p->read_errors++;
        else
            n = (uint32_t)r < len ? (uint32_t)r : len;
        const char *body = (const char *)p->buf;
        ok = rp_playlist_url(body, n, false, url, sizeof url) || rp_playlist_url(body, n, true, url, sizeof url);
        if (ok) {
            p->stream->volume(p->stream->ctx, p->st.volume_att);
            ok = p->radio->play(p->radio->ctx, url) == 0;
        } else if (p->radio->error != NULL && (rp_playlist_url_len(body, n, false) >= sizeof url ||
                                               rp_playlist_url_len(body, n, true) >= sizeof url)) {
            p->radio->error(p->radio->ctx, "url too long");
        }
    }
    p->state = ok ? PL_PLAYING : PL_PAUSED;
    return ok;
}

/* start_at for a file, station_start for a station */
static bool start_current(player_t *p, uint32_t x)
{
    return p->station ? station_start(p) : start_at(p, x);
}

static uint32_t live_pos(const player_t *p)
{
    uint32_t sent = p->stream->sent(p->stream->ctx);
    uint32_t have = p->fill - p->base;
    return p->base + (sent < have ? sent : have);
}

/* Remembers the live position of a running stream */
static void note_pos(player_t *p)
{
    if (p->state == PL_PLAYING && p->slot != PS_NO_FILE && !p->station)
        p->st.pos[p->st.group].pos = live_pos(p);
}

/* ---- saving ---- */

static void try_save(player_t *p, uint32_t now_ms)
{
    if (!p->save_pending)
        return;
    if (p->state == PL_PLAYING && !p->station && p->fill < p->size &&
        ring_head(p->ring) - ring_tail(p->ring) < PL_RING_LOW)
        return;   /* the ring needs the time: next pass */
    note_pos(p);
    ps_save(p->ps, &p->st);
    p->last_save_ms = now_ms;
    p->save_pending = false;
}

static void save(player_t *p, uint32_t now_ms)
{
    p->save_pending = true;
    try_save(p, now_ms);
}

/* ---- file end ---- */

/* Next file of the group from 0 (playing on if playing); after the last one STOPPED at the first file */
static void next_file(player_t *p, uint32_t now_ms)
{
    int32_t n;
    int32_t idx = group_index(p, p->st.group, p->slot);
    uint16_t next = group_slot(p, p->st.group, idx + 1, &n);
    bool playing = p->state == PL_PLAYING;
    if (p->stream_paused || (playing && !p->stream->idle(p->stream->ctx)))
        p->stream->stop(p->stream->ctx);
    p->stream_paused = false;
    if (idx >= 0 && next != PS_NO_FILE) {
        set_file(p, next, 0);
        if (playing)
            start_current(p, 0);
    } else {
        set_file(p, group_slot(p, p->st.group, 0, NULL), 0);
        p->state = PL_STOPPED;
    }
    save(p, now_ms);
}

/* ---- API ---- */

void pl_init(player_t *p, const pl_files_t *f, const pl_stream_t *s, const pl_radio_t *radio, posstore_t *ps,
             const ps_state_t *st, ring_t *ring, uint32_t now_ms)
{
    *p = (player_t){0};
    p->files = f;
    p->stream = s;
    p->radio = radio;
    p->ps = ps;
    p->st = *st;
    if (p->st.group >= PS_GROUPS)
        p->st.group = 0;
    p->ring = ring;
    p->last_save_ms = now_ms;
    restore_place(p);
    p->state = p->slot == PS_NO_FILE ? PL_STOPPED : PL_PAUSED;
    s->volume(s->ctx, p->st.volume_att);
}

void pl_poll(player_t *p, uint32_t now_ms)
{
    if (p->station) {
        /* the radio fills the ring; it may give up on its own */
        if (p->state == PL_PLAYING && !p->radio->active(p->radio->ctx)) {
            p->state = PL_PAUSED;
            save(p, now_ms);
        }
        try_save(p, now_ms);
        return;
    }
    if (stream_live(p))
        refill(p);
    if (p->state == PL_PLAYING && p->stream->idle(p->stream->ctx)) {
        if (p->fill == p->size && p->stream->sent(p->stream->ctx) >= p->fill - p->base) {
            p->files_played++;
            next_file(p, now_ms);
        } else {
            /* the stream ended early (device reset, refused start): hold at the live position */
            note_pos(p);
            p->state = PL_PAUSED;
            p->stream_paused = false;
            save(p, now_ms);
        }
    }
    if (p->state == PL_PLAYING && now_ms - p->last_save_ms >= PL_SAVE_PERIOD_MS)
        p->save_pending = true;
    try_save(p, now_ms);
}

void pl_play(player_t *p, uint32_t now_ms)
{
    if (p->state == PL_PLAYING || p->slot == PS_NO_FILE)
        return;
    uint32_t pos = p->st.pos[p->st.group].pos;
    bool jumped = p->jumped;
    p->jumped = false;
    if (p->station) {
        if (station_start(p))   /* (re)connect, no rewind */
            save(p, now_ms);
        return;
    }
    if (p->state == PL_PAUSED) {
        if (p->stream_paused && now_ms - p->pause_ms < PL_SHORT_PAUSE_MS) {
            if (!p->stream->pause(p->stream->ctx, false))
                return;   /* refused: still paused */
            p->stream_paused = false;
            p->state = PL_PLAYING;
            save(p, now_ms);
            return;
        }
        stream_stop(p);
        uint32_t back = jumped ? 0 : (uint32_t)p->st.rewind_s * p->kbps * 125u;
        pos = pos > back ? pos - back : 0;
    }
    if (start_at(p, pos))
        save(p, now_ms);
}

void pl_pause(player_t *p, uint32_t now_ms)
{
    if (p->state != PL_PLAYING)
        return;
    if (p->station) {
        stream_stop(p);   /* the radio disconnects; play reconnects */
        p->pause_ms = now_ms;
        p->state = PL_PAUSED;
        save(p, now_ms);
        return;
    }
    if (!p->stream->pause(p->stream->ctx, true))
        return;   /* refused: still playing */
    note_pos(p);
    p->stream_paused = true;
    p->pause_ms = now_ms;
    p->state = PL_PAUSED;
    save(p, now_ms);
}

void pl_stop(player_t *p, uint32_t now_ms)
{
    if (p->state == PL_STOPPED)
        return;
    note_pos(p);
    stream_stop(p);
    p->state = PL_STOPPED;
    save(p, now_ms);
}

void pl_skip(player_t *p, int16_t files, uint32_t now_ms)
{
    int32_t n;
    int32_t idx = group_index(p, p->st.group, p->slot);
    if (idx < 0)
        return;
    group_slot(p, p->st.group, 0, &n);
    int32_t to = idx + files;
    if (to < 0)
        to = 0;
    if (to > n - 1)
        to = n - 1;
    if (to == idx)
        return;
    bool playing = p->state == PL_PLAYING;
    p->jumped = !playing;
    stream_stop(p);
    set_file(p, group_slot(p, p->st.group, to, NULL), 0);
    if (playing)
        start_current(p, 0);
    save(p, now_ms);
}

void pl_seek(player_t *p, int32_t seconds, uint32_t now_ms)
{
    if (p->slot == PS_NO_FILE || p->kbps == 0 || p->station)
        return;
    int64_t to = (int64_t)pl_pos(p) + (int64_t)seconds * p->kbps * 125;
    if (to < 0)
        to = 0;
    if (p->state != PL_PLAYING)
        p->jumped = true;
    if (to >= (int64_t)p->size) {
        next_file(p, now_ms);
        return;
    }
    bool playing = p->state == PL_PLAYING;
    stream_stop(p);
    if (playing)
        start_at(p, (uint32_t)to);
    else
        p->st.pos[p->st.group].pos = frame_floor(p, (uint32_t)to);
    save(p, now_ms);
}

void pl_set_group(player_t *p, uint8_t group, uint32_t now_ms)
{
    if (group >= PS_GROUPS || group == p->st.group)
        return;
    note_pos(p);
    stream_stop(p);
    p->st.group = group;
    restore_place(p);
    p->jumped = p->state != PL_PLAYING;
    p->state = p->slot == PS_NO_FILE ? PL_STOPPED : PL_PAUSED;
    save(p, now_ms);
}

void pl_set_volume(player_t *p, uint8_t att_db, uint32_t now_ms)
{
    p->st.volume_att = att_db;
    p->stream->volume(p->stream->ctx, att_db);
    save(p, now_ms);
}

void pl_files_changed(player_t *p, uint32_t now_ms)
{
    const ps_pos_t *pp = &p->st.pos[p->st.group];
    uint8_t g;
    uint32_t size, crc, dur;
    uint16_t kbps;
    bool st;
    if (p->slot != PS_NO_FILE && file_info(p, p->slot, &g, &size, &crc, &kbps, &dur, &st) &&
        in_group(g, p->st.group) && crc == pp->name_crc) {
        p->cur_idx = group_index(p, p->st.group, p->slot);   /* may have shifted */
        return;   /* current file unchanged */
    }
    bool was_stopped = p->state == PL_STOPPED;
    stream_stop(p);
    /* gone: the file now at its list position, else the previous one, else none */
    int32_t n;
    uint16_t s = p->cur_idx >= 0 ? group_slot(p, p->st.group, p->cur_idx, &n) : PS_NO_FILE;
    if (s == PS_NO_FILE && p->cur_idx > 0)
        s = group_slot(p, p->st.group, p->cur_idx - 1, &n);
    if (s == PS_NO_FILE)
        s = group_slot(p, p->st.group, 0, NULL);   /* position unknown (never set) */
    set_file(p, s, 0);
    p->state = (p->slot == PS_NO_FILE || was_stopped) ? PL_STOPPED : PL_PAUSED;
    save(p, now_ms);
}

uint32_t pl_pos(const player_t *p)
{
    if (p->state == PL_PLAYING && p->slot != PS_NO_FILE && !p->station)
        return live_pos(p);
    return p->st.pos[p->st.group].pos;
}

uint32_t pl_time_ms(const player_t *p)
{
    return p->kbps ? (uint32_t)((uint64_t)pl_pos(p) * 8u / p->kbps) : 0;
}

const char *pl_state_name(pl_state_t s)
{
    switch (s) {
    case PL_PLAYING:
        return "playing";
    case PL_PAUSED:
        return "paused";
    default:
        return "stopped";
    }
}

int32_t pl_group_place(const player_t *p, int32_t *count)
{
    int32_t k = 0, place = -1;   /* one pass over the list: every file_info may read the NAND */
    uint16_t cnt = p->files->count(p->files->ctx);
    for (uint16_t i = 0; i < cnt; i++) {
        uint16_t s = p->files->slot_at(p->files->ctx, i);
        uint8_t fg;
        uint32_t size, crc, dur;
        uint16_t kbps;
        bool st;
        if (!file_info(p, s, &fg, &size, &crc, &kbps, &dur, &st) || !in_group(fg, p->st.group))
            continue;
        if (s == p->slot)
            place = k;
        k++;
    }
    *count = k;
    return p->slot == PS_NO_FILE ? -1 : place;
}
