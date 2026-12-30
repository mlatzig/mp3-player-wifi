#include "mp3pw/json_out.h"

#include <stdio.h>
#include <string.h>

static void put(json_out_t *j, const char *s, size_t n)
{
    if (j->overflow)
        return;
    if (j->len + n >= j->size) {
        size_t room = j->size - 1 - j->len;
        memcpy(j->buf + j->len, s, room);
        j->len += room;
        j->buf[j->len] = '\0';
        j->overflow = true;
        return;
    }
    memcpy(j->buf + j->len, s, n);
    j->len += n;
    j->buf[j->len] = '\0';
}

static void puts_(json_out_t *j, const char *s)
{
    put(j, s, strlen(s));
}

static void put_escaped(json_out_t *j, const char *s)
{
    put(j, "\"", 1);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            char e[2] = { '\\', (char)c };
            put(j, e, 2);
        } else if (c < 0x20) {
            char e[7];
            snprintf(e, sizeof e, "\\u%04x", c);
            put(j, e, 6);
        } else {
            put(j, (const char *)&c, 1);
        }
    }
    put(j, "\"", 1);
}

static void prefix(json_out_t *j, const char *key)
{
    if (j->need_comma)
        put(j, ",", 1);
    if (key) {
        put_escaped(j, key);
        put(j, ":", 1);
    }
    j->need_comma = true;
}

void json_init(json_out_t *j, char *buf, size_t size)
{
    j->buf = buf;
    j->size = size;
    j->len = 0;
    j->overflow = false;
    j->need_comma = false;
    if (size > 0)
        buf[0] = '\0';
    else
        j->overflow = true;
}

void json_obj_begin(json_out_t *j, const char *key)
{
    prefix(j, key);
    put(j, "{", 1);
    j->need_comma = false;
}

void json_obj_end(json_out_t *j)
{
    put(j, "}", 1);
    j->need_comma = true;
}

void json_arr_begin(json_out_t *j, const char *key)
{
    prefix(j, key);
    put(j, "[", 1);
    j->need_comma = false;
}

void json_arr_end(json_out_t *j)
{
    put(j, "]", 1);
    j->need_comma = true;
}

void json_str(json_out_t *j, const char *key, const char *value)
{
    prefix(j, key);
    put_escaped(j, value);
}

void json_int(json_out_t *j, const char *key, int32_t value)
{
    char t[16];
    prefix(j, key);
    snprintf(t, sizeof t, "%ld", (long)value);
    puts_(j, t);
}

void json_uint(json_out_t *j, const char *key, uint32_t value)
{
    char t[16];
    prefix(j, key);
    snprintf(t, sizeof t, "%lu", (unsigned long)value);
    puts_(j, t);
}

void json_bool(json_out_t *j, const char *key, bool value)
{
    prefix(j, key);
    puts_(j, value ? "true" : "false");
}

bool json_ok(const json_out_t *j)
{
    return !j->overflow;
}
