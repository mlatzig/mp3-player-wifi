#include "mp3pw/api_backend.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "mp3pw/config.h"
#include "mp3pw/json_out.h"
#include "mp3pw/mp3scan.h"

#define BODY_CTXS 3          /* = HTTP_CONNS: one streamed body per connection */
#define LINE_MAX 384         /* one list entry: name escaped up to 6 x 39 bytes + numbers */

typedef struct {
    bool busy;
    bool list;               /* true: file list, false: download */
    /* list */
    uint8_t phase;           /* 0 = "[", 1 = entries, 2 = "]" written */
    uint16_t pos, emitted;
    char line[LINE_MAX];
    uint16_t line_len, line_off;
    /* download */
    uint16_t slot;
    uint32_t off, size, gen;
} body_t;

static nfs_t *s_fs;
static player_t *s_pl;
static const radio_t *s_radio;
static bool (*s_fs_ready)(void);
static void (*s_board_json)(json_out_t *j);
static void (*s_activity)(void);   /* an operation (display wake-up), may be NULL */
static uint32_t s_gen;       /* bumped on every file change: running downloads abort */
static body_t s_body[BODY_CTXS];

static struct {
    bool active;
    bool station;            /* station file: mp3pl check instead of the MP3 filter */
    int sink_rc;             /* last nfs_write result */
    union {
        mp3up_t f;
        mp3pl_t pl;
    } u;
} s_up;

static void activity(void)
{
    if (s_activity != NULL)
        s_activity();
}

static uint32_t now_ms(void)
{
    return to_ms_since_boot(get_absolute_time());
}

static bool ready(void)
{
    return s_fs_ready != NULL && s_fs_ready();
}

static int nfs_status(int rc)
{
    switch (rc) {
    case NFS_OK: return 200;
    case NFS_ERR_NOT_FOUND: return 404;
    case NFS_ERR_EXISTS:
    case NFS_ERR_BUSY: return 409;
    case NFS_ERR_ARG: return 400;
    case NFS_ERR_FULL: return 507;
    default: return 500;
    }
}

static uint32_t block_bytes(void)
{
    return s_fs->dev->page_size * s_fs->dev->pages_per_block;
}

/* Decimal with optional sign, lo..hi */
static bool parse_int(const char *s, int32_t lo, int32_t hi, int32_t *out)
{
    bool neg = false;
    if (*s == '-' || *s == '+')
        neg = *s++ == '-';
    if (*s == '\0')
        return false;
    int64_t v = 0;
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9' || v > 100000000)
            return false;
        v = v * 10 + (*s - '0');
    }
    if (neg)
        v = -v;
    if (v < lo || v > hi)
        return false;
    *out = (int32_t)v;
    return true;
}

/* Key present in the form (with or without a value) */
static bool has_key(const char *form, const char *key)
{
    size_t kl = strlen(key);
    while (form != NULL && *form != '\0') {
        if (strncmp(form, key, kl) == 0 && (form[kl] == '=' || form[kl] == '&' || form[kl] == '\0'))
            return true;
        form = strchr(form, '&');
        if (form != NULL)
            form++;
    }
    return false;
}

/* Form value as integer: 0 absent, 1 ok, -1 present but invalid */
static int form_int(const char *form, const char *key, int32_t lo, int32_t hi, int32_t *out)
{
    if (!has_key(form, key))
        return 0;
    char v[16];
    if (!api_form_get(form, key, v, sizeof v) || !parse_int(v, lo, hi, out))
        return -1;
    return 1;
}

/* ---- streamed bodies ---- */

static body_t *body_alloc(bool list)
{
    for (int i = 0; i < BODY_CTXS; i++) {
        if (!s_body[i].busy) {
            body_t *b = &s_body[i];
            memset(b, 0, sizeof *b);
            b->busy = true;
            b->list = list;
            return b;
        }
    }
    return NULL;
}

void api_backend_body_done(void *ctx)
{
    body_t *b = ctx;
    if (b != NULL)
        b->busy = false;
}

