#ifndef MP3PW_LINE_EDIT_H
#define MP3PW_LINE_EDIT_H

#include <stdbool.h>
#include <stddef.h>

#define MP3PW_LINE_MAX 96

typedef struct {
    char buf[MP3PW_LINE_MAX + 1];
    size_t len;
    bool last_cr;   /* swallow the LF of a CR LF pair */
} line_edit_t;

typedef enum {
    LINE_NONE = 0,   /* character consumed, nothing to do */
    LINE_ECHO,       /* echo the character (printable, appended) */
    LINE_ERASE,      /* erase one character on the terminal: "\b \b" */
    LINE_DONE        /* line complete in buf (NUL-terminated); the next feed starts a new line */
} line_event_t;

void line_edit_reset(line_edit_t *e);
/* Printable 0x20..0x7E is appended (ignored when full -> LINE_NONE). 0x08 and 0x7F erase (LINE_NONE if empty).
   CR or LF ends the line (LF directly after CR is swallowed -> LINE_NONE). Everything else -> LINE_NONE. */
line_event_t line_edit_feed(line_edit_t *e, int ch);

#endif
