#ifndef MP3PW_WIFI_H
#define MP3PW_WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mp3pw/config.h"
#include "mp3pw/net_conn.h"

/* cfg must stay valid (static) for the whole run; call after cyw43_arch_init() */
void wifi_start(const mp3pw_config_t *cfg);
/* call from the main loop; supervises the connection (net_conn), at most every 250 ms */
void wifi_task(uint32_t now_ms);
const net_conn_t *wifi_conn(void);
void wifi_ip(uint8_t ip[4]);   /* current address, 0.0.0.0 if none */
int32_t wifi_rssi(void);       /* dBm, refreshed once per second while connected, 0 otherwise */
/* true: suppress "wifi:" console lines (setup mode); a state change meanwhile is logged afterwards */
void wifi_set_quiet(bool quiet);
/* "<state>[ (<fail>)]" for status lines, e.g. "waiting (auth)" */
void wifi_state_text(char *out, size_t size);

#endif
