#include "mp3pw/line_edit.h"

void line_edit_reset(line_edit_t *e)
{
    e->buf[0] = '\0';
    e->len = 0;
    e->last_cr = false;
}

line_event_t line_edit_feed(line_edit_t *e, int ch)
{
    bool after_cr = e->last_cr;
    e->last_cr = false;

    if (ch == '\r' || ch == '\n') {
        if (ch == '\n' && after_cr)
            return LINE_NONE;
        e->buf[e->len] = '\0';
        e->len = 0;           /* the next feed starts a new line; buf stays valid until then */
        e->last_cr = (ch == '\r');
        return LINE_DONE;
    }
    if (ch == 0x08 || ch == 0x7F) {
        if (e->len == 0)
            return LINE_NONE;
        e->len--;
        e->buf[e->len] = '\0';
        return LINE_ERASE;
    }
    if (ch >= 0x20 && ch <= 0x7E) {
        if (e->len >= MP3PW_LINE_MAX)
            return LINE_NONE;
        e->buf[e->len++] = (char)ch;
        e->buf[e->len] = '\0';
        return LINE_ECHO;
    }
    return LINE_NONE;
}
