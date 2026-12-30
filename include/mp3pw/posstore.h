#ifndef MP3PW_POSSTORE_H
#define MP3PW_POSSTORE_H

#include <stdbool.h>
#include <stdint.h>

/* Player state that must survive a power cut, stored in a
 * small byte-addressable memory (FRAM) as one record in two slots A/B written alternately; each slot has a sequence
 * number and a CRC-32, load takes the newest valid one, so a power cut while saving costs at most the last save. */

#define PS_GROUPS 5u             /* 0 = all files, 1-4 = groups */
#define PS_GROUP_NAME 16u        /* bytes incl. the terminating 0 */
#define PS_SLOT_SIZE 256u
#define PS_SLOT_A 0x0000u
#define PS_SLOT_B 0x0100u
#define PS_REWIND_DEFAULT_S 5u
#define PS_REWIND_MAX_S 30u
#define PS_NO_FILE 0xFFFFu

typedef struct {
    uint16_t slot;     /* nandfs slot of the file, PS_NO_FILE = none */
    uint32_t name_crc; /* CRC-32 of its name: detects a slot reused by another file */
    uint32_t pos;      /* byte position in the file */
} ps_pos_t;

typedef struct {
    uint8_t group;                         /* current group 0-4 */
    uint8_t volume_att;                    /* attenuation in dB (command V) */
    uint8_t rewind_s;                      /* 0-30 */
    ps_pos_t pos[PS_GROUPS];
    char name[PS_GROUPS][PS_GROUP_NAME];   /* index 0 unused (group 0 = all) */
    uint32_t color[PS_GROUPS];             /* 0xRRGGBB, index 0 unused */
} ps_state_t;

typedef struct {
    int (*read)(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len);        /* 0 ok */
    int (*write)(void *ctx, uint32_t addr, const uint8_t *buf, uint32_t len); /* 0 ok */
    void *ctx;
} ps_mem_t;

typedef struct {
    const ps_mem_t *mem;
    uint32_t seq;      /* sequence number of the newest valid slot (0 = none) */
    uint8_t next;      /* slot written next: 0 = A, 1 = B */
    uint32_t saves, save_errors;
} posstore_t;

void ps_defaults(ps_state_t *st);   /* group 0, volume 0, rewind 5 s, no files, empty names, colours 0 */
/* Loads the newest valid slot into *st; none valid -> defaults, returns false. */
bool ps_load(posstore_t *ps, const ps_mem_t *mem, ps_state_t *st);
/* Writes *st into the older slot (seq + 1); 0 ok, -1 write error. Values out of range are clamped
 * (group > 4 -> 0, rewind > 30 -> 30), names are cut to 15 bytes + 0. */
int ps_save(posstore_t *ps, const ps_state_t *st);

#endif
