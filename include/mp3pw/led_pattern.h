#ifndef MP3PW_LED_PATTERN_H
#define MP3PW_LED_PATTERN_H

#include <stdbool.h>
#include <stdint.h>

/* Status LED patterns. The level is a pure function of the time, so the caller can poll it from any loop. */
typedef enum {
    MP3PW_LED_OFF = 0,
    MP3PW_LED_ON,
    MP3PW_LED_HEARTBEAT,   /* 100 ms on, 900 ms off, period 1000 ms */
    MP3PW_LED_BLINK_FAST,  /* 250 ms on, 250 ms off, period 500 ms */
    MP3PW_LED_ERROR        /* n x (200 ms on, 200 ms off), then 1000 ms off; n = error_code clamped to 1..9 */
} mp3pw_led_mode_t;

/* Returns true if the LED should be on at time now_ms (milliseconds since start). */
bool led_pattern_level(mp3pw_led_mode_t mode, uint8_t error_code, uint32_t now_ms);

#endif
