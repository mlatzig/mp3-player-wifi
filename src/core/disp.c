#include "mp3pw/disp.h"

#include <stdio.h>
#include <string.h>

/* 5 x 7 font, column-major, LSB = top pixel. ASCII 0x20-0x7E. */
static const uint8_t font_ascii[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12}, {0x23, 0x13, 0x08, 0x64, 0x62},
    {0x36, 0x49, 0x56, 0x20, 0x50}, {0x00, 0x00, 0x07, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x2A, 0x1C, 0x7F, 0x1C, 0x2A}, {0x08, 0x08, 0x3E, 0x08, 0x08},
    {0x00, 0x50, 0x30, 0x00, 0x00}, {0x08, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x08, 0x14, 0x22, 0x41, 0x00}, {0x14, 0x14, 0x14, 0x14, 0x14},
    {0x00, 0x41, 0x22, 0x14, 0x08}, {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22},
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00},
    {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
    {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01}, {0x3F, 0x40, 0x40, 0x40, 0x3F},
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}, {0x00, 0x7F, 0x41, 0x41, 0x00},
    {0x02, 0x04, 0x08, 0x10, 0x20}, {0x00, 0x41, 0x41, 0x7F, 0x00}, {0x04, 0x02, 0x01, 0x02, 0x04},
    {0x40, 0x40, 0x40, 0x40, 0x40}, {0x00, 0x01, 0x02, 0x04, 0x00}, {0x20, 0x54, 0x54, 0x54, 0x78},
    {0x7F, 0x48, 0x44, 0x44, 0x38}, {0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F},
    {0x38, 0x54, 0x54, 0x54, 0x18}, {0x08, 0x7E, 0x09, 0x01, 0x02}, {0x0C, 0x52, 0x52, 0x52, 0x3E},
    {0x7F, 0x08, 0x04, 0x04, 0x78}, {0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x44, 0x3D, 0x00},
    {0x7F, 0x10, 0x28, 0x44, 0x00}, {0x00, 0x41, 0x7F, 0x40, 0x00}, {0x7C, 0x04, 0x18, 0x04, 0x78},
    {0x7C, 0x08, 0x04, 0x04, 0x78}, {0x38, 0x44, 0x44, 0x44, 0x38}, {0x7C, 0x14, 0x14, 0x14, 0x08},
    {0x08, 0x14, 0x14, 0x18, 0x7C}, {0x7C, 0x08, 0x04, 0x04, 0x08}, {0x48, 0x54, 0x54, 0x54, 0x20},
    {0x04, 0x3F, 0x44, 0x40, 0x20}, {0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C},
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, {0x44, 0x28, 0x10, 0x28, 0x44}, {0x0C, 0x50, 0x50, 0x50, 0x3C},
    {0x44, 0x64, 0x54, 0x4C, 0x44}, {0x00, 0x08, 0x36, 0x41, 0x00}, {0x00, 0x00, 0x77, 0x00, 0x00},
    {0x00, 0x41, 0x36, 0x08, 0x00}, {0x08, 0x04, 0x08, 0x10, 0x08},
};

/* 0x80-0x86: ä Ä ö Ö ü Ü ß */
static const uint8_t font_de[7][5] = {
    {0x20, 0x55, 0x54, 0x55, 0x78}, {0x79, 0x14, 0x12, 0x14, 0x79}, {0x38, 0x45, 0x44, 0x45, 0x38},
    {0x3D, 0x42, 0x42, 0x42, 0x3D}, {0x3C, 0x41, 0x40, 0x21, 0x7C}, {0x3D, 0x40, 0x40, 0x40, 0x3D},
    {0x7E, 0x01, 0x49, 0x4E, 0x30},
};

/* 0x10-0x12: play, pause, stop */
static const uint8_t font_sym[3][5] = {
    {0x7F, 0x3E, 0x1C, 0x08, 0x00}, {0x3E, 0x3E, 0x00, 0x3E, 0x3E}, {0x3E, 0x3E, 0x3E, 0x3E, 0x3E},
};

static const uint8_t *glyph(uint8_t c)
{
    if (c >= 0x20 && c <= 0x7E)
        return font_ascii[c - 0x20];
    if (c >= 0x80 && c <= 0x86)
        return font_de[c - 0x80];
    if (c >= 0x10 && c <= 0x12)
        return font_sym[c - 0x10];
    return font_ascii['?' - 0x20];
}

void disp_utf8(const char *in, char *out, uint32_t out_size)
{
    uint32_t n = 0;
    const uint8_t *p = (const uint8_t *)in;
    while (*p != 0 && n + 1 < out_size) {
        uint8_t c = *p;
        if (c < 0x80) {
            out[n++] = (c < 0x20) ? '?' : (char)c;
            p++;
            continue;
        }
        if (c == 0xC3 && p[1] != 0) {
            static const uint8_t from[7] = {0xA4, 0x84, 0xB6, 0x96, 0xBC, 0x9C, 0x9F};
            uint8_t code = '?';
            for (int i = 0; i < 7; i++)
                if (p[1] == from[i])
                    code = (uint8_t)(0x80 + i);
            out[n++] = (char)code;
            p += 2;
            continue;
        }
        out[n++] = '?';   /* other sequence: one '?' for the whole character */
        p++;
        while ((*p & 0xC0) == 0x80)
            p++;
    }
    out[n] = 0;
}

