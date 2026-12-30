/* WiFi connection supervisor (host-testable core, no SDK).
 * Time is passed in; all timer checks use wrap-safe unsigned differences. */
#include "mp3pw/net_conn.h"

static void enter_state(net_conn_t *c, net_state_t s, uint32_t now_ms)
{
    c->state = s;
    c->since_ms = now_ms;
}

static bool elapsed_at_least(const net_conn_t *c, uint32_t now_ms, uint32_t ms)
{
    return (uint32_t)(now_ms - c->since_ms) >= ms;
}

static void fail_to_wait(net_conn_t *c, net_link_t reason, uint32_t now_ms)
{
    c->last_fail = reason;
    c->retry_ms = c->first_pending ? NET_FIRST_RETRY_MS : NET_RETRY_MS;
    c->first_pending = false;
    enter_state(c, NET_ST_WAIT_RETRY, now_ms);
}

net_action_t net_conn_start(net_conn_t *c, bool configured, uint32_t now_ms)
{
    c->connects = 0;
    c->retry_ms = NET_RETRY_MS;
    c->first_pending = true;
    c->last_fail = NET_LINK_UP;   /* "no failure" */
    if (!configured) {
        enter_state(c, NET_ST_OFFLINE, now_ms);
        return NET_ACT_NONE;
    }
    enter_state(c, NET_ST_CONNECTING, now_ms);
    return NET_ACT_CONNECT;
}

net_action_t net_conn_update(net_conn_t *c, net_link_t link, uint32_t now_ms)
{
    switch (c->state) {
    case NET_ST_OFFLINE:
        return NET_ACT_NONE;

    case NET_ST_CONNECTING:
        if (link == NET_LINK_UP) {
            c->connects++;
            c->first_pending = false;
            enter_state(c, NET_ST_CONNECTED, now_ms);
            return NET_ACT_NONE;
        }
        if (link == NET_LINK_BADAUTH || link == NET_LINK_NONET || link == NET_LINK_FAIL) {
            fail_to_wait(c, link, now_ms);
            return NET_ACT_DISCONNECT;
        }
        if (elapsed_at_least(c, now_ms, NET_CONNECT_TIMEOUT_MS)) {
            fail_to_wait(c, NET_LINK_DOWN, now_ms);
            return NET_ACT_DISCONNECT;
        }
        return NET_ACT_NONE;

    case NET_ST_CONNECTED:
        if (link == NET_LINK_UP) {
            return NET_ACT_NONE;
        }
        fail_to_wait(c, NET_LINK_DOWN, now_ms);
        return NET_ACT_DISCONNECT;

    case NET_ST_WAIT_RETRY:
        if (elapsed_at_least(c, now_ms, c->retry_ms)) {
            enter_state(c, NET_ST_CONNECTING, now_ms);
            return NET_ACT_CONNECT;
        }
        return NET_ACT_NONE;
    }
    return NET_ACT_NONE;
}

const char *net_state_name(net_state_t s)
{
    switch (s) {
    case NET_ST_OFFLINE:    return "offline";
    case NET_ST_CONNECTING: return "connecting";
    case NET_ST_CONNECTED:  return "connected";
    case NET_ST_WAIT_RETRY: return "waiting";
    }
    return "offline";
}

const char *net_conn_fail_text(const net_conn_t *c)
{
    if (c->state == NET_ST_CONNECTING || c->state == NET_ST_WAIT_RETRY)
        return net_fail_name(c->last_fail);
    return "";
}

const char *net_fail_name(net_link_t l)
{
    switch (l) {
    case NET_LINK_BADAUTH: return "auth";
    case NET_LINK_NONET:   return "no network";
    case NET_LINK_FAIL:    return "failed";
    case NET_LINK_DOWN:    return "timeout/lost";
    default:               return "";
    }
}
