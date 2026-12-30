#ifndef MP3PW_API_BACKEND_H
#define MP3PW_API_BACKEND_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/api.h"
#include "mp3pw/json_out.h"
#include "mp3pw/nandfs.h"
#include "mp3pw/player.h"
#include "mp3pw/radio.h"

/* Firmware backend of the HTTP API (src/hw/api_backend.c): files over nandfs, uploads through the mp3up filter (station
 * files .m3u/.m3u8/.pls through the mp3pl check), player commands to the player, radio state in /api/status. All calls
 * run in the main loop (lwIP poll callbacks). */

/* fs_ready: NAND present and file system mounted; radio: state shown for a station (may be NULL); board_json adds the
   MP3-board object to /api/status (may be NULL); on_activity is called for every operation (player command, file or
   group change, upload; may be NULL). Returns the backend for http_server_start. */
const api_backend_t *api_backend_init(nfs_t *fs, player_t *pl, const radio_t *radio, bool (*fs_ready)(void),
                                      void (*board_json)(json_out_t *j), void (*on_activity)(void));
/* The server ends a connection whose streamed body (list/download) has not returned 0 or < 0 yet: frees its context */
void api_backend_body_done(void *ctx);
/* Files changed outside the API (console keys F, w): running downloads abort */
void api_backend_files_changed(void);
/* true while an upload is open */
bool api_backend_upload_active(void);

#endif
