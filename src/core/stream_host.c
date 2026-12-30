#include <string.h>

#include "mp3pw/stream_host.h"

#define SH_PROTO_VERSION 1

static bool in_stream(sh_state_t s)
{
    return s >= SH_STARTING;
}

static void queue_cmd(stream_host_t *h, char code, const uint8_t *arg, uint8_t n)
{
    h->cmd[0] = (uint8_t)code;
    if (n)
        memcpy(&h->cmd[1], arg, n);
    h->cmd_len = (uint8_t)(1 + n);
}

void sh_init(stream_host_t *h, const sh_source_t *src, uint32_t now_ms)
{
    memset(h, 0, sizeof *h);
    h->src = src;
    h->state = SH_NO_DEVICE;
    frame_rx_init(&h->rx);
    queue_cmd(h, 'I', NULL, 0);
    h->info_sent_ms = now_ms;
    h->info_pending = true;
    h->last_now_ms = now_ms;
}

/* payload = {proto, N, W, fw...} */
static bool parse_info(stream_host_t *h, const uint8_t *p, uint8_t len)
{
    if (len < 3 || p[0] != SH_PROTO_VERSION || p[1] == 0 || p[2] == 0 || p[2] > SH_MAX_W)
        return false;
    h->n = p[1];
    h->w = p[2];
    uint8_t fl = (uint8_t)(len - 3);
    if (fl > sizeof h->fw - 1)
        fl = sizeof h->fw - 1;
    memcpy(h->fw, &p[3], fl);
    h->fw[fl] = 0;
    return true;
}

static void device_known(stream_host_t *h)
{
    if (h->state == SH_NO_DEVICE)
        h->state = SH_IDLE;
    h->info_pending = false;
    if (h->cmd_len && h->cmd[0] == 'I')
        h->cmd_len = 0;
}

static void add_request(stream_host_t *h, uint8_t s)
{
    if (h->state == SH_STARTING) {
        /* only A P starts the stream; requests of the old stream can still arrive (next track) */
        h->ignored++;
        return;
    }
    if (!in_stream(h->state)) {
        h->ignored++;
        return;
    }
    for (uint8_t i = 0; i < h->want_n; i++)
        if (h->want[i] == s)
            return;
    if (h->want_n >= SH_MAX_W) {
        h->ignored++;
        return;
    }
    h->want[h->want_n++] = s;
}

static void handle_frame(stream_host_t *h, const frame_t *f)
{
    switch (f->type) {
    case 'H':
        if (in_stream(h->state)) {
            h->device_resets++;
            h->state = SH_IDLE;
            h->want_n = 0;
            h->cmd_len = 0;
            h->await_code = 0;
        }
        h->waiting = false;
        if (parse_info(h, f->payload, f->len))
            device_known(h);
        break;
    case 'A': {
        if (f->len < 1)
            break;
        uint8_t res = f->payload[0];
        h->last_result = res;
        if (f->arg == 'X')
            h->x_outstanding = false;
        if (f->arg == 'P' && h->x_outstanding)
            break;                    /* answer of an older P: the device answers in order, A X follows */
        if (f->arg == h->await_code)
            h->await_code = 0;
        switch (f->arg) {
        case 'I':
            if (res == 0 && parse_info(h, f->payload + 1, (uint8_t)(f->len - 1)))
                device_known(h);
            break;
        case 'P':
            if (h->state == SH_STARTING)
                h->state = (res == 0) ? SH_STREAMING : SH_IDLE;
            break;
        case 'X':
            h->waiting = false;   /* sh_stop already went to IDLE; a late A X must not touch a new stream */
            break;
        case 'S':
            if (res == 0) {
                uint8_t n = (uint8_t)(f->len - 1);
                if (n > sizeof h->status)
                    n = sizeof h->status;
                memcpy(h->status, f->payload + 1, n);
                h->status_len = n;
            }
            break;
        default:
            break;
        }
        break;
    }
    case 'E':
        /* only the E of the F just sent counts; a late E of an older stream is ignored */
        if (h->state == SH_FINISHING && h->chunks && f->arg == (uint8_t)(h->chunks - 1)) {
            h->ends++;
            h->state = SH_IDLE;
            h->want_n = 0;
            h->waiting = false;
        }
        break;
    case 'R':
        add_request(h, f->arg);
        break;
    default:
        break;
    }
}

