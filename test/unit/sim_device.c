#include "sim_device.h"

#include <stdlib.h>
#include <string.h>

#include "mp3pw/frame.h"
#include "mp3pw/stream_host.h"

#define DEV_N        128
#define DEV_W        8
#define BAUD         921600.0
#define GAP_S        0.002
#define T_RETRY_S    0.030
#define DT           0.0001      /* 0.1 ms steps */
#define MAX_REQ      64
#define LINE_CAP     (1u << 17)
#define DELAY_CAP    (1u << 16)

/* ---- pseudo random numbers (xorshift32) ---- */

typedef struct { uint32_t s; } rng_t;

static void rng_seed(rng_t *r, uint32_t seed)
{
    r->s = seed * 2654435761u + 0x9E3779B9u;
    if (r->s == 0)
        r->s = 1;
    for (int i = 0; i < 8; i++) {
        r->s ^= r->s << 13;
        r->s ^= r->s >> 17;
        r->s ^= r->s << 5;
    }
}

static uint32_t rng_u32(rng_t *r)
{
    r->s ^= r->s << 13;
    r->s ^= r->s >> 17;
    r->s ^= r->s << 5;
    return r->s;
}

static double rng_unit(rng_t *r)
{
    return (rng_u32(r) >> 8) / 16777216.0;
}

/* ---- one UART direction ---- */

typedef struct {
    double byte_time, p_flip, p_drop, credit;
    rng_t *rng;
    uint8_t *q;
    size_t head, tail;
} line_t;

static void line_init(line_t *l, double p_flip, double p_drop, rng_t *rng)
{
    memset(l, 0, sizeof *l);
    l->byte_time = 10.0 / BAUD;
    l->p_flip = p_flip;
    l->p_drop = p_drop;
    l->rng = rng;
    l->q = malloc(LINE_CAP);
}

static void line_write(line_t *l, const uint8_t *d, size_t n)
{
    if (l->tail + n > LINE_CAP) {
        memmove(l->q, l->q + l->head, l->tail - l->head);
        l->tail -= l->head;
        l->head = 0;
    }
    if (l->tail + n > LINE_CAP)
        n = LINE_CAP - l->tail;     /* overflow: bytes lost (never seen in the scenarios) */
    memcpy(l->q + l->tail, d, n);
    l->tail += n;
}

static size_t line_deliver(line_t *l, double dt, uint8_t *out, size_t outcap)
{
    size_t qlen = l->tail - l->head;
    l->credit += dt / l->byte_time;
    if (l->credit > (double)qlen + 1)
        l->credit = (double)qlen + 1;
    size_t cnt = (size_t)l->credit;
    if (cnt > qlen)
        cnt = qlen;
    if (cnt > outcap)
        cnt = outcap;
    l->credit -= (double)cnt;
    size_t o = 0;
    for (size_t i = 0; i < cnt; i++) {
        uint8_t b = l->q[l->head + i];
        double r = rng_unit(l->rng);
        if (r < l->p_drop)
            continue;
        if (r < l->p_drop + l->p_flip)
            b ^= (uint8_t)(1u << (rng_u32(l->rng) & 7));
        out[o++] = b;
    }
    l->head += cnt;
    if (l->head == l->tail)
        l->head = l->tail = 0;
    return o;
}

/* ---- device side frame receiver (types D F C), receiver rules of the contract section 2 ---- */

typedef struct {
    char type;
    uint8_t arg, len;
    uint8_t payload[255];
} sframe_t;

typedef struct {
    uint8_t buf[320];
    size_t len;
    double last_t;
    uint32_t discarded;
    bool v1;        /* device v1 rules: whole-frame drop on CRC error, length rules at the header */
} dparser_t;

static void dp_drop(dparser_t *p, size_t n)
{
    memmove(p->buf, p->buf + n, p->len - n);
    p->len -= n;
}

