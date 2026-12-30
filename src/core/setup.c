#include "mp3pw/setup.h"

#include <stdio.h>
#include <string.h>

#include "mp3pw/line_edit.h"

#define MSG_UNKNOWN "Unknown command, ? = help\r\n"
#define MSG_USAGE_I "Error: usage I <ip> <mask> <gateway> [<dns>]\r\n"

void setup_begin(setup_t *s, const mp3pw_config_t *current)
{
    memcpy(&s->cfg, current, sizeof s->cfg);
}

static void show(const setup_t *s, char *out, size_t n)
{
    const mp3pw_config_t *c = &s->cfg;
    char pass[MP3PW_PASS_MAX + 32];
    char addr[128];
    size_t pl = strlen(c->pass);

    if (pl == 0) {
        snprintf(pass, sizeof pass, "(none)");
    } else {
        memset(pass, '*', pl);
        snprintf(pass + pl, sizeof pass - pl, " (%u characters)", (unsigned)pl);
    }
    if (c->dhcp) {
        snprintf(addr, sizeof addr, "DHCP");
    } else {
        char ip[16], mask[16], gw[16], dns[16];
        config_ip_text(c->ip, ip);
        config_ip_text(c->mask, mask);
        config_ip_text(c->gw, gw);
        config_ip_text(c->dns, dns);
        snprintf(addr, sizeof addr, "%s / %s, gateway %s, DNS %s", ip, mask, gw, dns);
    }
    snprintf(out, n,
             "SSID     : %s\r\n"
             "Password : %s\r\n"
             "Address  : %s\r\n"
             "Hostname : %s\r\n",
             c->ssid[0] ? c->ssid : "(none)", pass, addr, c->hostname);
}

static const char *help_text(void)
{
    return "C               show settings\r\n"
           "W <ssid>        WiFi network (W alone: none)\r\n"
           "P <password>    WiFi password (P alone: open network)\r\n"
           "D               DHCP\r\n"
           "I <ip> <mask> <gateway> [<dns>]  static address\r\n"
           "N <hostname>    host name (a-z 0-9 -)\r\n"
           "X               save and restart\r\n"
           "Q               leave without saving\r\n";
}

/* Splits arg in place on runs of spaces; returns the field count (max 5 counted, extra fields are not stored). */
static int split_fields(char *arg, char *f[4])
{
    int n = 0;
    char *p = arg;
    while (*p) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        if (n < 4)
            f[n] = p;
        n++;
        while (*p && *p != ' ')
            p++;
        if (*p)
            *p++ = '\0';
    }
    return n;
}

static void set_static(setup_t *s, const char *arg, char *out, size_t n)
{
    char tmp[(MP3PW_LINE_MAX + 1)];
    char *f[4] = { NULL, NULL, NULL, NULL };
    uint8_t v[4][4];
    int cnt;

    if (strlen(arg) >= sizeof tmp) {
        snprintf(out, n, MSG_USAGE_I);
        return;
    }
    strcpy(tmp, arg);
    cnt = split_fields(tmp, f);
    if (cnt < 3 || cnt > 4 || !config_parse_ip(f[0], v[0]) || !config_parse_ip(f[1], v[1]) ||
        !config_parse_ip(f[2], v[2]) || (cnt == 4 && !config_parse_ip(f[3], v[3]))) {
        snprintf(out, n, MSG_USAGE_I);
        return;
    }
    if (!config_valid_static(v[0], v[1], v[2])) {
        snprintf(out, n, "Error: address, mask and gateway do not fit together\r\n");
        return;
    }
    memcpy(s->cfg.ip, v[0], 4);
    memcpy(s->cfg.mask, v[1], 4);
    memcpy(s->cfg.gw, v[2], 4);
    memcpy(s->cfg.dns, cnt == 4 ? v[3] : v[2], 4);
    s->cfg.dhcp = false;
    snprintf(out, n, "Static address set\r\n");
}

setup_result_t setup_line(setup_t *s, const char *line, char *out, size_t out_size)
{
    const char *arg = "";
    bool has_arg = false;
    char cmd;

    if (out_size == 0)
        return SETUP_CONTINUE;
    out[0] = '\0';

    while (*line == ' ')
        line++;
    if (*line == '\0')
        return SETUP_CONTINUE;
    cmd = *line++;
    if (cmd >= 'a' && cmd <= 'z')
        cmd = (char)(cmd - 'a' + 'A');
    if (*line == ' ') {
        arg = line + 1;
        has_arg = true;
    } else if (*line != '\0') {
        snprintf(out, out_size, MSG_UNKNOWN);
        return SETUP_CONTINUE;
    }
    if (has_arg && arg[0] == '\0')
        has_arg = false;   /* letter + space + nothing = letter alone */

    switch (cmd) {
    case '?':
    case 'C':
    case 'D':
    case 'X':
    case 'Q':
        if (has_arg) {
            snprintf(out, out_size, MSG_UNKNOWN);
            return SETUP_CONTINUE;
        }
        break;
    default:
        break;
    }

    switch (cmd) {
    case '?':
        snprintf(out, out_size, "%s", help_text());
        break;
    case 'C':
        show(s, out, out_size);
        break;
    case 'W':
        if (!config_valid_ssid(arg)) {
            snprintf(out, out_size, "Error: SSID must be 0..32 printable characters\r\n");
        } else {
            strcpy(s->cfg.ssid, arg);
            snprintf(out, out_size, has_arg ? "SSID set\r\n" : "SSID cleared\r\n");
        }
        break;
    case 'P':
        if (!config_valid_pass(arg)) {
            snprintf(out, out_size, "Error: password must be empty or 8..63 printable characters\r\n");
        } else {
            strcpy(s->cfg.pass, arg);
            snprintf(out, out_size, has_arg ? "Password set\r\n" : "Password cleared\r\n");
        }
        break;
    case 'D':
        s->cfg.dhcp = true;
        snprintf(out, out_size, "DHCP on\r\n");
        break;
    case 'I':
        set_static(s, arg, out, out_size);
        break;
    case 'N':
        if (!config_valid_hostname(arg)) {
            snprintf(out, out_size, "Error: hostname must be 1..31 of a-z 0-9 -, not starting or ending with -\r\n");
        } else {
            strcpy(s->cfg.hostname, arg);
            snprintf(out, out_size, "Hostname set\r\n");
        }
        break;
    case 'X':
        snprintf(out, out_size, "Saving and restarting\r\n");
        return SETUP_SAVE;
    case 'Q':
        snprintf(out, out_size, "Leaving setup without saving\r\n");
        return SETUP_QUIT;
    default:
        snprintf(out, out_size, MSG_UNKNOWN);
        break;
    }
    return SETUP_CONTINUE;
}
