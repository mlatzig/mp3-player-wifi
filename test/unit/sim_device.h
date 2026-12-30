#ifndef SIM_DEVICE_H
#define SIM_DEVICE_H

#include <stdbool.h>
#include <stdint.h>

/* Test-local simulation of the MP3 board (device side of the stream protocol), two lossy UART lines and a host
   reaction delay. C port of SimDevice/SimLine/simulate() from tools/mp3stream.py. The host side under test is
   stream_host over an array source. */

typedef struct {
    uint32_t size;          /* stream length in bytes */
    uint32_t kbit;          /* playback bitrate */
    double p_flip, p_drop;  /* per byte, both directions */
    uint32_t lat_min_us, lat_max_us;   /* host reaction time */
    uint32_t seed;
    uint32_t feed_rate_kbs; /* 0 = whole stream in the source at start, else source fills at this KB/s */
    bool v1_resync;         /* device v1 receiver: CRC error drops the whole candidate frame, length rules at the header */
    uint32_t lose_c_p;      /* the first n C P frames from the host are lost on the line */
    bool lose_a_p;          /* the first A P from the device is lost on the line */
    bool lose_second_p;     /* the first C P of the second play (after next-track / stop) is lost */
    bool next_track_midway; /* at 50 %: host calls sh_play for a second stream B (different data) without X */
    bool play_stop_play_midway; /* at 50 %: host calls sh_stop, then sh_play for stream B */
    bool reset_device_midway;  /* device resets (sends H) after half of the stream; the host restarts the stream */
} sim_case_t;

typedef struct {
    bool done;
    uint32_t bad_chunks;    /* chunks differing from the input (UINT32_MAX if not done) */
    uint32_t underruns;     /* device buffer underruns */
    uint32_t host_resent;
    uint32_t device_resets; /* seen by the host */
    uint32_t release_errors;/* source reads below the released offset (must be 0) */
    double sim_seconds;
} sim_result_t;

sim_result_t sim_run(const sim_case_t *c);

#endif