/* Next list piece into b->line; false at the end */
static bool list_next_line(body_t *b)
{
    b->line_off = 0;
    b->line_len = 0;
    if (b->phase == 0) {
        b->line[0] = '[';
        b->line_len = 1;
        b->phase = 1;
        return true;
    }
    while (b->phase == 1) {
        uint16_t count = ready() ? nfs_count(s_fs) : 0;
        if (b->pos >= count) {
            b->line[0] = ']';
            b->line_len = 1;
            b->phase = 2;
            return true;
        }
        uint16_t pos = b->pos++;
        uint16_t slot = nfs_slot_at(s_fs, pos);
        nfs_meta_t m;
        if (slot == NFS_NONE || nfs_stat(s_fs, slot, &m) != NFS_OK)
            continue;
        size_t pre = b->emitted ? 1 : 0;
        b->line[0] = ',';
        json_out_t j;
        json_init(&j, b->line + pre, sizeof b->line - pre);
        json_obj_begin(&j, NULL);
        json_uint(&j, "slot", slot);
        json_uint(&j, "pos", pos);
        json_str(&j, "name", m.name);
        json_uint(&j, "size", m.size);
        json_uint(&j, "group", m.group);
        json_uint(&j, "kbps", m.kbps);
        json_uint(&j, "dur_ms", m.dur_ms);
        json_bool(&j, "stream", mp3up_is_playlist_name(m.name));
        json_obj_end(&j);
        if (!json_ok(&j))
            continue;
        b->line_len = (uint16_t)(pre + j.len);
        b->emitted++;
        return true;
    }
    return false;
}

static int32_t list_more(void *ctx, char *dst, uint32_t n)
{
    body_t *b = ctx;
    uint32_t w = 0;
    while (w < n) {
        if (b->line_off >= b->line_len && !list_next_line(b))
            break;
        uint32_t k = (uint32_t)(b->line_len - b->line_off);
        if (k > n - w)
            k = n - w;
        memcpy(dst + w, b->line + b->line_off, k);
        b->line_off = (uint16_t)(b->line_off + k);
        w += k;
    }
    if (w == 0)
        b->busy = false;   /* end: the server stops calling */
    return (int32_t)w;
}

static int32_t file_more(void *ctx, char *dst, uint32_t n)
{
    body_t *b = ctx;
    if (b->gen != s_gen || !ready()) {
        b->busy = false;
        return -1;
    }
    uint32_t len = b->size - b->off;
    if (len > n)
        len = n;
    if (len == 0) {
        b->busy = false;
        return 0;
    }
    int32_t r = nfs_read(s_fs, b->slot, b->off, (uint8_t *)dst, len);
    if (r == NFS_ERR_ECC)
        r = (int32_t)len;   /* data copied anyway */
    if (r <= 0) {
        b->busy = false;
        return -1;
    }
    b->off += (uint32_t)r;
    return r;
}

static api_body_t files_list(void *ctx)
{
    (void)ctx;
    api_body_t r = {NULL, NULL};
    body_t *b = body_alloc(true);
    if (b != NULL) {
        r.more = list_more;
        r.ctx = b;
    }
    return r;
}

static int file_get(void *ctx, uint16_t slot, uint32_t *size, api_body_t *body)
{
    (void)ctx;
    nfs_meta_t m;
    if (!ready() || nfs_stat(s_fs, slot, &m) != NFS_OK)
        return 404;
    body_t *b = body_alloc(false);
    if (b == NULL)
        return 500;
    b->slot = slot;
    b->size = m.size;
    b->gen = s_gen;
    *size = m.size;
    body->more = file_more;
    body->ctx = b;
    return 0;
}

/* ---- file changes ---- */

static void changed(void)
{
    s_gen++;
    pl_files_changed(s_pl, now_ms());
}

void api_backend_files_changed(void)
{
    s_gen++;
}

static int file_delete(void *ctx, uint16_t slot)
{
    activity();
    (void)ctx;
    if (!ready())
        return 404;
    int rc = nfs_delete(s_fs, slot);
    if (rc != NFS_OK)
        return nfs_status(rc);
    changed();
    return 204;
}