void sh_rx(stream_host_t *h, const uint8_t *data, uint32_t n, uint32_t now_ms)
{
    frame_t f;
    h->last_now_ms = now_ms;
    for (uint32_t i = 0; i < n; i++) {
        if (frame_rx_byte(&h->rx, data[i], now_ms, &f)) {
            handle_frame(h, &f);
            while (frame_rx_next(&h->rx, now_ms, &f))
                handle_frame(h, &f);
        }
    }
}

void sh_tick(stream_host_t *h, uint32_t now_ms)
{
    if ((int32_t)(now_ms - h->last_now_ms) < 0)
        now_ms = h->last_now_ms;       /* never let time run backwards (stamp taken before the last rx) */
    h->last_now_ms = now_ms;
    if (h->x_outstanding && (uint32_t)(now_ms - h->x_sent_ms) >= SH_CMD_TRIES * SH_CMD_RETRY_MS)
        h->x_outstanding = false;      /* no answer to X: do not wait for it any longer */
    if (h->await_code && h->cmd_len == 0 && (uint32_t)(now_ms - h->await_sent_ms) >= SH_CMD_RETRY_MS) {
        if (h->await_code == 'P' && h->state != SH_STARTING) {
            h->await_code = 0;                 /* the stream runs: nothing to repeat */
        } else if (h->await_code != 'P' && h->await_tries >= SH_CMD_TRIES) {
            h->cmd_failures++;     /* P never gives up: it is repeated until A P, sh_stop, H or a refusal */
            h->await_code = 0;
        } else {
            if (h->await_code == 'P') {
                h->next = 0;
                h->want_n = 0;
            }
            queue_cmd(h, (char)h->await_code, h->await_arg, h->await_arg_len);
        }
    }
    if (h->state == SH_NO_DEVICE && h->cmd_len == 0 && (uint32_t)(now_ms - h->info_sent_ms) >= SH_INFO_RETRY_MS) {
        queue_cmd(h, 'I', NULL, 0);
        h->info_sent_ms = now_ms;
        h->info_pending = true;
    }
}

static void pop_want(stream_host_t *h)
{
    if (h->want_n) {
        memmove(h->want, h->want + 1, (size_t)h->want_n - 1);
        h->want_n--;
    }
}

enum { SERVE_WAIT, SERVE_FRAME, SERVE_DROP };

/* Serves the head request s. SERVE_FRAME: *len = frame size; SERVE_WAIT: source lacks data. */
static int serve(stream_host_t *h, uint8_t s, uint8_t *out, uint32_t *len)
{
    const sh_source_t *src = h->src;
    uint32_t n = h->n, w = h->w;
    uint8_t tmp[SH_MAX_N + 1];
    bool comp = src->complete(src->ctx);
    uint32_t total = 0;
    if (comp) {
        total = src->total(src->ctx);
        h->chunks = total ? (uint32_t)(((uint64_t)total + n - 1) / n) : 1;
    }
    uint8_t ahead = (uint8_t)(s - (uint8_t)h->next);
    bool finished = comp && h->next >= h->chunks;

    if (!finished && ahead < w) {
        uint32_t k = h->next, start = k * n, l;
        bool last = false;
        if (comp) {
            last = ((uint64_t)(k + 1) * n >= total);
            l = last ? total - start : n;
            if (src->read(src->ctx, start, tmp, l) != l)
                return SERVE_WAIT;
        } else {
            /* one byte beyond the chunk proves it is not the last one */
            l = n;
            if (src->read(src->ctx, start, tmp, n + 1) < n + 1)
                return SERVE_WAIT;
        }
        *len = (uint32_t)frame_build(out, last ? 'F' : 'D', (uint8_t)k, tmp, (uint8_t)l);
        h->next++;
        h->sent_new++;
        src->release(src->ctx, (k + 1 > w ? k + 1 - w : 0) * n);
        if (ahead == 0)
            pop_want(h);
        if (last && h->state == SH_STREAMING)
            h->state = SH_FINISHING;
        return SERVE_FRAME;
    }

    /* one of the last w chunks sent: send it again */
    for (uint32_t j = 1; j <= w && j <= h->next; j++) {
        uint32_t k = h->next - j;
        if ((uint8_t)k != s)
            continue;
        uint32_t start = k * n, l = n;
        bool last = false;
        if (comp && (uint64_t)(k + 1) * n >= total) {
            last = true;
            l = total - start;
        }
        if (src->read(src->ctx, start, tmp, l) != l)
            break;
        *len = (uint32_t)frame_build(out, last ? 'F' : 'D', s, tmp, (uint8_t)l);
        h->resent++;
        pop_want(h);
        return SERVE_FRAME;
    }
    h->ignored++;
    pop_want(h);
    return SERVE_DROP;
}

