#include "mp3pw/led_pattern.h"

bool led_pattern_level(mp3pw_led_mode_t mode, uint8_t error_code, uint32_t now_ms)
{
    switch (mode) {
    case MP3PW_LED_ON:
        return true;
    case MP3PW_LED_HEARTBEAT:
        return now_ms % 1000u < 100u;
    case MP3PW_LED_BLINK_FAST:
        return now_ms % 500u < 250u;
    case MP3PW_LED_ERROR: {
        uint32_t n = error_code < 1 ? 1u : error_code > 9 ? 9u : error_code;
        uint32_t t = now_ms % (n * 400u + 1000u);
        return t < n * 400u && t % 400u < 200u;
    }
    case MP3PW_LED_OFF:
    default:
        return false;
    }
}
