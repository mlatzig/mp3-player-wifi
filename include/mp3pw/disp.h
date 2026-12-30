#ifndef MP3PW_DISP_H
#define MP3PW_DISP_H

#include <stdbool.h>
#include <stdint.h>

/* Optional 128x64 OLED (SSD1309): what it shows and when it is on (no I/O; src/hw/display.c feeds it and sends the
 * frame). Text in a 21 x 8 grid of 6 x 8 cells (5 x 7 font: ASCII, German umlauts and sharp s, play/pause marks;
 * other characters show as '?'). Burn-in protection: the panel is only on for DISP_BOOT_MS after start (version, WiFi,
 * address) and for DISP_WAKE_MS after an event, otherwise off (no fading - the panel's contrast hardly changes the
 * brightness). Events: disp_wake (any operation through the web pages/API), and changes of the model itself (state,
 * group, file, volume, a station error or reconnect). A new station title does not wake the panel. */

#define DISP_COLS 21
#define DISP_ROWS 8
#define DISP_W 128
#define DISP_H 64
#define DISP_FB_BYTES (DISP_W * DISP_H / 8)   /* SSD1309 page layout: byte = 8 pixels of a column, LSB on top */
#define DISP_BOOT_MS 10000u
#define DISP_WAKE_MS 60000u

typedef enum { DISP_STOPPED = 0, DISP_PLAYING, DISP_PAUSED } disp_play_t;

typedef struct {
    char version[16];
    bool wifi_up;
    char wifi_text[32];     /* e.g. "connecting", "no WiFi set" (used while not up) */
    char ip[16];            /* dotted address while up */
    bool have_file;         /* a current file exists */
    bool station;           /* the current file is a station */
    disp_play_t state;
    char group[16];         /* group name ("" = default name) */
    uint8_t group_id;       /* 0 = all files */
    int32_t index;          /* 0-based position in the group, -1 unknown */
    int32_t count;          /* files in the group */
    char name[40];          /* file name, UTF-8 */
    uint32_t time_ms, dur_ms;
    uint8_t volume_att;     /* attenuation in dB */
    char radio_state[16];   /* radio_state_name, stations only */
    char title[64];         /* ICY title, UTF-8 */
    char radio_error[48];
    uint32_t buffer_kb;
} disp_model_t;

typedef struct {
    bool on;                /* panel on */
    uint32_t start_ms;      /* disp_init time */
    uint32_t off_at;        /* panel goes off at this time (wrap-safe compare) */
    bool booting;           /* within DISP_BOOT_MS after start: boot screen, model changes do not wake */
    bool have_prev;
    disp_model_t prev;      /* last model (change detection) */
    char grid[DISP_ROWS][DISP_COLS + 1];
    int16_t bar_permille;   /* progress bar in row 4 (0..1000), -1 = none */
    uint8_t fb[DISP_FB_BYTES];
} disp_t;

void disp_init(disp_t *d, uint32_t now_ms);   /* on, boot screen */
void disp_wake(disp_t *d, uint32_t now_ms);   /* on for DISP_WAKE_MS from now (also ends the boot screen) */
/* Takes the current model: wakes on relevant changes, switches off after the timeout, lays out the text and renders
 * the frame. Returns true if the panel's on state or the frame changed (the caller then sends both). */
bool disp_update(disp_t *d, const disp_model_t *m, uint32_t now_ms);

/* Text layout only (host-testable): boot screen or the player screen; bar = progress in permille or -1. */
void disp_layout(const disp_model_t *m, bool boot, char grid[DISP_ROWS][DISP_COLS + 1], int16_t *bar);
/* Renders the grid (single-byte internal codes, see disp_utf8) and the bar into fb. */
void disp_render(const char grid[DISP_ROWS][DISP_COLS + 1], int16_t bar, uint8_t fb[DISP_FB_BYTES]);
/* UTF-8 -> internal single-byte codes (ASCII as is, umlauts/sharp s as codes 0x80-0x86, others '?'); at most
 * out_size - 1 characters, NUL-terminated. */
void disp_utf8(const char *in, char *out, uint32_t out_size);

#define DISP_CH_PLAY  '\x10'
#define DISP_CH_PAUSE '\x11'
#define DISP_CH_STOP  '\x12'

#endif