uint32_t sh_next_frame(stream_host_t *h, uint8_t *out)
{
    if (h->cmd_len) {
        uint32_t n = (uint32_t)frame_build(out, 'C', h->cmd[0], &h->cmd[1], (uint8_t)(h->cmd_len - 1));
        if (h->cmd[0] == 'X') {
            h->x_outstanding = true;
            h->x_sent_ms = h->last_now_ms;
        }
        if (h->cmd[0] != 'I') {                /* I has its own repeat (sh_tick, no device yet) */
            uint8_t al = (uint8_t)(h->cmd_len - 1);
            if (h->await_code != h->cmd[0])
                h->await_tries = 0;
            h->await_code = h->cmd[0];
            h->await_arg_len = al > sizeof h->await_arg ? (uint8_t)sizeof h->await_arg : al;
            memcpy(h->await_arg, &h->cmd[1], h->await_arg_len);
            h->await_tries++;
            h->await_sent_ms = h->last_now_ms;
        }
        h->cmd_len = 0;
        return n;
    }
    while (h->want_n && in_stream(h->state)) {
        uint32_t len = 0;
        int r = serve(h, h->want[0], out, &len);
        if (r == SERVE_WAIT) {
            if (!h->waiting) {
                h->waiting = true;
                h->underrun_waits++;
            }
            return 0;
        }
        if (r == SERVE_FRAME) {
            h->waiting = false;
            return len;
        }
    }
    return 0;
}

bool sh_play(stream_host_t *h)
{
    /* P implies stop on the device (contract 4.2/1): allowed from any state with a device. A pending or awaited
       X is superseded. */
    if (h->state == SH_NO_DEVICE)
        return false;
    if (h->cmd_len && h->cmd[0] == 'X')
        h->cmd_len = 0;
    if (h->await_code == 'X')
        h->await_code = 0;
    if (h->cmd_len || h->await_code)
        return false;
    h->sent_new = h->resent = h->ignored = h->ends = h->underrun_waits = 0;
    h->want_n = 0;
    h->next = 0;
    h->chunks = 0;
    h->waiting = false;
    queue_cmd(h, 'P', NULL, 0);
    h->state = SH_STARTING;
    return true;
}

bool sh_stop(stream_host_t *h)
{
    if (!in_stream(h->state))
        return false;
    h->cmd_len = 0;                            /* stop supersedes whatever is pending or awaited */
    h->await_code = 0;
    queue_cmd(h, 'X', NULL, 0);
    h->state = SH_IDLE;
    h->want_n = 0;
    h->waiting = false;
    return true;
}

bool sh_pause(stream_host_t *h, bool on)
{
    if (h->cmd_len || h->await_code)
        return false;
    if (on && h->state == SH_STREAMING)
        h->state = SH_PAUSED;
    else if (!on && h->state == SH_PAUSED)
        h->state = SH_STREAMING;
    else
        return false;
    uint8_t v = on ? 1 : 0;
    queue_cmd(h, 'Z', &v, 1);
    return true;
}

bool sh_volume(stream_host_t *h, uint8_t db)
{
    if (h->cmd_len || h->await_code || h->state == SH_NO_DEVICE)
        return false;
    h->volume = db;
    queue_cmd(h, 'V', &db, 1);
    return true;
}

bool sh_query_status(stream_host_t *h)
{
    if (h->cmd_len || h->await_code || h->state == SH_NO_DEVICE)
        return false;
    queue_cmd(h, 'S', NULL, 0);
    return true;
}

const char *sh_state_name(sh_state_t s)
{
    switch (s) {
    case SH_NO_DEVICE: return "no device";
    case SH_IDLE:      return "idle";
    case SH_STARTING:  return "starting";
    case SH_STREAMING: return "streaming";
    case SH_PAUSED:    return "paused";
    case SH_FINISHING: return "finishing";
    }
    return "?";
}
