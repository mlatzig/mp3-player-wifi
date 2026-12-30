/* nandfs.h - flat file system for the audiobook player. Host-testable C11, no globals. */
#ifndef MP3PW_NANDFS_H
#define MP3PW_NANDFS_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/flash_dev.h"

/* Flat file system on a SPI-NAND.
 *   blocks 0-1   directory copies A/B, written alternately in full; the newest valid copy wins
 *   blocks 2 .. num_blocks-2   data blocks (positions live in the FRAM, no NAND log); the last block is reserved
 *                              for the board bench
 * A file is a chain of whole 128 KB blocks (next table), written append-only by one writer at a time. Blocks that
 * no committed file references are free (an interrupted upload frees itself at the next mount). A free block is
 * erased when it is allocated. */

#define NFS_MAX_FILES 1024u
#define NFS_NAME_MAX 40u          /* bytes incl. the terminating 0 -> 39 characters (UTF-8 bytes) */
#define NFS_FIRST_DATA 2u
#define NFS_TAIL_RESERVED 1u
#define NFS_MAX_BLOCKS 2048u      /* raise for two chips */
#define NFS_NONE 0xFFFFu

enum {
    NFS_OK = 0,
    NFS_ERR_IO = -1,            /* program/erase/read failed beyond recovery */
    NFS_ERR_ECC = -2,           /* uncorrectable page (data copied anyway) */
    NFS_ERR_NOT_FORMATTED = -3, /* no valid directory copy */
    NFS_ERR_FULL = -4,          /* no free block / no free slot */
    NFS_ERR_EXISTS = -5,
    NFS_ERR_NOT_FOUND = -6,
    NFS_ERR_ARG = -7,
    NFS_ERR_BUSY = -8,          /* a writer is open */
    NFS_ERR_CORRUPT = -9        /* directory valid by CRC, but inconsistent chains */
};

typedef struct {
    char name[NFS_NAME_MAX];
    uint32_t size;        /* bytes */
    uint8_t group;        /* 0 = none, 1-4 */
    uint16_t order;       /* list position 0..count-1 (dense) */
    uint16_t kbps;        /* from mp3scan, 0 = unknown */
    uint16_t rate_hz_div; /* sample rate / 10, 0 = unknown */
    uint32_t dur_ms;      /* 0 = unknown */
} nfs_meta_t;

typedef struct {
    const flash_dev_t *dev;
    bool mounted;
    uint8_t cur;                     /* directory block of the valid copy (0/1) */
    uint32_t seq;                    /* its sequence number */
    uint32_t data_end;               /* first block after the data area */
    uint16_t next[NFS_MAX_BLOCKS];   /* chain: next block of the same file, NFS_NONE = last */
    uint16_t first[NFS_MAX_FILES];   /* first block per slot, NFS_NONE = no block (empty slot or size 0) */
    uint16_t order[NFS_MAX_FILES];   /* list position per slot, NFS_NONE = slot empty */
    uint32_t used[NFS_MAX_BLOCKS / 32u];   /* referenced by a committed file or the open writer */
    uint32_t bad[NFS_MAX_BLOCKS / 32u];    /* persisted bad list (plus dev->is_bad) */
    uint16_t count;                  /* committed files */
    uint32_t alloc_cursor;           /* next-fit allocation */
    /* writer */
    bool w_open;
    uint16_t w_slot, w_first, w_last;
    uint32_t w_size;                 /* bytes accepted */
    uint32_t w_page_fill;            /* bytes in page[] not yet programmed */
    nfs_meta_t w_meta;
    uint8_t page[2048];              /* shared page buffer (writer, commit, reads of entries) */
    uint32_t stat_bad_new, stat_ecc, stat_commits;
} nfs_t;

/* Writes an empty directory (both copies erased, copy A with seq 1) and mounts. Factory/known bad blocks of dev
 * are taken over into the bad list. Fails with NFS_ERR_IO if a directory block is bad. */
int nfs_format(nfs_t *fs, const flash_dev_t *dev);
/* Finds the newest valid directory copy, checks the chains, rebuilds used[]. */
int nfs_mount(nfs_t *fs, const flash_dev_t *dev);

uint16_t nfs_count(const nfs_t *fs);
/* Slot of the file at list position pos (0..count-1), NFS_NONE if out of range. */
uint16_t nfs_slot_at(const nfs_t *fs, uint16_t pos);
int nfs_stat(nfs_t *fs, uint16_t slot, nfs_meta_t *meta);
/* Slot of the file with this name, NFS_NONE if none. */
uint16_t nfs_find(nfs_t *fs, const char *name);
uint32_t nfs_free_blocks(const nfs_t *fs);

/* Reads len bytes at offset off of the file in slot; returns bytes read (>= 0, short at the end of the file) or an
 * error. NFS_ERR_ECC: the data was copied anyway (the caller skips it). */
int32_t nfs_read(nfs_t *fs, uint16_t slot, uint32_t off, uint8_t *buf, uint32_t len);

/* Upload: create -> write... -> close (commits, appends at the end of the list) or abort (frees the blocks). */
int nfs_create(nfs_t *fs, const char *name, uint8_t group);
int nfs_write(nfs_t *fs, const uint8_t *data, uint32_t len);
int nfs_close(nfs_t *fs, const nfs_meta_t *extra); /* extra: kbps/rate/dur (may be NULL); name/group/size/order set here */
void nfs_abort(nfs_t *fs);

/* Directory changes, each one commit. */
int nfs_delete(nfs_t *fs, uint16_t slot);                         /* later files move up one position */
int nfs_set_meta(nfs_t *fs, uint16_t slot, const nfs_meta_t *m);  /* name, group, kbps, rate, dur; size/order ignored */
int nfs_move(nfs_t *fs, uint16_t slot, uint16_t new_pos);         /* in-between files shift by one */

#endif