/* Copies s into a grid row, cut to DISP_COLS characters (deliberately, no snprintf: no truncation warnings) */
static void put(char *row, const char *s)
{
    size_t n = strlen(s);
    if (n > DISP_COLS)
        n = DISP_COLS;
    memcpy(row, s, n);
    row[n] = 0;
}

/* Word wrap of s (internal codes) into two rows; the second row is cut. */
static void wrap2(const char *s, char *a, char *b)
{
    size_t len = strlen(s);
    if (len <= DISP_COLS) {
        put(a, s);
        b[0] = 0;
        return;
    }
    size_t brk = DISP_COLS;   /* hard break */
    for (size_t k = DISP_COLS; k >= 10; k--) {
        if (s[k] == ' ') {
            brk = k;
            break;
        }
    }
    memcpy(a, s, brk);
    a[brk] = 0;
    while (a[0] != 0 && brk > 0 && a[brk - 1] == ' ')
        a[--brk] = 0;
    const char *rest = s + (s[brk] == ' ' ? brk + 1 : brk);
    while (*rest == ' ')
        rest++;
    put(b, rest);
}

static bool ends_ci(const char *s, size_t n, const char *ext)
{
    size_t e = strlen(ext);
    if (n < e)
        return false;
    for (size_t i = 0; i < e; i++) {
        char c = s[n - e + i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + 32);
        if (c != ext[i])
            return false;
    }
    return true;
}

/* File name without a known extension, converted to internal codes */
static void base_name(const char *name, char *out, uint32_t out_size)
{
    char tmp[sizeof ((disp_model_t *)0)->name];
    snprintf(tmp, sizeof tmp, "%s", name);
    size_t n = strlen(tmp);
    static const char *const exts[] = {".mp3", ".m3u8", ".m3u", ".pls"};
    for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++) {
        if (ends_ci(tmp, n, exts[i])) {
            tmp[n - strlen(exts[i])] = 0;
            break;
        }
    }
    disp_utf8(tmp, out, out_size);
}

static void fmt_time(char *out, size_t size, uint32_t ms, bool hours)
{
    uint32_t s = ms / 1000u;
    if (hours)
        snprintf(out, size, "%lu:%02lu:%02lu", (unsigned long)(s / 3600u), (unsigned long)(s / 60u % 60u),
                 (unsigned long)(s % 60u));
    else
        snprintf(out, size, "%02lu:%02lu", (unsigned long)(s / 60u), (unsigned long)(s % 60u));
}

void disp_layout(const disp_model_t *m, bool boot, char grid[DISP_ROWS][DISP_COLS + 1], int16_t *bar)
{
    char buf[96];
    memset(grid, 0, DISP_ROWS * (DISP_COLS + 1));
    *bar = -1;
    if (boot) {
        put(grid[0], "MP3-Player-WiFi");
        snprintf(buf, sizeof buf, "v%s", m->version);
        put(grid[1], buf);
        if (m->wifi_up) {
            put(grid[3], "WiFi connected");
            put(grid[4], m->ip);
        } else {
            char t[32];
            disp_utf8(m->wifi_text, t, sizeof t);
            snprintf(buf, sizeof buf, "WiFi %s", t);
            put(grid[3], buf);
        }
        return;
    }
    /* row 0: group, state, place */
    char label[32];
    if (m->group_id == 0)
        snprintf(label, sizeof label, "All files");
    else if (m->group[0] != 0)
        disp_utf8(m->group, label, sizeof label);
    else
        snprintf(label, sizeof label, "Group %u", (unsigned)m->group_id);
    if (m->have_file) {
        char right[32];   /* sized for the full int range of index/count */
        char st = m->state == DISP_PLAYING ? DISP_CH_PLAY : m->state == DISP_PAUSED ? DISP_CH_PAUSE : DISP_CH_STOP;
        if (m->index >= 0)
            snprintf(right, sizeof right, "%c %d/%d", st, (int)(m->index + 1), (int)m->count);
        else
            snprintf(right, sizeof right, "%c", st);
        int rl = (int)strlen(right);
        int lw = DISP_COLS - rl - 1;
        if (lw < 0)
            lw = 0;
        snprintf(buf, sizeof buf, "%-*.*s %s", lw, lw, label, right);
        put(grid[0], buf);
        char name[48];
        base_name(m->name, name, sizeof name);
        wrap2(name, grid[1], grid[2]);
        if (m->station) {
            char title[72];
            disp_utf8(m->title, title, sizeof title);
            wrap2(title, grid[3], grid[4]);
            if (m->radio_error[0] != 0) {
                disp_utf8(m->radio_error, buf, sizeof buf);
            } else if (strcmp(m->radio_state, "playing") == 0 || strcmp(m->radio_state, "buffering") == 0) {
                snprintf(buf, sizeof buf, "%s %lu KB", m->radio_state, (unsigned long)m->buffer_kb);
            } else {
                snprintf(buf, sizeof buf, "%s", m->radio_state);
            }
            put(grid[5], buf);
        } else {
            bool hours = m->dur_ms >= 3600000u || m->time_ms >= 3600000u;
            char a[16], b[16];
            fmt_time(a, sizeof a, m->time_ms, hours);
            fmt_time(b, sizeof b, m->dur_ms, hours);
            snprintf(buf, sizeof buf, "%s / %s", a, b);
            put(grid[3], buf);
            if (m->dur_ms > 0) {
                uint32_t t = m->time_ms > m->dur_ms ? m->dur_ms : m->time_ms;
                *bar = (int16_t)((uint64_t)t * 1000u / m->dur_ms);
            }
        }
    } else {
        put(grid[0], label);
        put(grid[1], "no file");
    }
    if (m->volume_att == 0)
        put(grid[6], "Vol 0 dB");
    else {
        snprintf(buf, sizeof buf, "Vol -%u dB", (unsigned)m->volume_att);
        put(grid[6], buf);
    }
    if (m->wifi_up) {
        put(grid[7], m->ip);
    } else {
        char t[32];
        disp_utf8(m->wifi_text, t, sizeof t);
        snprintf(buf, sizeof buf, "WiFi %s", t);
        put(grid[7], buf);
    }
}

