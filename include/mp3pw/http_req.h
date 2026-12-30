/* include/mp3pw/http_req.h */
#ifndef MP3PW_HTTP_REQ_H
#define MP3PW_HTTP_REQ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HTTP_REQ_MAX 1024   /* request head incl. headers */

typedef enum { HTTP_REQ_MORE = 0, HTTP_REQ_DONE, HTTP_REQ_BAD, HTTP_REQ_TOO_BIG } http_req_state_t;

typedef struct {
    char buf[HTTP_REQ_MAX + 1];
    size_t len;
    char method[8];     /* "GET", "PUT", ... */
    char path[136];     /* without query string */
    http_req_state_t state;
    uint32_t content_length;   /* 0 if absent */
    bool has_length;
    size_t consumed;           /* input bytes of the LAST http_req_feed call that belong to the head */
} http_req_t;

void http_req_reset(http_req_t *r);
/* Feeds received bytes; returns the state. Head ends at "\r\n\r\n". Request line "METHOD SP PATH SP HTTP/1.x".
   DONE: method/path filled (query "?..." cut off). BAD: malformed request line. TOO_BIG: head > HTTP_REQ_MAX.
   DONE also parses "Content-Length:" (case-insensitive; non-numeric or > 4294967295 -> BAD).
   consumed = bytes of the last piece used by the head: MORE/BAD/TOO_BIG -> all n; DONE -> up to and including the
   final CRLF CRLF. Body bytes are never stored: the caller passes data + consumed, n - consumed of the DONE piece
   and every later piece to its body sink. After DONE/BAD/TOO_BIG further input is ignored (consumed = n). */
http_req_state_t http_req_feed(http_req_t *r, const char *data, size_t n);

#endif
