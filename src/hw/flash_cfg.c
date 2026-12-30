#include "mp3pw/flash_cfg.h"

#include <assert.h>
#include <string.h>

#include "hardware/flash.h"
#include "pico/flash.h"
#include "pico/stdlib.h"

#define CFG_FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)

static_assert(MP3PW_CFG_RECORD == FLASH_PAGE_SIZE, "record must fill exactly one flash page");

static uint8_t s_page[FLASH_PAGE_SIZE];

static const uint8_t *stored(void)
{
    return (const uint8_t *)(XIP_BASE + CFG_FLASH_OFFSET);
}

bool flash_cfg_load(mp3pw_config_t *c)
{
    return config_unpack(stored(), MP3PW_CFG_RECORD, c);
}

static void write_sector(void *param)
{
    (void)param;
    flash_range_erase(CFG_FLASH_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(CFG_FLASH_OFFSET, s_page, FLASH_PAGE_SIZE);
}

bool flash_cfg_save(const mp3pw_config_t *c)
{
    config_pack(c, s_page);
    if (flash_safe_execute(write_sector, NULL, 100) != PICO_OK)
        return false;
    mp3pw_config_t check;
    return config_unpack(stored(), MP3PW_CFG_RECORD, &check) && memcmp(s_page, stored(), MP3PW_CFG_RECORD) == 0;
}
