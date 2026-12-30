#include "mp3pw/radio_net.h"

#include <stdbool.h>
#include <stdint.h>

#include "lwip/dns.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "pico/stdlib.h"

#define RN_POLL_TICKS 2   /* tcp_poll every 2 slow ticks (2 x 500 ms): re-offer held data */

/* One connection at a time (radio closes before it connects again). Callbacks carry no arg: they are removed from
   a pcb before it is closed, so every callback that still arrives belongs to the current connection (s.pcb). */
static struct {
    radio_t *radio;
    struct tcp_pcb *pcb;      /* current connection, NULL = none */
    uint32_t serial;          /* bumped whenever the current connection ends: detects a close from inside radio */
    bool connected;           /* tcp_connect completed */
    bool remote_closed;       /* FIN seen: radio_on_closed once the held data is consumed */
    struct pbuf *held;        /* received, not yet consumed (payload/len already advanced past consumed bytes) */
    struct tcp_pcb *aborted;  /* pcb aborted during the running callback (it must return ERR_ABRT) */
    bool dns_pending;         /* synchronous DNS answer, delivered from radio_net_poll */
    bool dns_ok;
    uint32_t dns_gen;
    uint8_t dns_ip[4];
} s;

static uint32_t now_ms(void)
{
    return to_ms_since_boot(get_absolute_time());
}

static void detach(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
    tcp_err(pcb, NULL);
}

static void drop_held(void)
{
    if (s.held != NULL) {
        pbuf_free(s.held);
        s.held = NULL;
    }
}

/* Forgets the current connection (no further events) and closes its pcb, if still allocated. */
static void conn_end(bool pcb_alive)
{
    struct tcp_pcb *pcb = s.pcb;
    s.pcb = NULL;
    s.serial++;
    s.connected = false;
    s.remote_closed = false;
    drop_held();
    if (pcb != NULL && pcb_alive) {
        detach(pcb);
        if (tcp_close(pcb) != ERR_OK) {
            tcp_abort(pcb);
            s.aborted = pcb;
        }
    }
}

/* Offers the held data to radio until it is consumed or radio takes no more; acknowledges the consumed bytes. A
   remote close is reported once nothing is held any more. */
static void offer(uint32_t now)
{
    struct tcp_pcb *pcb = s.pcb;
    uint32_t ser = s.serial;
    uint32_t done = 0;
    while (s.held != NULL) {
        struct pbuf *q = s.held;
        uint16_t len = q->len;
        if (len == 0) {   /* empty pbuf in the chain */
            s.held = q->next;
            q->next = NULL;
            pbuf_free(q);
            continue;
        }
        uint32_t used = radio_on_data(s.radio, (const uint8_t *)q->payload, len, now);
        if (s.serial != ser)
            return;   /* radio closed this connection (held already freed, pcb detached) */
        if (used > len)
            used = len;
        if (used > 0) {
            s.held = pbuf_free_header(q, (u16_t)used);
            done += used;
        }
        if (used < len)
            break;   /* ring full: offer the rest later */
    }
    while (done > 0) {
        u16_t k = done > 0xFFFFu ? 0xFFFFu : (u16_t)done;
        tcp_recved(pcb, k);
        done -= k;
    }
    if (s.held == NULL && s.remote_closed) {
        conn_end(true);
        radio_on_closed(s.radio, now);
    }
}

static err_t cb_result(struct tcp_pcb *tpcb)
{
    if (s.aborted == tpcb) {
        s.aborted = NULL;
        return ERR_ABRT;
    }
    return ERR_OK;
}

static err_t on_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    (void)arg;
    if (tpcb != s.pcb || (p != NULL && err != ERR_OK)) {   /* not expected: drop */
        if (p != NULL) {
            tcp_recved(tpcb, p->tot_len);
            pbuf_free(p);
        }
        return ERR_OK;
    }
    s.aborted = NULL;
    if (p == NULL)
        s.remote_closed = true;
    else if (s.held != NULL)
        pbuf_cat(s.held, p);
    else
        s.held = p;
    offer(now_ms());
    return cb_result(tpcb);
}

static err_t on_poll(void *arg, struct tcp_pcb *tpcb)
{
    (void)arg;
    if (tpcb != s.pcb)
        return ERR_OK;
    s.aborted = NULL;
    if (s.held != NULL || s.remote_closed)
        offer(now_ms());
    return cb_result(tpcb);
}