void disp_render(const char grid[DISP_ROWS][DISP_COLS + 1], int16_t bar, uint8_t fb[DISP_FB_BYTES])
{
    memset(fb, 0, DISP_FB_BYTES);
    for (int r = 0; r < DISP_ROWS; r++) {
        for (int c = 0; c < DISP_COLS && grid[r][c] != 0; c++) {
            const uint8_t *g = glyph((uint8_t)grid[r][c]);
            memcpy(&fb[r * DISP_W + c * 6], g, 5);
        }
    }
    if (bar >= 0) {   /* row 4: frame y 33..38, fill y 34..37 */
        uint8_t *p = &fb[4 * DISP_W];
        int fill = 1 + (int)((uint32_t)(bar > 1000 ? 1000 : bar) * 125u / 1000u);
        for (int x = 0; x < DISP_W; x++) {
            if (x == 0 || x == DISP_W - 1)
                p[x] = 0x7E;
            else
                p[x] = (uint8_t)(x <= fill ? 0x7E : 0x42);
        }
    }
}

static bool radio_alarm(const char *s)
{
    return strcmp(s, "retry") == 0 || strcmp(s, "error") == 0;
}

/* Model changes that wake the panel (not time, title or buffer level) */
static bool wakes(const disp_model_t *a, const disp_model_t *b)
{
    if (a->have_file != b->have_file || a->station != b->station || a->state != b->state ||
        a->group_id != b->group_id || a->index != b->index || a->volume_att != b->volume_att ||
        strcmp(a->name, b->name) != 0)
        return true;
    if (strcmp(a->radio_state, b->radio_state) != 0 && radio_alarm(b->radio_state))
        return true;
    return strcmp(a->radio_error, b->radio_error) != 0 && b->radio_error[0] != 0;
}

void disp_init(disp_t *d, uint32_t now_ms)
{
    memset(d, 0, sizeof *d);
    d->on = true;
    d->booting = true;
    d->start_ms = now_ms;
    d->off_at = now_ms + DISP_BOOT_MS;
    d->bar_permille = -1;
}

void disp_wake(disp_t *d, uint32_t now_ms)
{
    d->on = true;
    d->booting = false;
    d->off_at = now_ms + DISP_WAKE_MS;
}

bool disp_update(disp_t *d, const disp_model_t *m, uint32_t now_ms)
{
    bool was_on = d->on;
    if (d->booting && (int32_t)(now_ms - d->off_at) >= 0)
        d->booting = false;
    if (!d->booting) {
        if (d->have_prev && wakes(&d->prev, m))
            disp_wake(d, now_ms);
        d->prev = *m;   /* the first model after the boot screen is the baseline */
        d->have_prev = true;
    }
    if (d->on && (int32_t)(now_ms - d->off_at) >= 0)
        d->on = false;
    bool frame_changed = false;
    if (d->on) {
        uint8_t fb[DISP_FB_BYTES];
        disp_layout(m, d->booting, d->grid, &d->bar_permille);
        disp_render(d->grid, d->bar_permille, fb);
        frame_changed = memcmp(fb, d->fb, sizeof fb) != 0;
        memcpy(d->fb, fb, sizeof fb);
    }
    return d->on != was_on || frame_changed;
}
