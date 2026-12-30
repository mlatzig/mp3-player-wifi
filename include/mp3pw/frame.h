#ifndef MP3PW_FRAME_H
#define MP3PW_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FRAME_SYNC      0xA5
#define FRAME_MAX_LEN   255
#define FRAME_OVERHEAD  5          /* SYNC TYPE ARG LEN ... CRC */
#define FRAME_GAP_MS    2          /* max gap between two bytes of one frame */

/* CRC-8 Dallas/Maxim (poly 0x31 reflected = 0x8C, init 0, no final XOR); check "123456789" = 0xA1 */
uint8_t frame_crc8(const uint8_t *p, size_t n, uint8_t crc);
/* Writes SYNC TYPE ARG LEN PAYLOAD CRC to out (needs len + FRAME_OVERHEAD bytes); returns the frame size */
size_t frame_build(uint8_t *out, char type, uint8_t arg, const uint8_t *payload, uint8_t len);

typedef struct {
    char type;
    uint8_t arg;
    uint8_t len;
    uint8_t payload[FRAME_MAX_LEN];
} frame_t;

/* Receiver for frames from the device (types R A H E T; max LEN per type: R 0, A 255, H 255, E 0, T 255).
   Implements the receiver rules of the contract §2: hunt SYNC, reject unknown TYPE / too long LEN (resume at the
   byte after the rejected SYNC), gap > FRAME_GAP_MS inside a frame -> discard, CRC mismatch -> discard. */
typedef struct {
    uint8_t buf[FRAME_MAX_LEN + FRAME_OVERHEAD];
    size_t len;
    uint32_t last_ms;
    uint32_t discarded;
    size_t end;        /* bytes held in buf; len of them are processed (rest = replay after a resync) */
    uint8_t crc;       /* running CRC over TYPE ARG LEN PAYLOAD of the frame in progress */
} frame_rx_t;

/* Cost per call: O(1) per processed byte; a resync compacts once (memchr + memmove, <= 260 bytes) and replays the
   kept bytes, so a call never costs more than about 260 byte steps. */
void frame_rx_init(frame_rx_t *r);
/* Feeds one byte received at now_ms; returns true and fills *out when a complete valid frame ended with it */
bool frame_rx_byte(frame_rx_t *r, uint8_t b, uint32_t now_ms, frame_t *out);
/* frame_rx_byte returns at most one frame per call. After a resync several frames can be buffered: call
   `while (frame_rx_next(...))` after every frame_rx_byte to drain them (no new byte needed). */
bool frame_rx_next(frame_rx_t *r, uint32_t now_ms, frame_t *out);

#endif
