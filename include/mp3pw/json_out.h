#ifndef MP3PW_JSON_OUT_H
#define MP3PW_JSON_OUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *buf;
    size_t size;
    size_t len;
    bool overflow;
    bool need_comma;
} json_out_t;

void json_init(json_out_t *j, char *buf, size_t size);   /* buf always NUL-terminated */
void json_obj_begin(json_out_t *j, const char *key);     /* key NULL at top level / inside arrays */
void json_obj_end(json_out_t *j);
void json_arr_begin(json_out_t *j, const char *key);     /* elements: json_obj_begin(j, NULL) ... */
void json_arr_end(json_out_t *j);
void json_str(json_out_t *j, const char *key, const char *value);   /* escapes " \ and control chars (\uXXXX) */
void json_int(json_out_t *j, const char *key, int32_t value);
void json_uint(json_out_t *j, const char *key, uint32_t value);
void json_bool(json_out_t *j, const char *key, bool value);
/* true if everything fitted */
bool json_ok(const json_out_t *j);

#endif
