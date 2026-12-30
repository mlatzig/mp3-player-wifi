#include "mp3pw/frame.h"

#include <string.h>

uint8_t frame_crc8(const uint8_t *p, size_t n, uint8_t crc)
{
    /* Bitwise (reflected poly 0x8C): no flash table, safe to call from an ISR path. */
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++)
            crc = (crc & 1) ? (uint8_t)((crc >> 1) ^ 0x8C) : (uint8_t)(crc >> 1);
    }
    return crc;
}

size_t frame_build(uint8_t *out, char type, uint8_t arg, const uint8_t *payload, uint8_t len)
{
    out[0] = FRAME_SYNC;
    out[1] = (uint8_t)type;
    out[2] = arg;
    out[3] = len;
    if (len > 0)
        memcpy(&out[4], payload, len);
    out[4 + len] = frame_crc8(&out[1], 3u + len, 0);
    return (size_t)len + FRAME_OVERHEAD;
}

void frame_rx_init(frame_rx_t *r)
{
    r->len = 0;
    r->end = 0;
    r->crc = 0;
    r->last_ms = 0;
    r->discarded = 0;
}

/* Max LEN for a type from the device, or -1 if the type is unknown. */
static int max_len(uint8_t type)
{
    switch (type) {
    case 'R':
    case 'E':
        return 0;
    case 'A':
    case 'H':
    case 'T':
        return 255;
    default:
        return -1;
    }
}

/* Keeps only the bytes from the first SYNC at index >= from (to the start of buf); empty if there is none. */
static void resync(frame_rx_t *r, size_t from)
{
    const uint8_t *p = (from < r->end) ? memchr(r->buf + from, FRAME_SYNC, r->end - from) : NULL;
    r->len = 0;
    if (p == NULL) {
        r->end = 0;
        return;
    }
    size_t off = (size_t)(p - r->buf);
    memmove(r->buf, p, r->end - off);
    r->end -= off;
}

enum { STEP_MORE, STEP_FRAME, STEP_REJECT };

/* Processes buf[len] (len < end) as the next byte of the frame in progress. */
static int step(frame_rx_t *r)
{
    size_t idx = r->len;
    uint8_t b = r->buf[idx];

    if (idx == 0) {
        if (b != FRAME_SYNC)
            return STEP_REJECT;     /* cannot happen after resync(); kept for safety */
        r->crc = 0;
        r->len = 1;
        return STEP_MORE;
    }
    if (idx == 1 && max_len(b) < 0)
        return STEP_REJECT;
    if (idx == 3 && b > max_len(r->buf[1]))
        return STEP_REJECT;
    if (idx < 4 || idx + 1 < (size_t)r->buf[3] + FRAME_OVERHEAD) {
        r->crc = frame_crc8(&b, 1, r->crc);
        r->len = idx + 1;
        return STEP_MORE;
    }
    /* last byte: CRC */
    return (b == r->crc) ? STEP_FRAME : STEP_REJECT;
}

bool frame_rx_byte(frame_rx_t *r, uint8_t b, uint32_t now_ms, frame_t *out)
{
    if (r->end > 0 && (uint32_t)(now_ms - r->last_ms) > FRAME_GAP_MS) {
        r->discarded++;
        r->len = 0;
        r->end = 0;
    }
    r->last_ms = now_ms;
    if (r->end == 0 && b != FRAME_SYNC)
        return false;               /* hunting: noise between frames */
    r->buf[r->end++] = b;
    return frame_rx_next(r, now_ms, out);
}

bool frame_rx_next(frame_rx_t *r, uint32_t now_ms, frame_t *out)
{
    (void)now_ms;
    while (r->len < r->end) {
        int st = step(r);
        if (st == STEP_MORE)
            continue;
        if (st == STEP_FRAME) {
            out->type = (char)r->buf[1];
            out->arg = r->buf[2];
            out->len = r->buf[3];
            memcpy(out->payload, &r->buf[4], out->len);
            resync(r, r->len + 1);  /* bytes after the frame stay pending for the next call */
            return true;
        }
        r->discarded++;
        resync(r, 1);
    }
    return false;
}
