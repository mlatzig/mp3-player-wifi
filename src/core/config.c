#include "mp3pw/config.h"

#include <string.h>

#define OFF_MAGIC   0
#define OFF_VERSION 4
#define OFF_LEN     6
#define OFF_FLAGS   8
#define OFF_IP      12
#define OFF_MASK    16
#define OFF_GW      20
#define OFF_DNS     24
#define OFF_SSID    28
#define SZ_SSID     33
#define OFF_PASS    61
#define SZ_PASS     64
#define OFF_HOST    125
#define SZ_HOST     32
#define OFF_CRC     252

static const uint8_t k_magic[4] = { 'M', '3', 'P', 'C' };

void config_defaults(mp3pw_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->dhcp = true;
    const uint8_t ip[4] = { 192, 168, 0, 50 };
    const uint8_t mask[4] = { 255, 255, 255, 0 };
    const uint8_t gw[4] = { 192, 168, 0, 1 };
    memcpy(c->ip, ip, 4);
    memcpy(c->mask, mask, 4);
    memcpy(c->gw, gw, 4);
    memcpy(c->dns, gw, 4);
    strcpy(c->hostname, "mp3player");
}

uint32_t config_crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

void config_pack(const mp3pw_config_t *c, uint8_t out[MP3PW_CFG_RECORD])
{
    memset(out, 0, MP3PW_CFG_RECORD);
    memcpy(&out[OFF_MAGIC], k_magic, 4);
    out[OFF_VERSION] = 1;
    out[OFF_LEN] = (uint8_t)(MP3PW_CFG_RECORD & 0xFF);
    out[OFF_LEN + 1] = (uint8_t)(MP3PW_CFG_RECORD >> 8);
    out[OFF_FLAGS] = c->dhcp ? 1 : 0;
    memcpy(&out[OFF_IP], c->ip, 4);
    memcpy(&out[OFF_MASK], c->mask, 4);
    memcpy(&out[OFF_GW], c->gw, 4);
    memcpy(&out[OFF_DNS], c->dns, 4);
    strncpy((char *)&out[OFF_SSID], c->ssid, SZ_SSID - 1);
    strncpy((char *)&out[OFF_PASS], c->pass, SZ_PASS - 1);
    strncpy((char *)&out[OFF_HOST], c->hostname, SZ_HOST - 1);
    uint32_t crc = config_crc32(out, OFF_CRC);
    for (int i = 0; i < 4; i++)
        out[OFF_CRC + i] = (uint8_t)(crc >> (8 * i));
}

/* true if a NUL occurs within the first n bytes */
static bool terminated(const uint8_t *f, size_t n)
{
    return memchr(f, 0, n) != NULL;
}

bool config_unpack(const uint8_t *in, size_t len, mp3pw_config_t *c)
{
    if (len != MP3PW_CFG_RECORD || memcmp(&in[OFF_MAGIC], k_magic, 4) != 0 || in[OFF_VERSION] != 1
        || (in[OFF_LEN] | (in[OFF_LEN + 1] << 8)) != MP3PW_CFG_RECORD)
        goto bad;
    uint32_t crc = 0;
    for (int i = 0; i < 4; i++)
        crc |= (uint32_t)in[OFF_CRC + i] << (8 * i);
    if (crc != config_crc32(in, OFF_CRC))
        goto bad;
    if (!terminated(&in[OFF_SSID], SZ_SSID) || !terminated(&in[OFF_PASS], SZ_PASS)
        || !terminated(&in[OFF_HOST], SZ_HOST))
        goto bad;

    mp3pw_config_t t;
    config_defaults(&t);
    t.dhcp = (in[OFF_FLAGS] & 1) != 0;
    memcpy(t.ip, &in[OFF_IP], 4);
    memcpy(t.mask, &in[OFF_MASK], 4);
    memcpy(t.gw, &in[OFF_GW], 4);
    memcpy(t.dns, &in[OFF_DNS], 4);
    memset(t.ssid, 0, sizeof t.ssid);
    memset(t.pass, 0, sizeof t.pass);
    memset(t.hostname, 0, sizeof t.hostname);
    strcpy(t.ssid, (const char *)&in[OFF_SSID]);
    strcpy(t.pass, (const char *)&in[OFF_PASS]);
    strcpy(t.hostname, (const char *)&in[OFF_HOST]);
    if (!config_valid_ssid(t.ssid) || !config_valid_pass(t.pass) || !config_valid_hostname(t.hostname))
        goto bad;
    if (!t.dhcp && !config_valid_static(t.ip, t.mask, t.gw))
        goto bad;
    *c = t;
    return true;
bad:
    config_defaults(c);
    return false;
}

static bool printable_len(const char *s, size_t max, size_t min)
{
    size_t n = 0;
    for (; s[n] != '\0'; n++) {
        if (n >= max || s[n] < 0x20 || s[n] > 0x7E)
            return false;
    }
    return n >= min;
}

bool config_valid_ssid(const char *s)
{
    return printable_len(s, MP3PW_SSID_MAX, 0);
}

bool config_valid_pass(const char *s)
{
    return s[0] == '\0' || printable_len(s, MP3PW_PASS_MAX, MP3PW_PASS_MIN);
}

bool config_valid_hostname(const char *s)
{
    size_t n = strlen(s);
    if (n < 1 || n > MP3PW_HOST_MAX || s[0] == '-' || s[n - 1] == '-')
        return false;
    for (size_t i = 0; i < n; i++) {
        char ch = s[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-'))
            return false;
    }
    return true;
}

bool config_parse_ip(const char *s, uint8_t ip[4])
{
    uint8_t t[4];
    for (int part = 0; part < 4; part++) {
        int digits = 0;
        unsigned v = 0;
        while (s[digits] >= '0' && s[digits] <= '9') {
            v = v * 10 + (unsigned)(s[digits] - '0');
            digits++;
            if (digits > 3)
                return false;
        }
        if (digits == 0 || v > 255)
            return false;
        t[part] = (uint8_t)v;
        s += digits;
        if (part < 3) {
            if (*s != '.')
                return false;
            s++;
        }
    }
    if (*s != '\0')
        return false;
    memcpy(ip, t, 4);
    return true;
}

static uint32_t be32(const uint8_t a[4])
{
    return ((uint32_t)a[0] << 24) | ((uint32_t)a[1] << 16) | ((uint32_t)a[2] << 8) | a[3];
}

bool config_valid_static(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4])
{
    uint32_t i = be32(ip), m = be32(mask), g = be32(gw);
    uint32_t inv = ~m;
    if ((inv & (inv + 1u)) != 0 || m == 0 || inv < 3u) /* contiguous, prefix 1..30 */
        return false;
    if (i == 0)
        return false;
    uint32_t net = i & m, bc = net | inv;
    if (i == net || i == bc)
        return false;
    if ((g & m) != net || g == net || g == bc || g == i)
        return false;
    return true;
}

void config_ip_text(const uint8_t ip[4], char out[16])
{
    char *p = out;
    for (int i = 0; i < 4; i++) {
        unsigned v = ip[i];
        if (v >= 100)
            *p++ = (char)('0' + v / 100);
        if (v >= 10)
            *p++ = (char)('0' + (v / 10) % 10);
        *p++ = (char)('0' + v % 10);
        if (i < 3)
            *p++ = '.';
    }
    *p = '\0';
}
