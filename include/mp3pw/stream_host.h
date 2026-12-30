#ifndef MP3PW_STREAM_HOST_H
#define MP3PW_STREAM_HOST_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/frame.h"

#define SH_MAX_W        64
#define SH_MAX_N        255
#define SH_INFO_RETRY_MS 1000
#define SH_CMD_RETRY_MS  100     /* repeat an unanswered command after this time */
#define SH_CMD_TRIES     3       /* sends per command before giving up */

/* Source of the MP3 data (implemented over the ring in the firmware, over an array in tests).
   All offsets are absolute stream offsets starting at 0 for each stream. */
typedef struct {
    /* bytes available at [off, off+n) right now (may grow later) */
    uint32_t (*read)(void *ctx, uint32_t off, uint8_t *dst, uint32_t n);
    /* true once the whole stream is in the source; then total() is valid */
    bool (*complete)(void *ctx);
    uint32_t (*total)(void *ctx);
    /* bytes before off are no longer needed */
    void (*release)(void *ctx, uint32_t off);
    void *ctx;
} sh_source_t;

typedef enum {
    SH_NO_DEVICE = 0,   /* waiting for H or the answer to I */
    SH_IDLE,            /* device known, no stream */
    SH_STARTING,        /* C P sent, waiting for A P */
    SH_STREAMING,
    SH_PAUSED,
    SH_FINISHING        /* F sent, waiting for E */
} sh_state_t;

typedef struct {
    sh_state_t state;
    uint8_t n, w;                 /* from H / answer to I */
    char fw[32];                  /* firmware id */
    uint32_t next;                /* index of the next new chunk */
    uint32_t chunks;              /* chunk count once the source is complete, else 0 */
    uint8_t want[SH_MAX_W];       /* queue of requested sequence numbers not yet answered (FIFO) */
    uint8_t want_n;
    uint8_t cmd[8];               /* one pending command frame (type C), built by the API calls below */
    uint8_t cmd_len;
    uint32_t info_sent_ms;
    bool info_pending;
    uint8_t volume;
    /* statistics */
    uint32_t sent_new, resent, ignored, ends, device_resets, underrun_waits;
    uint8_t last_result;          /* result byte of the last answer */
    uint8_t status[24];           /* payload of the last answer to S (after the result byte) */
    uint8_t status_len;
    frame_rx_t rx;
    const sh_source_t *src;
    bool waiting;                 /* internal: head request waits for source data (underrun_waits counts once) */
    /* command retry: the last emitted command waits for its answer (await_code != 0) */
    uint8_t await_code;
    uint8_t await_arg[2];
    uint8_t await_arg_len;
    uint8_t await_tries;          /* sends so far */
    uint32_t await_sent_ms;
    uint32_t last_now_ms;         /* time of the last sh_init/sh_rx/sh_tick call */
    uint32_t cmd_failures;        /* commands given up after SH_CMD_TRIES sends */
    bool x_outstanding;           /* an X was sent and its answer (or 3 x SH_CMD_RETRY_MS) is pending: A P is stale */
    uint32_t x_sent_ms;
} stream_host_t;

void sh_init(stream_host_t *h, const sh_source_t *src, uint32_t now_ms);
/* Bytes from the device (any amount), now_ms = receive time */
void sh_rx(stream_host_t *h, const uint8_t *data, uint32_t n, uint32_t now_ms);
/* Periodic work (main loop or timer): repeats I while no device is known and repeats unanswered commands.
   Must be called regularly (at most every SH_CMD_RETRY_MS = 100 ms): the retry timing uses the time of the last
   sh_init/sh_rx/sh_tick call. The main loop calls sh_rx (received bytes) before sh_tick.
   Retries: X, Z, V, S are sent at most SH_CMD_TRIES times (then cmd_failures++); P is repeated every
   SH_CMD_RETRY_MS without limit until A P arrives, or sh_stop / H / a refusal ends it. */
void sh_tick(stream_host_t *h, uint32_t now_ms);
/* Next frame to send, built into out (needs SH_MAX_N + FRAME_OVERHEAD bytes); 0 if nothing to send right now.
   Priority: pending command, then answers to queued requests in queue order (only if the data is available in
   the source; otherwise the request stays queued and underrun_waits counts once per wait). */
uint32_t sh_next_frame(stream_host_t *h, uint8_t *out);
/* Commands (queue one C frame; return false if one is still pending or the state does not allow it) */
bool sh_play(stream_host_t *h);              /* IDLE -> STARTING; next = 0 */
bool sh_stop(stream_host_t *h);              /* any stream state -> IDLE (C X); drops a pending or awaited command (e.g. V) */
bool sh_pause(stream_host_t *h, bool on);    /* STREAMING <-> PAUSED (C Z 1/0) */
bool sh_volume(stream_host_t *h, uint8_t db);/* C V db (stored, any state with a device) */
bool sh_query_status(stream_host_t *h);      /* C S */
const char *sh_state_name(sh_state_t s);     /* "no device", "idle", "starting", "streaming", "paused", "finishing" */

#endif
