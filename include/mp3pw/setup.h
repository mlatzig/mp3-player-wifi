#ifndef MP3PW_SETUP_H
#define MP3PW_SETUP_H

#include <stddef.h>

#include "mp3pw/config.h"

typedef struct {
    mp3pw_config_t cfg;   /* working copy */
} setup_t;

typedef enum {
    SETUP_CONTINUE = 0,
    SETUP_SAVE,          /* caller stores cfg and restarts */
    SETUP_QUIT           /* caller leaves setup, cfg discarded */
} setup_result_t;

void setup_begin(setup_t *s, const mp3pw_config_t *current);
/* One input line (without CR/LF). Writes the answer text to out (lines end with "\r\n", always NUL-terminated,
   truncated to out_size). */
setup_result_t setup_line(setup_t *s, const char *line, char *out, size_t out_size);

#endif
