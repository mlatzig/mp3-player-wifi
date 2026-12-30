#ifndef MP3PW_OLED_H
#define MP3PW_OLED_H

#include <stdbool.h>
#include <stdint.h>

/* Optional SSD1309 128x64 OLED on SPI1 (src/hw/oled.c): GP10 SCK, GP11 MOSI, GP12 CS, GP14 DC, GP15 RES, 8 MHz,
 * write only (without a panel the firmware runs the same). */

void oled_start(void);                      /* reset pulse + init, panel off */
void oled_power(bool on);                   /* display on (AFh) / off (AEh) */
void oled_frame(const uint8_t fb[1024]);    /* whole frame, page layout (8 pages x 128 columns, LSB on top) */

#endif
