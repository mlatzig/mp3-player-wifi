#ifndef MP3PW_DISPLAY_H
#define MP3PW_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/nandfs.h"
#include "mp3pw/player.h"
#include "mp3pw/radio.h"

/* Optional OLED (src/hw/display.c): builds the disp model from player, radio and WiFi, runs disp and sends frames
 * through oled. All calls in the main loop. */

void display_start(player_t *pl, const radio_t *radio, nfs_t *fs, bool (*fs_ready)(void), uint32_t now_ms);
void display_poll(uint32_t now_ms);   /* every main loop pass; works at most every 100 ms */
void display_activity(void);          /* an operation through the web pages/API: panel on for a minute */

#endif
