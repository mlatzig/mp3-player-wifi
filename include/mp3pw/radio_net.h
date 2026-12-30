#ifndef MP3PW_RADIO_NET_H
#define MP3PW_RADIO_NET_H

#include <stdint.h>

#include "mp3pw/radio.h"

/* lwIP glue of the internet radio (src/hw/radio_net.c): one altcp connection at a time (plain TCP, or TLS over
 * mbedTLS for https), DNS via dns_gethostbyname. Received bytes radio does not consume are held as pbufs and offered
 * again (from radio_net_poll and the connection's poll); altcp_recved only acknowledges consumed bytes
 * (back-pressure).
 * After radio called net->close no event of that connection reaches radio. All calls run in the main loop. */

/* Fills *net (ctx unused) and remembers r for the events; call before radio_init(r, net, ...). */
void radio_net_bind(radio_t *r, radio_net_t *net);
/* Main loop, before radio_poll: delivers a synchronous DNS answer, offers held data. */
void radio_net_poll(uint32_t now_ms);
/* Received bytes held back (not yet consumed by radio) */
uint32_t radio_net_held(void);

#endif
