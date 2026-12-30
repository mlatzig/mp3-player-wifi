#ifndef MP3PW_HTTP_SERVER_H
#define MP3PW_HTTP_SERVER_H

#include "mp3pw/api.h"

/* Listens on TCP port 80; view_fn fills the current api_view_t for each request, backend serves files/player/uploads
   (NULL: only "/" and "/api/status"). Request bodies: POST forms up to 256 bytes, PUT /api/files/<name> uploads
   straight to the backend (flow control: the TCP window opens only after a piece is processed). */
void http_server_start(void (*view_fn)(api_view_t *v), const api_backend_t *backend);

#endif