static err_t on_connected(void *arg, struct tcp_pcb *tpcb, err_t err)
{
    (void)arg;
    (void)err;   /* always ERR_OK: failures arrive through on_err */
    if (tpcb != s.pcb)
        return ERR_OK;
    s.aborted = NULL;
    s.connected = true;
    radio_on_connected(s.radio, true, now_ms());
    return cb_result(tpcb);
}

/* The pcb is already freed by lwIP */
static void on_err(void *arg, err_t err)
{
    (void)arg;
    (void)err;
    if (s.pcb == NULL)
        return;
    bool was_connected = s.connected;
    conn_end(false);
    if (was_connected)
        radio_on_closed(s.radio, now_ms());
    else
        radio_on_connected(s.radio, false, now_ms());
}

static void on_dns(const char *name, const ip_addr_t *ipaddr, void *arg)
{
    (void)name;
    uint32_t gen = (uint32_t)(uintptr_t)arg;
    uint8_t ip[4] = {0, 0, 0, 0};
    bool ok = ipaddr != NULL && IP_IS_V4(ipaddr);
    if (ok) {
        const ip4_addr_t *a = ip_2_ip4(ipaddr);
        ip[0] = ip4_addr1(a);
        ip[1] = ip4_addr2(a);
        ip[2] = ip4_addr3(a);
        ip[3] = ip4_addr4(a);
    }
    radio_on_resolved(s.radio, gen, ok, ip, now_ms());   /* radio ignores an older generation */
}

static int net_resolve(void *ctx, const char *host)
{
    (void)ctx;
    uint32_t gen = radio_resolve_gen(s.radio);   /* already incremented by radio for this resolve */
    ip_addr_t a;
    err_t e = dns_gethostbyname(host, &a, on_dns, (void *)(uintptr_t)gen);
    if (e == ERR_OK) {   /* cached or numeric: deliver from the main loop, not from inside resolve() */
        s.dns_pending = true;
        s.dns_ok = IP_IS_V4(&a);
        s.dns_gen = gen;
        const ip4_addr_t *a4 = ip_2_ip4(&a);
        s.dns_ip[0] = ip4_addr1(a4);
        s.dns_ip[1] = ip4_addr2(a4);
        s.dns_ip[2] = ip4_addr3(a4);
        s.dns_ip[3] = ip4_addr4(a4);
        return 0;
    }
    return e == ERR_INPROGRESS ? 0 : -1;
}

static int net_connect(void *ctx, const uint8_t ip[4], uint16_t port)
{
    (void)ctx;
    if (s.pcb != NULL)
        conn_end(true);   /* radio closes first; just in case */
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb == NULL)
        return -1;
    ip_addr_t a;
    IP_ADDR4(&a, ip[0], ip[1], ip[2], ip[3]);
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, on_recv);
    tcp_poll(pcb, on_poll, RN_POLL_TICKS);
    tcp_err(pcb, on_err);
    s.pcb = pcb;
    s.connected = false;
    s.remote_closed = false;
    if (tcp_connect(pcb, &a, port, on_connected) != ERR_OK) {
        struct tcp_pcb *keep = s.aborted;
        conn_end(true);   /* not in a callback of this pcb: its abort needs no ERR_ABRT */
        s.aborted = keep;
        return -1;
    }
    return 0;
}

static int net_send(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    if (s.pcb == NULL || !s.connected || n > 0xFFFFu || n > tcp_sndbuf(s.pcb))
        return -1;
    if (tcp_write(s.pcb, p, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK)
        return -1;
    tcp_output(s.pcb);
    return 0;
}

static void net_close(void *ctx)
{
    (void)ctx;
    conn_end(true);
}

void radio_net_bind(radio_t *r, radio_net_t *net)
{
    s.radio = r;
    net->resolve = net_resolve;
    net->connect = net_connect;
    net->send = net_send;
    net->close = net_close;
    net->ctx = NULL;
}

void radio_net_poll(uint32_t now)
{
    if (s.dns_pending) {
        s.dns_pending = false;
        radio_on_resolved(s.radio, s.dns_gen, s.dns_ok, s.dns_ip, now);
    }
    if (s.pcb != NULL && (s.held != NULL || s.remote_closed))
        offer(now);
}

uint32_t radio_net_held(void)
{
    return s.held != NULL ? s.held->tot_len : 0u;
}
