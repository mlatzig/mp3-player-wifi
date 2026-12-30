#include "mp3pw/wifi.h"

#include <stdio.h>
#include <string.h>

#include "lwip/apps/mdns.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "pico/cyw43_arch.h"

#define WIFI_TASK_MS 250
#define RSSI_MS      1000

static const mp3pw_config_t *s_cfg;
static net_conn_t s_conn;
static bool s_started;
static bool s_mdns_init;
static bool s_mdns_up;       /* mDNS responder set up on the netif */
static net_state_t s_logged = (net_state_t)-1;
static uint32_t s_next_task;
static uint32_t s_next_rssi;
static int32_t s_rssi;
static bool s_quiet;         /* no log lines while the setup console is active */

static struct netif *sta(void)
{
    return &cyw43_state.netif[CYW43_ITF_STA];
}

static net_link_t link_state(void)
{
    switch (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA)) {
    case CYW43_LINK_UP:      return NET_LINK_UP;
    case CYW43_LINK_JOIN:
    case CYW43_LINK_NOIP:    return NET_LINK_JOINING;
    case CYW43_LINK_FAIL:    return NET_LINK_FAIL;
    case CYW43_LINK_NONET:   return NET_LINK_NONET;
    case CYW43_LINK_BADAUTH: return NET_LINK_BADAUTH;
    default:                 return NET_LINK_DOWN;
    }
}

/* DHCP (address 0.0.0.0) or static address; set before every connection attempt */
static void apply_ip(void)
{
    ip4_addr_t ip, mask, gw, dns;
    cyw43_arch_lwip_begin();
    dhcp_stop(sta());
    if (s_cfg->dhcp) {
        ip4_addr_set_zero(&ip);
        ip4_addr_set_zero(&mask);
        ip4_addr_set_zero(&gw);
        netif_set_addr(sta(), &ip, &mask, &gw);
        dhcp_start(sta());
    } else {
        IP4_ADDR(&ip, s_cfg->ip[0], s_cfg->ip[1], s_cfg->ip[2], s_cfg->ip[3]);
        IP4_ADDR(&mask, s_cfg->mask[0], s_cfg->mask[1], s_cfg->mask[2], s_cfg->mask[3]);
        IP4_ADDR(&gw, s_cfg->gw[0], s_cfg->gw[1], s_cfg->gw[2], s_cfg->gw[3]);
        IP4_ADDR(&dns, s_cfg->dns[0], s_cfg->dns[1], s_cfg->dns[2], s_cfg->dns[3]);
        netif_set_addr(sta(), &ip, &mask, &gw);
        dns_setserver(0, &dns);
    }
    cyw43_arch_lwip_end();
}

static void act(net_action_t a)
{
    if (a == NET_ACT_CONNECT) {
        apply_ip();
        bool open = s_cfg->pass[0] == 0;
        int rc = cyw43_arch_wifi_connect_async(s_cfg->ssid, open ? NULL : s_cfg->pass,
                                               open ? CYW43_AUTH_OPEN : CYW43_AUTH_WPA2_AES_PSK);
        if (rc)
            printf("wifi: connect call failed (%d)\r\n", rc);
    } else if (a == NET_ACT_DISCONNECT) {
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    }
}

void wifi_ip(uint8_t ip[4])
{
    memset(ip, 0, 4);
    if (!s_started || s_conn.state != NET_ST_CONNECTED)
        return;
    cyw43_arch_lwip_begin();
    uint32_t a = ip4_addr_get_u32(netif_ip4_addr(sta()));   /* network byte order */
    cyw43_arch_lwip_end();
    memcpy(ip, &a, 4);
}

void wifi_state_text(char *out, size_t size)
{
    const char *fail = net_conn_fail_text(&s_conn);
    if (fail[0])
        snprintf(out, size, "%s (%s)", net_state_name(s_conn.state), fail);
    else
        snprintf(out, size, "%s", net_state_name(s_conn.state));
}

static void mdns_up(void)
{
    struct netif *n = sta();
    cyw43_arch_lwip_begin();
    if (!s_mdns_init) {
        mdns_resp_init();
        s_mdns_init = true;
    }
    if (!s_mdns_up) {
        err_t e = mdns_resp_add_netif(n, s_cfg->hostname);
        s8_t slot = e == ERR_OK ? mdns_resp_add_service(n, s_cfg->hostname, "_http", DNSSD_PROTO_TCP, 80, NULL, NULL)
                                : -1;
        if (e == ERR_OK && slot >= 0) {
            s_mdns_up = true;
        } else {
            printf("wifi: mdns setup failed (%d/%d)\r\n", (int)e, (int)slot);
            if (e == ERR_OK)
                mdns_resp_remove_netif(n);   /* partial setup: retry on the next connect */
        }
    } else {
        mdns_resp_announce(n);
    }
    cyw43_arch_lwip_end();
}

static void log_state(void)
{
    if (s_quiet || s_conn.state == s_logged)
        return;
    s_logged = s_conn.state;
    char st[40];
    wifi_state_text(st, sizeof st);
    if (s_conn.state == NET_ST_CONNECTED) {
        uint8_t ip[4];
        char t[16];
        wifi_ip(ip);
        config_ip_text(ip, t);
        printf("wifi: %s, ip %s\r\n", st, t);
    } else {
        printf("wifi: %s\r\n", st);
    }
}

void wifi_set_quiet(bool quiet)
{
    s_quiet = quiet;   /* the latest state is logged after leaving quiet mode if it changed */
}

void wifi_start(const mp3pw_config_t *cfg)
{
    s_cfg = cfg;
    cyw43_arch_enable_sta_mode();
    cyw43_arch_lwip_begin();
    netif_set_hostname(sta(), cfg->hostname);   /* lwIP keeps the pointer: cfg is static */
    cyw43_arch_lwip_end();
    s_started = true;
    uint32_t now = to_ms_since_boot(get_absolute_time());
    act(net_conn_start(&s_conn, cfg->ssid[0] != 0, now));
    s_next_task = now + WIFI_TASK_MS;
    s_next_rssi = now;
    log_state();
}

void wifi_task(uint32_t now_ms)
{
    if (!s_started || (int32_t)(now_ms - s_next_task) < 0)
        return;
    s_next_task = now_ms + WIFI_TASK_MS;

    net_state_t before = s_conn.state;
    act(net_conn_update(&s_conn, link_state(), now_ms));
    if (before != NET_ST_CONNECTED && s_conn.state == NET_ST_CONNECTED) {
        mdns_up();
    }
    if (s_conn.state == NET_ST_CONNECTED) {
        if ((int32_t)(now_ms - s_next_rssi) >= 0) {
            s_next_rssi = now_ms + RSSI_MS;
            int32_t r = 0;
            if (cyw43_wifi_get_rssi(&cyw43_state, &r) == 0)
                s_rssi = r;
        }
    } else {
        s_rssi = 0;
        s_next_rssi = now_ms;
    }
    log_state();
}

const net_conn_t *wifi_conn(void)
{
    return &s_conn;
}

int32_t wifi_rssi(void)
{
    return s_rssi;
}
