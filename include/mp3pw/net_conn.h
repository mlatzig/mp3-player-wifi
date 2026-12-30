#ifndef MP3PW_NET_CONN_H
#define MP3PW_NET_CONN_H

#include <stdbool.h>
#include <stdint.h>

#define NET_CONNECT_TIMEOUT_MS 20000
#define NET_RETRY_MS           30000
#define NET_FIRST_RETRY_MS     5000    /* wait after the very first failure (first join after reset often fails) */

/* Link state reported by the WiFi driver (mapped from cyw43_tcpip_link_status) */
typedef enum {
    NET_LINK_DOWN = 0, NET_LINK_JOINING, NET_LINK_UP, NET_LINK_FAIL, NET_LINK_NONET, NET_LINK_BADAUTH
} net_link_t;

typedef enum {
    NET_ST_OFFLINE = 0,    /* no SSID configured */
    NET_ST_CONNECTING,
    NET_ST_CONNECTED,      /* link up with an IP address */
    NET_ST_WAIT_RETRY      /* failed or lost; reconnect after NET_RETRY_MS */
} net_state_t;

typedef enum { NET_ACT_NONE = 0, NET_ACT_CONNECT, NET_ACT_DISCONNECT } net_action_t;

typedef struct {
    net_state_t state;
    uint32_t since_ms;       /* entry into the current state */
    net_link_t last_fail;    /* reason of the last failure (NET_LINK_DOWN = timeout or lost) */
    uint32_t connects;       /* successful connections since start */
    uint32_t retry_ms;       /* wait in WAIT_RETRY: NET_FIRST_RETRY_MS after the first failure, else NET_RETRY_MS */
    bool first_pending;      /* no connection and no failure yet since start */
} net_conn_t;

/* configured = SSID not empty. Returns CONNECT (state CONNECTING) or NONE (state OFFLINE). */
net_action_t net_conn_start(net_conn_t *c, bool configured, uint32_t now_ms);
/* Call regularly (e.g. every 250 ms) with the current link state. */
net_action_t net_conn_update(net_conn_t *c, net_link_t link, uint32_t now_ms);
/* "offline", "connecting", "connected", "waiting" */
const char *net_state_name(net_state_t s);
/* Fail text for status output: net_fail_name(last_fail) in CONNECTING and WAIT_RETRY, otherwise "". */
const char *net_conn_fail_text(const net_conn_t *c);
/* "", "auth", "no network", "failed", "timeout/lost" for NET_LINK_BADAUTH/NONET/FAIL/DOWN; "" if none */
const char *net_fail_name(net_link_t l);

#endif