static int file_update(void *ctx, uint16_t slot, const char *form)
{
    activity();
    (void)ctx;
    if (!ready())
        return 404;
    nfs_meta_t m;
    int rc = nfs_stat(s_fs, slot, &m);
    if (rc != NFS_OK)
        return nfs_status(rc);
    bool meta = false;
    bool renamed = false;
    if (has_key(form, "name")) {
        char name[NFS_NAME_MAX];
        if (!api_form_get(form, "name", name, sizeof name) || name[0] == '\0')
            return 400;
        renamed = strcmp(name, m.name) != 0;
        strcpy(m.name, name);
        meta = true;
    }
    int32_t g = 0, pos = 0;
    int hg = form_int(form, "group", 0, 4, &g);
    int hp = form_int(form, "pos", 0, (int32_t)nfs_count(s_fs) - 1, &pos);
    if (hg < 0 || hp < 0 || (!meta && hg == 0 && hp == 0))
        return 400;
    if (hg > 0) {
        m.group = (uint8_t)g;
        meta = true;
    }
    if (meta) {
        rc = nfs_set_meta(s_fs, slot, &m);
        if (rc != NFS_OK)
            return nfs_status(rc);
    }
    if (renamed) {
        /* keep the remembered places of this file: the player identifies a file by slot + name CRC */
        uint32_t crc = config_crc32((const uint8_t *)m.name, strlen(m.name));
        for (unsigned i = 0; i < PS_GROUPS; i++)
            if (s_pl->st.pos[i].slot == slot)
                s_pl->st.pos[i].name_crc = crc;
        ps_save(s_pl->ps, &s_pl->st);
    }
    if (hp > 0) {
        rc = nfs_move(s_fs, slot, (uint16_t)pos);
        if (rc != NFS_OK) {
            changed();   /* the meta change may have gone through */
            return nfs_status(rc);
        }
    }
    changed();
    return 200;
}

/* ---- upload ---- */

static int up_sink(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    s_up.sink_rc = nfs_write(s_fs, p, n);
    return s_up.sink_rc;
}

static int up_fail(int status)
{
    nfs_abort(s_fs);
    s_up.active = false;
    return status;
}

static int up_rc(mp3up_rc_t r)
{
    if (r == MP3UP_BAD)
        return up_fail(415);
    if (r == MP3UP_SINK)
        return up_fail(nfs_status(s_up.sink_rc));
    return 0;
}

static int upload_begin(void *ctx, const char *name, uint32_t length)
{
    activity();
    (void)ctx;
    if (!ready())
        return 500;
    if (s_up.active || s_fs->w_open)
        return 409;
    if (nfs_find(s_fs, name) != NFS_NONE)
        return 409;
    bool station = mp3up_is_playlist_name(name);
    if (station && length > MP3PL_MAX)
        return 415;   /* the player reads only the first MP3PL_MAX bytes of a station file */
    uint32_t bs = block_bytes();
    if ((length / bs) + (length % bs ? 1u : 0u) > nfs_free_blocks(s_fs))
        return 507;
    int rc = nfs_create(s_fs, name, 0);
    if (rc != NFS_OK)
        return nfs_status(rc);
    s_up.station = station;
    if (station) {
        const char *dot = strrchr(name, '.');
        mp3pl_init(&s_up.u.pl, dot != NULL && (dot[1] | 0x20) == 'p', up_sink, NULL);   /* .pls, else m3u */
    } else {
        mp3up_init(&s_up.u.f, up_sink, NULL);
    }
    s_up.sink_rc = NFS_OK;
    s_up.active = true;
    return 0;
}

static int upload_data(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    if (!s_up.active)
        return 500;
    return up_rc(s_up.station ? mp3pl_feed(&s_up.u.pl, p, n) : mp3up_feed(&s_up.u.f, p, n));
}

static int upload_end(void *ctx)
{
    (void)ctx;
    if (!s_up.active)
        return 500;
    int st = up_rc(s_up.station ? mp3pl_finish(&s_up.u.pl) : mp3up_finish(&s_up.u.f));
    if (st != 0)
        return st;
    uint16_t kbps = 0;
    uint32_t rate = 0, dur = 0;   /* station files: no meta */
    if (!s_up.station)
        mp3up_meta(&s_up.u.f, &kbps, &rate, &dur);
    nfs_meta_t extra;
    memset(&extra, 0, sizeof extra);
    extra.kbps = kbps;
    extra.rate_hz_div = (uint16_t)(rate / 10u);
    extra.dur_ms = dur;
    int rc = nfs_close(s_fs, &extra);
    if (rc != NFS_OK)
        return up_fail(nfs_status(rc));   /* a failed close can leave the writer open */
    s_up.active = false;
    changed();
    return 201;
}

