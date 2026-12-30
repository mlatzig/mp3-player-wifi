#include <string.h>

#include "mp3pw/ring.h"

/* size is a power of two (not asserted, the caller's contract); buf index = pos & (size - 1). Positions are
   absolute 32-bit offsets, so all distances use uint32 wrap arithmetic (correct while a distance is < 2^31). */

static uint32_t load_head(const ring_t *r)
{
    return __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
}

static uint32_t load_tail(const ring_t *r)
{
    return __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
}

/* Copies n bytes between buf (ring memory at absolute offset pos) and data, in up to two pieces */
static void copy_in(ring_t *r, uint32_t pos, const uint8_t *data, uint32_t n)
{
    uint32_t idx = pos & (r->size - 1);
    uint32_t first = r->size - idx;
    if (first > n)
        first = n;
    memcpy(r->buf + idx, data, first);
    memcpy(r->buf, data + first, n - first);
}

static void copy_out(const ring_t *r, uint32_t pos, uint8_t *dst, uint32_t n)
{
    uint32_t idx = pos & (r->size - 1);
    uint32_t first = r->size - idx;
    if (first > n)
        first = n;
    memcpy(dst, r->buf + idx, first);
    memcpy(dst + first, r->buf, n - first);
}

void ring_init(ring_t *r, uint8_t *buf, uint32_t size)
{
    r->buf = buf;
    r->size = size;
    r->head = 0;
    r->tail = 0;
}

void ring_reset(ring_t *r)
{
    __atomic_store_n(&r->tail, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&r->head, 0, __ATOMIC_RELEASE);
}

uint32_t ring_free(const ring_t *r)
{
    return r->size - (__atomic_load_n(&r->head, __ATOMIC_RELAXED) - load_tail(r));
}

uint32_t ring_head(const ring_t *r)
{
    return load_head(r);
}

uint32_t ring_tail(const ring_t *r)
{
    return load_tail(r);
}

uint32_t ring_write(ring_t *r, const uint8_t *data, uint32_t n)
{
    uint32_t head = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
    uint32_t free_bytes = r->size - (head - load_tail(r));
    if (n > free_bytes)
        n = free_bytes;
    copy_in(r, head, data, n);
    __atomic_store_n(&r->head, head + n, __ATOMIC_RELEASE);
    return n;
}

uint32_t ring_read(const ring_t *r, uint32_t off, uint8_t *dst, uint32_t n)
{
    uint32_t tail = load_tail(r);
    uint32_t head = load_head(r);
    if (off - tail > head - tail)   /* off before tail or beyond head */
        return 0;
    if (n > head - off)             /* range runs past head */
        return 0;
    copy_out(r, off, dst, n);
    return n;
}

void ring_release(ring_t *r, uint32_t off)
{
    uint32_t tail = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    uint32_t avail = load_head(r) - tail;
    uint32_t d = off - tail;
    if (d == 0 || d >= 0x80000000u)  /* nothing new, or behind tail */
        return;
    if (d > avail)                   /* beyond head: clamp */
        d = avail;
    __atomic_store_n(&r->tail, tail + d, __ATOMIC_RELEASE);
}
