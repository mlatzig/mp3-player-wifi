#ifndef MP3PW_RING_H
#define MP3PW_RING_H

#include <stddef.h>
#include <stdint.h>

/* Single producer (main loop: ring_write) / single consumer (interrupt: ring_read, ring_release) byte ring.
   Positions are absolute 32-bit stream offsets (wrap-safe arithmetic); size must be a power of two.
   head = end of written data, tail = start of data still needed. Index updates use __atomic release/acquire. */
typedef struct {
    uint8_t *buf;
    uint32_t size;
    uint32_t head;
    uint32_t tail;
} ring_t;

void ring_init(ring_t *r, uint8_t *buf, uint32_t size);
/* Restarts at offset 0 (empty); only while the consumer is idle */
void ring_reset(ring_t *r);
uint32_t ring_free(const ring_t *r);
uint32_t ring_head(const ring_t *r);
uint32_t ring_tail(const ring_t *r);
/* Appends up to n bytes; returns the number written (limited by free space) */
uint32_t ring_write(ring_t *r, const uint8_t *data, uint32_t n);
/* Copies n bytes starting at absolute offset off; returns 0 if [off, off+n) is not fully inside [tail, head) */
uint32_t ring_read(const ring_t *r, uint32_t off, uint8_t *dst, uint32_t n);
/* Bytes before off are no longer needed (off is clamped to [tail, head]) */
void ring_release(ring_t *r, uint32_t off);

#endif