static void upload_abort(void *ctx)
{
    (void)ctx;
    if (s_up.active)
        up_fail(0);
}

bool api_backend_upload_active(void)
{
    return s_up.active;
}

/* ---- player ---- */

static int player_cmd(void *ctx, const char *form)
{
    activity();
    (void)ctx;
    char cmd[12];
    int32_t v = 0;
    uint32_t now = now_ms();
    if (!api_form_get(form, "cmd", cmd, sizeof cmd))
        return 400;
    if (strcmp(cmd, "play") == 0) {
        pl_play(s_pl, now);
        if (s_pl->slot != PS_NO_FILE && s_pl->state != PL_PLAYING)
            return 409;   /* refused by the MP3 board (command pending / no device) */
    } else if (strcmp(cmd, "pause") == 0) {
        bool was_playing = s_pl->state == PL_PLAYING;
        pl_pause(s_pl, now);
        if (was_playing && s_pl->state == PL_PLAYING)
            return 409;   /* refused by the MP3 board */
    } else if (strcmp(cmd, "stop") == 0) {
        pl_stop(s_pl, now);
    } else if (strcmp(cmd, "next") == 0) {
        pl_skip(s_pl, 1, now);
    } else if (strcmp(cmd, "prev") == 0) {
        pl_skip(s_pl, -1, now);
    } else if (strcmp(cmd, "skip") == 0) {
        if (form_int(form, "n", -1000, 1000, &v) <= 0)
            return 400;
        pl_skip(s_pl, (int16_t)v, now);
    } else if (strcmp(cmd, "seek") == 0) {
        if (form_int(form, "s", -36000, 36000, &v) <= 0)
            return 400;
        pl_seek(s_pl, v, now);
    } else if (strcmp(cmd, "vol") == 0) {
        if (form_int(form, "db", 0, 60, &v) <= 0)
            return 400;
        pl_set_volume(s_pl, (uint8_t)v, now);
    } else if (strcmp(cmd, "group") == 0) {
        if (form_int(form, "g", 0, (int32_t)PS_GROUPS - 1, &v) <= 0)
            return 400;
        pl_set_group(s_pl, (uint8_t)v, now);
    } else {
        return 400;
    }
    return 200;
}

static void status_json(void *ctx, json_out_t *j)
{
    (void)ctx;
    bool ok = ready();
    nfs_meta_t m;
    bool have = ok && s_pl->slot != PS_NO_FILE && nfs_stat(s_fs, s_pl->slot, &m) == NFS_OK;
    json_obj_begin(j, "player");
    json_str(j, "state", pl_state_name(s_pl->state));
    json_uint(j, "group", s_pl->st.group);
    json_int(j, "slot", have ? (int32_t)s_pl->slot : -1);
    json_int(j, "pos", have ? (int32_t)m.order : -1);
    json_str(j, "name", have ? m.name : "");
    json_uint(j, "time_ms", pl_time_ms(s_pl));
    json_uint(j, "dur_ms", s_pl->dur_ms);
    json_uint(j, "volume_db", s_pl->st.volume_att);
    bool station = have && s_pl->station;
    json_bool(j, "stream", station);
    if (station && s_radio != NULL) {
        json_obj_begin(j, "radio");
        json_str(j, "state", radio_state_name(radio_state(s_radio)));
        json_str(j, "title", radio_title(s_radio));
        json_str(j, "error", radio_error(s_radio));
        json_uint(j, "underruns", radio_underruns(s_radio));
        json_uint(j, "buffer_kb", radio_buffered(s_radio) / 1024u);
        json_obj_end(j);
    }
    json_obj_end(j);
    json_obj_begin(j, "storage");
    json_bool(j, "fs", ok);
    json_uint(j, "files", ok ? nfs_count(s_fs) : 0u);
    json_uint(j, "total_mb", ok ? (uint32_t)((uint64_t)(s_fs->data_end - NFS_FIRST_DATA) * block_bytes() /
                                              (1024u * 1024u)) : 0u);
    json_uint(j, "free_mb", ok ? (uint32_t)((uint64_t)nfs_free_blocks(s_fs) * block_bytes() / (1024u * 1024u)) : 0u);
    json_bool(j, "upload", s_up.active);
    json_uint(j, "read_errors", s_pl->read_errors);
    json_obj_end(j);
    if (s_board_json != NULL)
        s_board_json(j);
}