static void dp_feed(dparser_t *p, const uint8_t *data, size_t n, double now,
                    void (*cb)(void *, const sframe_t *), void *ctx)
{
    if (p->len && now - p->last_t > GAP_S) {
        p->len = 0;
        p->discarded++;
    }
    if (n)
        p->last_t = now;
    for (size_t i = 0; i < n; i++) {
        p->buf[p->len++] = data[i];
        while (p->len) {
            if (p->buf[0] != FRAME_SYNC) {
                size_t j = 1;
                while (j < p->len && p->buf[j] != FRAME_SYNC)
                    j++;
                dp_drop(p, j);
                continue;
            }
            if (p->len < 4)
                break;
            char t = (char)p->buf[1];
            size_t length = p->buf[3];
            bool bad_hdr = t != 'D' && t != 'F' && t != 'C';
            if (p->v1 && !bad_hdr)
                bad_hdr = (t == 'D' && length != DEV_N) || (t == 'F' && length > DEV_N) || (t == 'C' && length > 8);
            if (bad_hdr) {
                dp_drop(p, 1);
                p->discarded++;
                continue;
            }
            size_t total = 5 + length;
            if (p->len < total)
                break;
            if (frame_crc8(p->buf + 1, 3 + length, 0) != p->buf[4 + length]) {
                dp_drop(p, p->v1 ? total : 1);     /* v1: no re-scan inside the destroyed frame (contract 5) */
                p->discarded++;
                continue;
            }
            sframe_t f;
            f.type = t;
            f.arg = p->buf[2];
            f.len = (uint8_t)length;
            memcpy(f.payload, p->buf + 4, length);
            dp_drop(p, total);
            cb(ctx, &f);
        }
    }
}

/* ---- the device ---- */

typedef struct {
    uint8_t data[255];
    uint8_t len;
    bool full;
} slot_t;

typedef struct {
    uint32_t n, w;
    double rate;
    line_t *to_host;
    dparser_t parser;
    uint8_t *out;
    size_t out_len, out_cap;
    bool done, paused, active, lose_a_p;
    uint32_t underruns, repeats;
    /* per stream */
    slot_t slots[DEV_W];
    uint32_t base, pos;
    uint32_t req_k[MAX_REQ];
    double req_t[MAX_REQ];
    int req_n;
    int64_t final;
    bool started, in_gap;
    double budget;
    double now;
} sdev_t;

static void dev_send(sdev_t *d, char type, uint8_t arg, const uint8_t *p, uint8_t len)
{
    uint8_t f[FRAME_MAX_LEN + FRAME_OVERHEAD];
    size_t n = frame_build(f, type, arg, p, len);
    line_write(d->to_host, f, n);
}

static void dev_stream_reset(sdev_t *d)
{
    memset(d->slots, 0, sizeof d->slots);
    d->base = d->pos = 0;
    d->req_n = 0;
    d->final = -1;
    d->started = d->in_gap = false;
    d->budget = 0.0;
}

static int req_find(const sdev_t *d, uint32_t k)
{
    for (int i = 0; i < d->req_n; i++)
        if (d->req_k[i] == k)
            return i;
    return -1;
}

static void dev_request(sdev_t *d, uint32_t k, double now)
{
    int i = req_find(d, k);
    if (i < 0 && d->req_n < MAX_REQ) {
        i = d->req_n++;
        d->req_k[i] = k;
    }
    if (i >= 0)
        d->req_t[i] = now;
    dev_send(d, 'R', (uint8_t)k, NULL, 0);
}

static void req_remove(sdev_t *d, int i)
{
    memmove(&d->req_k[i], &d->req_k[i + 1], (size_t)(d->req_n - i - 1) * sizeof d->req_k[0]);
    memmove(&d->req_t[i], &d->req_t[i + 1], (size_t)(d->req_n - i - 1) * sizeof d->req_t[0]);
    d->req_n--;
}

static void dev_hello_payload(const sdev_t *d, uint8_t *p, uint8_t *len)
{
    p[0] = 1;
    p[1] = (uint8_t)d->n;
    p[2] = (uint8_t)d->w;
    p[3] = 'S';
    p[4] = 'I';
    p[5] = 'M';
    *len = 6;
}

