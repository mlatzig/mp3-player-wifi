#ifndef MP3PW_CONFIG_H
#define MP3PW_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MP3PW_SSID_MAX      32
#define MP3PW_PASS_MIN      8
#define MP3PW_PASS_MAX      63
#define MP3PW_HOST_MAX      31
#define MP3PW_CFG_RECORD    256   /* flash record size, version 1 */

typedef struct {
    char ssid[MP3PW_SSID_MAX + 1];      /* "" = no WiFi configured */
    char pass[MP3PW_PASS_MAX + 1];      /* "" = open network */
    bool dhcp;                          /* true: DHCP, ip/mask/gw/dns unused */
    uint8_t ip[4];
    uint8_t mask[4];
    uint8_t gw[4];
    uint8_t dns[4];
    char hostname[MP3PW_HOST_MAX + 1];  /* mDNS/DHCP host name */
} mp3pw_config_t;

/* DHCP on, no WiFi, hostname "mp3player", static fields 192.168.0.50 / 255.255.255.0 / 192.168.0.1 / 192.168.0.1 */
void config_defaults(mp3pw_config_t *c);
/* Writes exactly MP3PW_CFG_RECORD bytes */
void config_pack(const mp3pw_config_t *c, uint8_t out[MP3PW_CFG_RECORD]);
/* false and c = defaults on wrong length, magic, version, CRC or invalid fields (e.g. erased flash 0xFF) */
bool config_unpack(const uint8_t *in, size_t len, mp3pw_config_t *c);
/* CRC-32 IEEE 802.3 (as zlib), check value of "123456789" = 0xCBF43926 */
uint32_t config_crc32(const uint8_t *p, size_t n);
/* 0..32 printable ASCII (0x20..0x7E) */
bool config_valid_ssid(const char *s);
/* "" or 8..63 printable ASCII */
bool config_valid_pass(const char *s);
/* 1..31 chars of [a-z0-9-], first and last not '-' (lower case only) */
bool config_valid_hostname(const char *s);
/* "a.b.c.d", each 1..3 digits 0..255, nothing else; ip unchanged on false */
bool config_parse_ip(const char *s, uint8_t ip[4]);
/* Static address fits together: contiguous mask (prefix 1..30), ip != 0.0.0.0 and not network/broadcast,
   gateway in the same network, not network/broadcast and != ip. DNS is not checked. */
bool config_valid_static(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);
/* "192.168.0.50" (out needs 16 bytes) */
void config_ip_text(const uint8_t ip[4], char out[16]);

#endif
