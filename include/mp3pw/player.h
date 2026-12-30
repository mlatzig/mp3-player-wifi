#ifndef MP3PW_PLAYER_H
#define MP3PW_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/posstore.h"
#include "mp3pw/ring.h"

/* Audiobook player core: plays the current group in list order
 * (group 0 = all files), no autostart (paused at the remembered place), resume with rewind on a frame boundary,
 * position per group saved in the posstore. */

#define PL_PAGE 2048u                 /* read size for ring refill and frame search */
#define PL_SAVE_PERIOD_MS 5000u       /* periodic save while playing */
#define PL_SHORT_PAUSE_MS 2000u       /* play after a shorter pause continues without rewind */
#define PL_RING_LOW 32768u            /* no save while the ring holds less than this and the file is not fully read */

/* Files as the player sees them (implemented over nandfs in the firmware, over arrays in tests). is_stream = the
 * file is a station file (.m3u/.m3u8/.pls): its content names an internet radio stream. */
typedef struct {
    uint16_t (*count)(void *ctx);                          /* files in list order */
    uint16_t (*slot_at)(void *ctx, uint16_t pos);          /* PS_NO_FILE if out of range */
    bool (*info)(void *ctx, uint16_t slot, uint8_t *group, uint32_t *size, uint32_t *name_crc, uint16_t *kbps,
                 uint32_t *dur_ms, bool *is_stream);
    int32_t (*read)(void *ctx, uint16_t slot, uint32_t off, uint8_t *buf, uint32_t len); /* < 0: error, data copied */
    void *ctx;
} pl_files_t;

/* The stream to the MP3 board (stream_host in the firmware, a fake in tests). sent() = bytes of the current stream
 * the device has taken so far (sh sent_new * n); idle() = no stream running (also after the end of a stream, a device
 * reset or a refused start). start/pause return false if refused: the player then keeps its state and position.
 * idle() while playing counts as file end only after finish() with sent() >= the whole stream; else PAUSED there.
 * volume is fire-and-forget: the player sends the stored value again right before every start(). */
typedef struct {
    bool (*start)(void *ctx);           /* new stream from ring offset 0 (sh_play); false = refused */
    void (*stop)(void *ctx);
    bool (*pause)(void *ctx, bool on);  /* false = refused */
    void (*volume)(void *ctx, uint8_t att_db);
    void (*finish)(void *ctx);          /* the whole file is in the ring: the stream may end */
    bool (*idle)(void *ctx);
    uint32_t (*sent)(void *ctx);
    void *ctx;
} pl_stream_t;

/* Internet radio (optional, NULL = station files cannot play). play() connects to url (only valid during the call)
 * and owns the stream to the MP3 board until stop(); 0 = started, else refused (https, bad URL). active() = the
 * radio still owns the stream (false after it gave up on its own). error() (may be NULL) reports a station file
 * the player cannot hand over ("url too long": over PL_URL_MAX - 1 bytes). */
typedef struct {
    int (*play)(void *ctx, const char *url);
    void (*stop)(void *ctx);
    bool (*active)(void *ctx);
    void *ctx;
    void (*error)(void *ctx, const char *msg);
} pl_radio_t;

#define PL_URL_MAX 256u   /* station URL buffer */

typedef enum { PL_STOPPED = 0, PL_PLAYING, PL_PAUSED } pl_state_t;

typedef struct {
    const pl_files_t *files;
    const pl_stream_t *stream;
    const pl_radio_t *radio;
    posstore_t *ps;
    ps_state_t st;          /* group, volume, rewind, position per group */
    ring_t *ring;
    pl_state_t state;
    uint16_t slot;          /* current file (PS_NO_FILE = none) */
    uint32_t base;          /* file offset of ring offset 0 */
    uint32_t fill;          /* next file offset to read into the ring */
    uint32_t size;
    uint16_t kbps;          /* mean bitrate (size * 8 / dur_ms if dur_ms > 0, else the file's kbps) */
    uint32_t dur_ms;
    uint32_t last_save_ms;
    uint8_t buf[PL_PAGE];   /* page buffer for reading */
    uint32_t read_errors, files_played;
    /* internal */
    uint32_t pause_ms;      /* time of the last pause */
    bool stream_paused;     /* PAUSED with the stream held (pause(true)), not stopped */
    bool save_pending;      /* a save is due (deferred while the ring is low) */
    bool jumped;            /* seek/skip/group change since the last play: the next play does not rewind */
    int32_t cur_idx;        /* list position of the current file within the group (-1 = none) */
    bool station;           /* the current file is a station file: PLAYING = the radio owns the stream */
} player_t;

/* Restores group/volume/positions (st from ps_load), state PAUSED at the remembered place of the current group
 * (or STOPPED if the group has no files). Does not start the stream. radio may be NULL.
 * Station files: play reads the file (only its first PL_PAGE bytes) and hands the URL (m3u rules - a plain URL line
 * works too -, else pls File1=) to radio->play; no file end, seek ignored, position always 0, pause/stop/skip/group
 * change stop the radio, resume reconnects. A refused play, no URL or no radio -> PAUSED on the station. */
void pl_init(player_t *p, const pl_files_t *f, const pl_stream_t *s, const pl_radio_t *radio, posstore_t *ps,
             const ps_state_t *st, ring_t *ring, uint32_t now_ms);
/* Main loop: refill the ring, detect the end of a file (next file / end of group), periodic save (5 s). */
void pl_poll(player_t *p, uint32_t now_ms);

void pl_play(player_t *p, uint32_t now_ms);     /* PAUSED: resume rewind_s earlier on a frame (not after a jump since the pause); STOPPED: from the group's position */
void pl_pause(player_t *p, uint32_t now_ms);
void pl_stop(player_t *p, uint32_t now_ms);     /* keeps the position of the group */
void pl_skip(player_t *p, int16_t files, uint32_t now_ms);   /* +-1 / +-10, clamped to the group */
void pl_seek(player_t *p, int32_t seconds, uint32_t now_ms); /* +-30 s, clamped to the file */
void pl_set_group(player_t *p, uint8_t group, uint32_t now_ms); /* saves the old group, PAUSED at the new group's place */
void pl_set_volume(player_t *p, uint8_t att_db, uint32_t now_ms);
void pl_files_changed(player_t *p, uint32_t now_ms); /* after upload/delete/move/regroup: revalidate current file; if gone, PAUSED at the start of the file now at its
 * list position (else the previous one, else STOPPED) */

/* Current file position in bytes (base + sent while streaming, else the stored position) and its time in ms. */
uint32_t pl_pos(const player_t *p);
uint32_t pl_time_ms(const player_t *p);
/* 0-based place of the current file in the current group's list (-1 = none); *count = files in the group. Walks the
 * file list: call it when the file or group changed, not on every poll. */
int32_t pl_group_place(const player_t *p, int32_t *count);
const char *pl_state_name(pl_state_t s);   /* "stopped", "playing", "paused" */

#endif