static void dev_on_frame(void *ctx, const sframe_t *f)
{
    sdev_t *d = ctx;
    double now = d->now;
    if (f->type == 'C') {
        uint8_t p[24];
        uint8_t len;
        switch (f->arg) {
        case 'I':
            p[0] = 0;
            dev_hello_payload(d, p + 1, &len);
            dev_send(d, 'A', 'I', p, (uint8_t)(len + 1));
            break;
        case 'P':
            dev_stream_reset(d);
            d->out_len = 0;             /* a repeated P starts over, nothing is appended */
            d->done = d->paused = false;
            d->active = true;
            p[0] = 0;
            if (d->lose_a_p)
                d->lose_a_p = false;    /* this answer is lost on the line */
            else
                dev_send(d, 'A', 'P', p, 1);
            for (uint32_t k = 0; k < d->w; k++)
                dev_request(d, k, now);
            break;
        case 'X':
            dev_stream_reset(d);
            d->active = false;
            p[0] = 0;
            dev_send(d, 'A', 'X', p, 1);
            break;
        case 'Z':
            if (!d->active) {
                p[0] = 3;               /* not possible now: idle */
            } else if (f->len == 1 && f->payload[0] <= 1) {
                d->paused = f->payload[0] == 1;
                p[0] = 0;
            } else {
                p[0] = 2;
            }
            dev_send(d, 'A', 'Z', p, 1);
            break;
        case 'V':
            p[0] = (f->len == 1) ? 0 : 2;
            dev_send(d, 'A', 'V', p, 1);
            break;
        case 'S': {
            uint32_t slots = 0;
            for (uint32_t i = 0; i < d->w; i++)
                slots += d->slots[i].full;
            memset(p, 0, 22);           /* result + 21 bytes (1.1d layout), diagnosis counters zero */
            p[1] = !d->active ? 0 : d->done ? 4 : (d->started ? (d->paused ? 3 : 2) : 1);
            p[2] = (uint8_t)slots;
            p[3] = (uint8_t)d->underruns;
            p[4] = (uint8_t)(d->underruns >> 8);
            p[5] = (uint8_t)d->parser.discarded;
            p[6] = (uint8_t)(d->parser.discarded >> 8);
            p[7] = (uint8_t)d->repeats;
            p[8] = (uint8_t)(d->repeats >> 8);
            dev_send(d, 'A', 'S', p, 22);
            break;
        }
        default:
            p[0] = 1;
            dev_send(d, 'A', f->arg, p, 1);
            break;
        }
    } else if (f->type == 'D' || f->type == 'F') {
        if (f->type == 'D' && f->len != d->n)
            return;
        for (int i = 0; i < d->req_n; i++) {
            uint32_t k = d->req_k[i];
            slot_t *s = &d->slots[k % d->w];
            if ((uint8_t)k == f->arg && !s->full) {
                memcpy(s->data, f->payload, f->len);
                s->len = f->len;
                s->full = true;
                req_remove(d, i);
                if (f->type == 'F') {
                    d->final = k;
                    for (int j = 0; j < d->req_n;) {
                        if (d->req_k[j] > k)
                            req_remove(d, j);
                        else
                            j++;
                    }
                }
                break;
            }
        }
    }
}

static void dev_receive(sdev_t *d, const uint8_t *data, size_t n, double now)
{
    d->now = now;
    dp_feed(&d->parser, data, n, now, dev_on_frame, d);
}

static void dev_tick(sdev_t *d, double now, double dt)
{
    d->now = now;
    for (int i = 0; i < d->req_n; i++) {
        if (now - d->req_t[i] >= T_RETRY_S) {
            d->repeats++;
            dev_request(d, d->req_k[i], now);   /* updates the time in place */
        }
    }
    if (d->done)
        return;
    if (!d->started) {
        bool full = true;
        for (uint32_t i = 0; i < d->w; i++)
            full = full && d->slots[i].full;
        if (full || d->final >= 0)
            d->started = true;
        else
            return;
    }
    if (d->paused)
        return;
    d->budget += d->rate * dt;
    while (d->budget >= 1) {
        slot_t *s = &d->slots[d->base % d->w];
        if (!s->full) {
            if (!d->in_gap) {
                d->underruns++;
                d->in_gap = true;
            }
            d->budget = 0;
            return;
        }
        d->in_gap = false;
        uint32_t take = (uint32_t)d->budget;
        if (take > s->len - d->pos)
            take = s->len - d->pos;
        if (d->out_len + take > d->out_cap)
            take = (uint32_t)(d->out_cap - d->out_len);   /* never happens for valid runs */
        memcpy(d->out + d->out_len, s->data + d->pos, take);
        d->out_len += take;
        d->pos += take;
        d->budget -= take;
        if (d->pos >= s->len) {
            s->full = false;
            if ((int64_t)d->base == d->final) {
                dev_send(d, 'E', (uint8_t)d->base, NULL, 0);
                d->done = true;
                return;
            }
            d->base++;
            d->pos = 0;
            uint32_t ahead = d->base + d->w - 1;
            if (d->final < 0 && req_find(d, ahead) < 0)
                dev_request(d, ahead, now);
        }
    }
}