/* ---- groups ---- */

static void groups_json(void *ctx, json_out_t *j)
{
    (void)ctx;
    json_obj_begin(j, NULL);
    json_uint(j, "rewind_s", s_pl->st.rewind_s);
    json_arr_begin(j, "groups");
    for (unsigned g = 1; g < PS_GROUPS; g++) {
        char col[8];
        snprintf(col, sizeof col, "#%06x", (unsigned)(s_pl->st.color[g] & 0xFFFFFFu));
        json_obj_begin(j, NULL);
        json_uint(j, "id", g);
        json_str(j, "name", s_pl->st.name[g]);
        json_str(j, "color", col);
        json_obj_end(j);
    }
    json_arr_end(j);
    json_obj_end(j);
}

/* "#rrggbb" or "rrggbb", hex digits in either case */
static bool parse_color(const char *s, uint32_t *out)
{
    if (*s == '#')
        s++;
    if (strlen(s) != 6)
        return false;
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) {
        char ch = s[i];
        uint32_t d;
        if (ch >= '0' && ch <= '9')
            d = (uint32_t)(ch - '0');
        else if ((ch | 0x20) >= 'a' && (ch | 0x20) <= 'f')
            d = (uint32_t)((ch | 0x20) - 'a' + 10);
        else
            return false;
        v = v << 4 | d;
    }
    *out = v;
    return true;
}

static int groups_update(void *ctx, const char *form)
{
    activity();
    (void)ctx;
    int32_t id = 0, rewind = 0;
    int hr = form_int(form, "rewind", 0, (int32_t)PS_REWIND_MAX_S, &rewind);
    bool has_name = has_key(form, "name"), has_col = has_key(form, "color");
    char name[64];
    uint32_t color = 0;
    if (hr < 0 || (hr == 0 && !has_name && !has_col))
        return 400;
    if (has_name || has_col) {
        char cs[16];
        if (form_int(form, "id", 1, (int32_t)PS_GROUPS - 1, &id) <= 0)
            return 400;
        if (has_name && !api_form_get(form, "name", name, sizeof name))
            return 400;
        if (has_col && (!api_form_get(form, "color", cs, sizeof cs) || !parse_color(cs, &color)))
            return 400;
    }
    if (has_name) {
        size_t len = strlen(name);
        if (len > PS_GROUP_NAME - 1) {   /* cut at a character boundary */
            len = PS_GROUP_NAME - 1;
            while (len > 0 && ((uint8_t)name[len] & 0xC0u) == 0x80u)
                len--;
        }
        memset(s_pl->st.name[id], 0, PS_GROUP_NAME);
        memcpy(s_pl->st.name[id], name, len);
    }
    if (has_col)
        s_pl->st.color[id] = color;
    if (hr > 0)
        s_pl->st.rewind_s = (uint8_t)rewind;   /* the player reads it at the next play */
    return ps_save(s_pl->ps, &s_pl->st) == 0 ? 200 : 500;
}

static api_backend_t s_backend = {
    .status_json = status_json,
    .files_list = files_list,
    .file_get = file_get,
    .file_delete = file_delete,
    .file_update = file_update,
    .upload_begin = upload_begin,
    .upload_data = upload_data,
    .upload_end = upload_end,
    .upload_abort = upload_abort,
    .groups_json = groups_json,
    .groups_update = groups_update,
    .player_cmd = player_cmd,
    .ctx = NULL,
};

const api_backend_t *api_backend_init(nfs_t *fs, player_t *pl, const radio_t *radio, bool (*fs_ready)(void),
                                      void (*board_json)(json_out_t *j), void (*on_activity)(void))
{
    s_activity = on_activity;
    s_radio = radio;
    s_board_json = board_json;
    s_fs = fs;
    s_pl = pl;
    s_fs_ready = fs_ready;
    return &s_backend;
}
