#ifndef MP3PW_FLASH_CFG_H
#define MP3PW_FLASH_CFG_H

#include <stdbool.h>

#include "mp3pw/config.h"

/* Reads the record from the last flash sector; false (and c = defaults) if none/invalid */
bool flash_cfg_load(mp3pw_config_t *c);
/* Erases the last sector and writes the record (flash_safe_execute); false on error */
bool flash_cfg_save(const mp3pw_config_t *c);

#endif