/* hardware reset of the device: all state gone, sends H */
static void dev_hw_reset(sdev_t *d)
{
    dev_stream_reset(d);
    d->out_len = 0;
    d->done = d->paused = d->active = false;
    uint8_t p[8], len;
    dev_hello_payload(d, p, &len);
    dev_send(d, 'H', 0, p, len);
}

/* ---- source over an array ---- */

typedef struct {
    const uint8_t *data;
    uint32_t size, feed_rate_kbs;
    const double *now;
    uint32_t released, bad_reads;
} sim_src_t;

static uint32_t src_avail(const sim_src_t *s)
{
    if (s->feed_rate_kbs == 0)
        return s->size;
    double a = *s->now * s->feed_rate_kbs * 1024.0;
    return a >= s->size ? s->size : (uint32_t)a;
}

static uint32_t src_read(void *ctx, uint32_t off, uint8_t *dst, uint32_t n)
{
    sim_src_t *s = ctx;
    if (off < s->released)
        s->bad_reads++;
    uint32_t a = src_avail(s);
    if (off >= a)
        return 0;
    if (n > a - off)
        n = a - off;
    memcpy(dst, s->data + off, n);
    return n;
}

static bool src_complete(void *ctx)
{
    sim_src_t *s = ctx;
    return src_avail(s) >= s->size;
}

static uint32_t src_total(void *ctx)
{
    return ((sim_src_t *)ctx)->size;
}

static void src_release(void *ctx, uint32_t off)
{
    sim_src_t *s = ctx;
    if (off > s->released)
        s->released = off;
}

/* ---- the run ---- */

typedef struct { double due; uint8_t b; } delayed_t;

sim_result_t sim_run(const sim_case_t *c)
{
    sim_result_t res;
    memset(&res, 0, sizeof res);
    res.bad_chunks = UINT32_MAX;

    rng_t rng;
    rng_seed(&rng, c->seed);
    uint8_t *data = malloc(c->size ? c->size : 1);
    for (uint32_t i = 0; i < c->size; i++)
        data[i] = (uint8_t)rng_u32(&rng);

    uint8_t *data2 = malloc(c->size ? c->size : 1);      /* stream B for next-track / stop-play */
    if (c->next_track_midway || c->play_stop_play_midway)   /* only then, to keep the other scenarios unchanged */
        for (uint32_t i = 0; i < c->size; i++)
            data2[i] = (uint8_t)rng_u32(&rng);
    const uint8_t *final_data = data;

    line_t to_dev, to_host;
    line_init(&to_dev, c->p_flip, c->p_drop, &rng);
    line_init(&to_host, c->p_flip, c->p_drop, &rng);

    sdev_t *dev = calloc(1, sizeof *dev);
    dev->n = DEV_N;
    dev->w = DEV_W;
    dev->rate = c->kbit * 1000.0 / 8.0;
    dev->to_host = &to_host;
    dev->out_cap = c->size + 1024;
    dev->out = malloc(dev->out_cap);
    dev->final = -1;
    dev->parser.v1 = c->v1_resync;
    dev->lose_a_p = c->lose_a_p;
    uint32_t lose_c_p = c->lose_c_p, p_count = 0;

    double now = 0.0;
    sim_src_t src = { data, c->size, c->feed_rate_kbs, &now, 0, 0 };
    sh_source_t shsrc = { src_read, src_complete, src_total, src_release, &src };
    stream_host_t *host = malloc(sizeof *host);
    sh_init(host, &shsrc, 0);

    uint8_t fb[SH_MAX_N + FRAME_OVERHEAD];
    uint8_t hello[16], hl;
    dev_hello_payload(dev, hello, &hl);
    size_t n = frame_build(fb, 'H', 0, hello, hl);      /* device boot, delivered without line errors */
    sh_rx(host, fb, (uint32_t)n, 0);
    sh_play(host);
    while ((n = sh_next_frame(host, fb)) != 0) {
        if (fb[1] == 'C' && fb[2] == 'P') {
            p_count++;
            if (lose_c_p) {
                lose_c_p--;             /* lost on the line */
                continue;
            }
            if (c->lose_second_p && p_count == 2)
                continue;
        }
        line_write(&to_dev, fb, n);
    }

    delayed_t *dq = malloc(DELAY_CAP * sizeof *dq);
    size_t dq_h = 0, dq_t = 0;
    double last_arrival = -1.0, cur_delay = 0.0, last_due = 0.0;

    double limit = (double)c->size / (c->kbit * 125.0) * 3 + 2;
    if (c->feed_rate_kbs) {
        double l2 = (double)c->size / (c->feed_rate_kbs * 1024.0) * 3 + 2;
        if (l2 > limit)
            limit = l2;
    }
    bool reset_done = false, restarted = false, midway_done = false;

    uint8_t buf[256], hb[256];
    while (!dev->done && now < limit) {
        now += DT;
        size_t got = line_deliver(&to_dev, DT, buf, sizeof buf);
        dev_receive(dev, buf, got, now);

        got = line_deliver(&to_host, DT, buf, sizeof buf);
        if (got) {
            if (now - last_arrival > 0.001) {      /* new burst: new reaction time */
                cur_delay = (c->lat_min_us + rng_unit(&rng) * (c->lat_max_us - c->lat_min_us)) * 1e-6;
            }
            last_arrival = now;
            double due = now + cur_delay;
            if (due < last_due)
                due = last_due;
            last_due = due;
            for (size_t i = 0; i < got && (dq_t - dq_h) < DELAY_CAP; i++) {
                dq[dq_t % DELAY_CAP].due = due;
                dq[dq_t % DELAY_CAP].b = buf[i];
                dq_t++;
            }
        }
        size_t hn = 0;
        while (dq_h < dq_t && dq[dq_h % DELAY_CAP].due <= now && hn < sizeof hb)
            hb[hn++] = dq[dq_h++ % DELAY_CAP].b;
        uint32_t now_ms = (uint32_t)(now * 1000.0);
        if (hn)
            sh_rx(host, hb, (uint32_t)hn, now_ms);
        sh_tick(host, now_ms);

        if (c->reset_device_midway && !reset_done && dev->out_len >= c->size / 2) {
            dev_hw_reset(dev);
            reset_done = true;
        }
        if ((c->next_track_midway || c->play_stop_play_midway) && !midway_done && dev->out_len >= c->size / 2) {
            midway_done = true;
            if (c->play_stop_play_midway) {
                sh_stop(host);
                while ((n = sh_next_frame(host, fb)) != 0)
                    line_write(&to_dev, fb, n);     /* the X frame goes out first */
            }
            src.data = data2;                       /* stream B */
            src.released = 0;
            final_data = data2;
            sh_play(host);
        }
        if (reset_done && !restarted && host->state == SH_IDLE) {
            src.released = 0;
            sh_play(host);
            restarted = true;
        }
        while ((n = sh_next_frame(host, fb)) != 0) {
            if (fb[1] == 'C' && fb[2] == 'P') {
                p_count++;
                if (lose_c_p) {
                    lose_c_p--;         /* lost on the line */
                    continue;
                }
                if (c->lose_second_p && p_count == 2)
                    continue;
            }
            line_write(&to_dev, fb, n);
        }

        dev_tick(dev, now, DT);
    }

    res.done = dev->done;
    if (dev->done) {
        uint32_t bad = 0;
        for (uint32_t k = 0; k < c->size || (k == 0); k += DEV_N) {
            uint32_t want = c->size - k < DEV_N ? c->size - k : DEV_N;
            uint32_t have = dev->out_len > k ? (uint32_t)dev->out_len - k : 0;
            if (have > DEV_N)
                have = DEV_N;
            if (have != want || memcmp(dev->out + k, final_data + k, want) != 0)
                bad++;
            if (c->size == 0)
                break;
        }
        if (dev->out_len != c->size)
            bad += 1000000;     /* wrong total length */
        res.bad_chunks = bad;
    }
    res.underruns = dev->underruns;
    res.host_resent = host->resent;
    res.device_resets = host->device_resets;
    res.release_errors = src.bad_reads;
    res.sim_seconds = now;

    free(dq);
    free(host);
    free(dev->out);
    free(dev);
    free(to_dev.q);
    free(to_host.q);
    free(data2);
    free(data);
    return res;
}
