/* nandfs.c - flat file system on a SPI-NAND (see include/mp3pw/nandfs.h). No journal, no FTL: the only safeguard is
 * the A/B directory. A power cut may lose the running change or upload, never the directory.
 *
 * Directory copy (one block, pages programmed in ascending order):
 *   page 0       header: "M3FS", version u32, seq u32, num_blocks u32, count u16, rest 0; bad list bit field at 64
 *   pages 1-32   entries, 32 x 64 bytes per page (slot = (page - 1) * 32 + index), empty slot = all FFh
 *   pages 33-34  next[NFS_MAX_BLOCKS] (u16 little-endian)
 *   page 35      trailer: "M3FC", seq u32, CRC-32 over pages 0-34, rest FFh (programmed last)
 * Entry (64 bytes, little-endian): name[40], size u32, group u8, flags u8 (bit 0 = used), order u16, kbps u16,
 * rate_hz_div u16, dur_ms u32, first u16, 6 bytes 0.
 *
 * In RAM a slot is in use when order[slot] != NFS_NONE (first[slot] is NFS_NONE for an empty slot and for a file of
 * size 0). Host-testable C11, no globals. */
#include "mp3pw/nandfs.h"

#include <string.h>

#define VERSION 1u
#define PAGE 2048u
#define ENT_SIZE 64u
#define ENT_PER_PAGE (PAGE / ENT_SIZE)
#define PG_HEADER 0u
#define PG_ENTRIES 1u
#define N_ENTRY_PAGES (NFS_MAX_FILES / ENT_PER_PAGE)
#define PG_NEXT (PG_ENTRIES + N_ENTRY_PAGES)
#define N_NEXT_PAGES (NFS_MAX_BLOCKS * 2u / PAGE)
#define PG_TRAILER (PG_NEXT + N_NEXT_PAGES)
#define BAD_OFF 64u

/* entry field offsets */
#define E_NAME 0u
#define E_SIZE 40u
#define E_GROUP 44u
#define E_FLAGS 45u
#define E_ORDER 46u
#define E_KBPS 48u
#define E_RATE 50u
#define E_DUR 52u
#define E_FIRST 56u

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, uint32_t n)
{
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) | (uint32_t)get16(p + 2) << 16;
}

static bool bit(const uint32_t *m, uint32_t b)
{
    return (m[b / 32u] >> (b % 32u)) & 1u;
}

static void set_bit(uint32_t *m, uint32_t b, bool v)
{
    if (v)
        m[b / 32u] |= 1u << (b % 32u);
    else
        m[b / 32u] &= ~(1u << (b % 32u));
}

static uint32_t block_bytes(const nfs_t *fs)
{
    return fs->dev->page_size * fs->dev->pages_per_block;
}

static uint32_t dir_page(const nfs_t *fs, uint32_t block, uint32_t page)
{
    return block * fs->dev->pages_per_block + page;
}

static bool slot_used(const nfs_t *fs, uint16_t slot)
{
    return slot < NFS_MAX_FILES && fs->order[slot] != NFS_NONE;
}

static bool dev_ok(const flash_dev_t *dev)
{
    return dev && dev->page_size == PAGE && dev->pages_per_block > PG_TRAILER && dev->num_blocks <= NFS_MAX_BLOCKS &&
           dev->num_blocks > NFS_FIRST_DATA + NFS_TAIL_RESERVED;
}

static bool name_ok(const char *name)
{
    if (!name)
        return false;
    size_t n = 0;
    for (; name[n]; n++) {
        if (n >= NFS_NAME_MAX - 1u || name[n] == '/' || (uint8_t)name[n] < 0x20u)
            return false;
    }
    return n > 0;
}

static void mark_block_bad(nfs_t *fs, uint32_t b)
{
    fs->dev->mark_bad(fs->dev->ctx, b);
    set_bit(fs->bad, b, true);
    fs->stat_bad_new++;
}

/* Fills the 64-byte entry e with m (name, size, group, kbps, rate, dur); flags/order/first are set by the caller. */
static void entry_from_meta(uint8_t *e, const nfs_meta_t *m)
{
    memset(e, 0, ENT_SIZE);
    size_t n = 0;
    while (n < NFS_NAME_MAX - 1u && m->name[n])
        n++;
    memcpy(e + E_NAME, m->name, n);
    put32(e + E_SIZE, m->size);
    e[E_GROUP] = m->group;
    put16(e + E_KBPS, m->kbps);
    put16(e + E_RATE, m->rate_hz_div);
    put32(e + E_DUR, m->dur_ms);
}

static void meta_from_entry(nfs_meta_t *m, const uint8_t *e)
{
    memcpy(m->name, e + E_NAME, NFS_NAME_MAX);
    m->name[NFS_NAME_MAX - 1u] = 0;
    m->size = get32(e + E_SIZE);
    m->group = e[E_GROUP];
    m->order = get16(e + E_ORDER);
    m->kbps = get16(e + E_KBPS);
    m->rate_hz_div = get16(e + E_RATE);
    m->dur_ms = get32(e + E_DUR);
}

/* Programs page[] to page of the target block and adds it to the CRC. */
static int prog_dir(nfs_t *fs, uint32_t tgt, uint32_t page, uint32_t *crc)
{
    if (crc)
        *crc = crc32_update(*crc, fs->page, PAGE);
    return fs->dev->prog(fs->dev->ctx, dir_page(fs, tgt, page), fs->page) < 0 ? NFS_ERR_IO : NFS_OK;
}

/* Writes the RAM state as a new directory copy into the other directory block. The entries are copied page by page
 * from the valid copy (have_src; else all empty), slot gets m (NULL: no field change); order/first/flags of every
 * slot come from RAM. */
static int commit(nfs_t *fs, uint16_t slot, const nfs_meta_t *m, bool have_src)
{
    const flash_dev_t *d = fs->dev;
    uint32_t tgt = fs->cur ^ 1u, seq = fs->seq + 1u, crc = 0xFFFFFFFFu;
    if (d->erase(d->ctx, tgt) < 0)
        return NFS_ERR_IO;

    memset(fs->page, 0, PAGE);
    memcpy(fs->page, "M3FS", 4);
    put32(fs->page + 4, VERSION);
    put32(fs->page + 8, seq);
    put32(fs->page + 12, d->num_blocks);
    put16(fs->page + 16, fs->count);
    for (uint32_t b = 0; b < NFS_MAX_BLOCKS; b++)
        if (bit(fs->bad, b))
            fs->page[BAD_OFF + b / 8u] |= (uint8_t)(1u << (b % 8u));
    int rc = prog_dir(fs, tgt, PG_HEADER, &crc);
    if (rc)
        return rc;

    for (uint32_t p = 0; p < N_ENTRY_PAGES; p++) {
        if (have_src) {
            int r = d->read(d->ctx, dir_page(fs, fs->cur, PG_ENTRIES + p), 0, fs->page, PAGE);
            if (r == FLASH_DEV_ERR_ECC)
                fs->stat_ecc++; /* copy the data anyway: aborting here would leave no valid copy */
            else if (r < 0)
                return NFS_ERR_IO;
        } else {
            memset(fs->page, 0xFF, PAGE);
        }
        for (uint32_t i = 0; i < ENT_PER_PAGE; i++) {
            uint16_t s = (uint16_t)(p * ENT_PER_PAGE + i);
            uint8_t *e = fs->page + i * ENT_SIZE;
            if (!slot_used(fs, s)) {
                memset(e, 0xFF, ENT_SIZE);
                continue;
            }
            if (s == slot && m)
                entry_from_meta(e, m);
            e[E_FLAGS] = 1u;
            put16(e + E_ORDER, fs->order[s]);
            put16(e + E_FIRST, fs->first[s]);
        }
        rc = prog_dir(fs, tgt, PG_ENTRIES + p, &crc);
        if (rc)
            return rc;
    }

    for (uint32_t p = 0; p < N_NEXT_PAGES; p++) {
        for (uint32_t i = 0; i < PAGE / 2u; i++)
            put16(fs->page + 2u * i, fs->next[p * (PAGE / 2u) + i]);
        rc = prog_dir(fs, tgt, PG_NEXT + p, &crc);
        if (rc)
            return rc;
    }

    memset(fs->page, 0xFF, PAGE);
    memcpy(fs->page, "M3FC", 4);
    put32(fs->page + 4, seq);
    put32(fs->page + 8, crc ^ 0xFFFFFFFFu);
    rc = prog_dir(fs, tgt, PG_TRAILER, NULL);
    if (rc)
        return rc;
    fs->cur = (uint8_t)tgt;
    fs->seq = seq;
    fs->stat_commits++;
    return NFS_OK;
}

/* Checks the directory copy in block blk; true with its seq if it is valid. */
static bool copy_valid(nfs_t *fs, uint32_t blk, uint32_t *seq)
{
    const flash_dev_t *d = fs->dev;
    if (d->read(d->ctx, dir_page(fs, blk, PG_TRAILER), 0, fs->page, 12) != 0 || memcmp(fs->page, "M3FC", 4) != 0)
        return false;
    uint32_t tseq = get32(fs->page + 4), tcrc = get32(fs->page + 8), crc = 0xFFFFFFFFu;
    for (uint32_t p = 0; p < PG_TRAILER; p++) {
        if (d->read(d->ctx, dir_page(fs, blk, p), 0, fs->page, PAGE) != 0)
            return false;
        if (p == PG_HEADER && (memcmp(fs->page, "M3FS", 4) != 0 || get32(fs->page + 4) != VERSION ||
                               get32(fs->page + 8) != tseq || get32(fs->page + 12) != d->num_blocks))
            return false;
        crc = crc32_update(crc, fs->page, PAGE);
    }
    if ((crc ^ 0xFFFFFFFFu) != tcrc)
        return false;
    *seq = tseq;
    return true;
}

/* Loads the RAM state from the copy in fs->cur and checks the chains. */
static int load(nfs_t *fs)
{
    const flash_dev_t *d = fs->dev;
    uint32_t bs = block_bytes(fs);
    if (d->read(d->ctx, dir_page(fs, fs->cur, PG_HEADER), 0, fs->page, PAGE) != 0)
        return NFS_ERR_IO;
    fs->count = get16(fs->page + 16);
    if (fs->count > NFS_MAX_FILES)
        return NFS_ERR_CORRUPT;
    for (uint32_t b = 0; b < NFS_MAX_BLOCKS; b++)
        set_bit(fs->bad, b, (fs->page[BAD_OFF + b / 8u] >> (b % 8u)) & 1u);
    for (uint32_t p = 0; p < N_NEXT_PAGES; p++) {
        if (d->read(d->ctx, dir_page(fs, fs->cur, PG_NEXT + p), 0, fs->page, PAGE) != 0)
            return NFS_ERR_IO;
        for (uint32_t i = 0; i < PAGE / 2u; i++)
            fs->next[p * (PAGE / 2u) + i] = get16(fs->page + 2u * i);
    }

    uint32_t seen[NFS_MAX_FILES / 32u];
    memset(seen, 0, sizeof seen);
    memset(fs->used, 0, sizeof fs->used);
    uint32_t files = 0;
    for (uint32_t p = 0; p < N_ENTRY_PAGES; p++) {
        if (d->read(d->ctx, dir_page(fs, fs->cur, PG_ENTRIES + p), 0, fs->page, PAGE) != 0)
            return NFS_ERR_IO;
        for (uint32_t i = 0; i < ENT_PER_PAGE; i++) {
            uint32_t s = p * ENT_PER_PAGE + i;
            const uint8_t *e = fs->page + i * ENT_SIZE;
            fs->first[s] = NFS_NONE;
            fs->order[s] = NFS_NONE;
            if (e[E_FLAGS] != 1u)
                continue;
            uint16_t ord = get16(e + E_ORDER), first = get16(e + E_FIRST);
            uint32_t size = get32(e + E_SIZE), want = size / bs + (size % bs != 0u), len = 0;
            if (ord >= fs->count || bit(seen, ord))
                return NFS_ERR_CORRUPT;
            set_bit(seen, ord, true);
            for (uint32_t b = first; b != NFS_NONE; b = fs->next[b]) {
                if (b < NFS_FIRST_DATA || b >= fs->data_end || bit(fs->used, b) || ++len > want)
                    return NFS_ERR_CORRUPT;
                set_bit(fs->used, b, true);
            }
            if (len != want)
                return NFS_ERR_CORRUPT;
            fs->first[s] = first;
            fs->order[s] = ord;
            files++;
        }
    }
    if (files != fs->count)
        return NFS_ERR_CORRUPT;
    for (uint32_t b = 0; b < NFS_MAX_BLOCKS; b++) {
        if (!bit(fs->used, b))
            fs->next[b] = NFS_NONE; /* leftovers of an interrupted upload */
        if (b >= NFS_FIRST_DATA && b < fs->data_end && d->is_bad(d->ctx, b))
            set_bit(fs->bad, b, true);
    }
    fs->mounted = true;
    return NFS_OK;
}

/* Mount without touching the statistics. */
static int mount(nfs_t *fs, const flash_dev_t *dev)
{
    uint32_t sb = fs->stat_bad_new, se = fs->stat_ecc, sc = fs->stat_commits;
    memset(fs, 0, sizeof *fs);
    fs->dev = dev;
    fs->stat_bad_new = sb;
    fs->stat_ecc = se;
    fs->stat_commits = sc;
    if (!dev_ok(dev))
        return NFS_ERR_ARG;
    fs->data_end = dev->num_blocks - NFS_TAIL_RESERVED;
    fs->alloc_cursor = NFS_FIRST_DATA;
    uint32_t sa = 0, sb2 = 0;
    bool va = copy_valid(fs, 0, &sa), vb = copy_valid(fs, 1, &sb2);
    if (!va && !vb)
        return NFS_ERR_NOT_FORMATTED;
    if (va && (!vb || sa >= sb2)) {
        fs->cur = 0;
        fs->seq = sa;
    } else {
        fs->cur = 1;
        fs->seq = sb2;
    }
    return load(fs);
}

/* After a failed commit: RAM back to the valid copy on the flash. */
static int fail_commit(nfs_t *fs, int rc)
{
    mount(fs, fs->dev);
    return rc;
}

int nfs_mount(nfs_t *fs, const flash_dev_t *dev)
{
    if (!fs)
        return NFS_ERR_ARG;
    fs->stat_bad_new = fs->stat_ecc = fs->stat_commits = 0;
    return mount(fs, dev);
}

int nfs_format(nfs_t *fs, const flash_dev_t *dev)
{
    if (!fs)
        return NFS_ERR_ARG;
    if (fs->mounted && fs->w_open)
        return NFS_ERR_BUSY;
    memset(fs, 0, sizeof *fs);
    fs->dev = dev;
    if (!dev_ok(dev))
        return NFS_ERR_ARG;
    if (dev->is_bad(dev->ctx, 0) || dev->is_bad(dev->ctx, 1))
        return NFS_ERR_IO;
    fs->data_end = dev->num_blocks - NFS_TAIL_RESERVED;
    fs->alloc_cursor = NFS_FIRST_DATA;
    for (uint32_t i = 0; i < NFS_MAX_BLOCKS; i++)
        fs->next[i] = NFS_NONE;
    for (uint32_t i = 0; i < NFS_MAX_FILES; i++)
        fs->first[i] = fs->order[i] = NFS_NONE;
    for (uint32_t b = NFS_FIRST_DATA; b < fs->data_end; b++)
        if (dev->is_bad(dev->ctx, b))
            set_bit(fs->bad, b, true);
    if (dev->erase(dev->ctx, 1) < 0)
        return NFS_ERR_IO;
    fs->cur = 1; /* the commit writes copy A with seq 1 */
    fs->seq = 0;
    int rc = commit(fs, NFS_NONE, NULL, false);
    if (rc)
        return rc;
    fs->mounted = true;
    return NFS_OK;
}

uint16_t nfs_count(const nfs_t *fs)
{
    return fs->mounted ? fs->count : 0;
}

uint16_t nfs_slot_at(const nfs_t *fs, uint16_t pos)
{
    if (!fs->mounted || pos >= fs->count)
        return NFS_NONE;
    for (uint16_t s = 0; s < NFS_MAX_FILES; s++)
        if (fs->order[s] == pos)
            return s;
    return NFS_NONE;
}

/* Reads the 64-byte entry of slot from the valid copy. */
static int read_entry(nfs_t *fs, uint16_t slot, uint8_t *e)
{
    int r = fs->dev->read(fs->dev->ctx, dir_page(fs, fs->cur, PG_ENTRIES + slot / ENT_PER_PAGE),
                          (slot % ENT_PER_PAGE) * ENT_SIZE, e, ENT_SIZE);
    if (r < 0)
        return r == FLASH_DEV_ERR_ECC ? NFS_ERR_ECC : NFS_ERR_IO;
    return NFS_OK;
}

int nfs_stat(nfs_t *fs, uint16_t slot, nfs_meta_t *meta)
{
    if (!fs->mounted || !meta)
        return NFS_ERR_ARG;
    if (!slot_used(fs, slot))
        return NFS_ERR_NOT_FOUND;
    uint8_t e[ENT_SIZE];
    int rc = read_entry(fs, slot, e);
    if (rc)
        return rc;
    meta_from_entry(meta, e);
    meta->order = fs->order[slot];
    return NFS_OK;
}

uint16_t nfs_find(nfs_t *fs, const char *name)
{
    if (!fs->mounted || !name)
        return NFS_NONE;
    for (uint16_t s = 0; s < NFS_MAX_FILES; s++) {
        uint8_t e[ENT_SIZE];
        if (!slot_used(fs, s) || read_entry(fs, s, e) != NFS_OK)
            continue;
        e[NFS_NAME_MAX - 1u] = 0;
        if (strcmp((const char *)e, name) == 0)
            return s;
    }
    return NFS_NONE;
}

uint32_t nfs_free_blocks(const nfs_t *fs)
{
    if (!fs->mounted)
        return 0;
    uint32_t n = 0;
    for (uint32_t b = NFS_FIRST_DATA; b < fs->data_end; b++)
        n += !bit(fs->used, b) && !bit(fs->bad, b);
    return n;
}

int32_t nfs_read(nfs_t *fs, uint16_t slot, uint32_t off, uint8_t *buf, uint32_t len)
{
    if (!fs->mounted || (!buf && len))
        return NFS_ERR_ARG;
    if (!slot_used(fs, slot))
        return NFS_ERR_NOT_FOUND;
    uint8_t e[ENT_SIZE];
    int rc = read_entry(fs, slot, e);
    if (rc)
        return rc;
    uint32_t size = get32(e + E_SIZE);
    if (off >= size)
        return 0;
    if (len > size - off)
        len = size - off;
    if (len > INT32_MAX)
        len = INT32_MAX;
    const flash_dev_t *d = fs->dev;
    uint32_t bs = block_bytes(fs), b = fs->first[slot];
    for (uint32_t i = off / bs; i > 0 && b != NFS_NONE; i--)
        b = fs->next[b];
    bool ecc = false;
    uint32_t done = 0;
    while (done < len) {
        if (b == NFS_NONE)
            return NFS_ERR_CORRUPT;
        uint32_t in_blk = (off + done) % bs, pg = in_blk / d->page_size, po = in_blk % d->page_size;
        uint32_t n = d->page_size - po;
        if (n > len - done)
            n = len - done;
        int r = d->read(d->ctx, b * d->pages_per_block + pg, po, buf + done, n);
        if (r == FLASH_DEV_ERR_ECC)
            ecc = true;
        else if (r < 0)
            return NFS_ERR_IO;
        done += n;
        if ((off + done) % bs == 0u)
            b = fs->next[b];
    }
    if (ecc) {
        fs->stat_ecc++;
        return NFS_ERR_ECC;
    }
    return (int32_t)len;
}

/* Next free data block (next-fit), erased; NFS_NONE if there is none. */
static uint16_t alloc_block(nfs_t *fs)
{
    const flash_dev_t *d = fs->dev;
    uint32_t span = fs->data_end - NFS_FIRST_DATA;
    for (uint32_t i = 0; i < span; i++) {
        uint32_t b = fs->alloc_cursor;
        fs->alloc_cursor = b + 1u >= fs->data_end ? NFS_FIRST_DATA : b + 1u;
        if (bit(fs->used, b) || bit(fs->bad, b))
            continue;
        if (d->is_bad(d->ctx, b)) {
            set_bit(fs->bad, b, true);
            continue;
        }
        if (d->erase(d->ctx, b) < 0) {
            mark_block_bad(fs, b);
            continue;
        }
        return (uint16_t)b;
    }
    return NFS_NONE;
}

/* Programs the full page[] (rest FFh up to the page size) as the next page of the writer. */
static int flush_page(nfs_t *fs)
{
    const flash_dev_t *d = fs->dev;
    uint32_t prog = fs->w_size - fs->w_page_fill; /* bytes programmed so far */
    uint32_t pg = (prog / d->page_size) % d->pages_per_block;
    if (fs->w_last != NFS_NONE && bit(fs->bad, fs->w_last))
        return NFS_ERR_IO; /* a program of the writer failed: only nfs_abort helps */
    if (pg == 0u) {
        uint16_t b = alloc_block(fs);
        if (b == NFS_NONE)
            return NFS_ERR_FULL;
        set_bit(fs->used, b, true);
        fs->next[b] = NFS_NONE;
        if (fs->w_first == NFS_NONE)
            fs->w_first = b;
        else
            fs->next[fs->w_last] = b;
        fs->w_last = b;
    }
    memset(fs->page + fs->w_page_fill, 0xFF, d->page_size - fs->w_page_fill);
    if (d->prog(d->ctx, (uint32_t)fs->w_last * d->pages_per_block + pg, fs->page) < 0) {
        mark_block_bad(fs, fs->w_last);
        return NFS_ERR_IO;
    }
    fs->w_page_fill = 0;
    return NFS_OK;
}

int nfs_create(nfs_t *fs, const char *name, uint8_t group)
{
    if (!fs->mounted)
        return NFS_ERR_ARG;
    if (fs->w_open)
        return NFS_ERR_BUSY;
    if (!name_ok(name) || group > 4u)
        return NFS_ERR_ARG;
    if (nfs_find(fs, name) != NFS_NONE)
        return NFS_ERR_EXISTS;
    uint16_t slot = 0;
    while (slot < NFS_MAX_FILES && slot_used(fs, slot))
        slot++;
    if (slot >= NFS_MAX_FILES)
        return NFS_ERR_FULL;
    memset(&fs->w_meta, 0, sizeof fs->w_meta);
    strcpy(fs->w_meta.name, name);
    fs->w_meta.group = group;
    fs->w_open = true;
    fs->w_slot = slot;
    fs->w_first = fs->w_last = NFS_NONE;
    fs->w_size = 0;
    fs->w_page_fill = 0;
    return NFS_OK;
}

int nfs_write(nfs_t *fs, const uint8_t *data, uint32_t len)
{
    if (!fs->mounted || !fs->w_open || (!data && len))
        return NFS_ERR_ARG;
    uint32_t ps = fs->dev->page_size;
    while (len > 0) {
        if (fs->w_page_fill == ps) {
            int rc = flush_page(fs);
            if (rc)
                return rc;
        }
        uint32_t n = ps - fs->w_page_fill;
        if (n > len)
            n = len;
        if (fs->w_size + n < fs->w_size)
            return NFS_ERR_FULL; /* 4 GB */
        memcpy(fs->page + fs->w_page_fill, data, n);
        fs->w_page_fill += n;
        fs->w_size += n;
        data += n;
        len -= n;
    }
    if (fs->w_page_fill == ps)
        return flush_page(fs);
    return NFS_OK;
}

int nfs_close(nfs_t *fs, const nfs_meta_t *extra)
{
    if (!fs->mounted || !fs->w_open)
        return NFS_ERR_ARG;
    if (fs->w_page_fill > 0u) {
        int rc = flush_page(fs);
        if (rc)
            return rc;
    }
    nfs_meta_t m = fs->w_meta;
    m.size = fs->w_size;
    m.order = fs->count;
    if (extra) {
        m.kbps = extra->kbps;
        m.rate_hz_div = extra->rate_hz_div;
        m.dur_ms = extra->dur_ms;
    }
    fs->first[fs->w_slot] = fs->w_first;
    fs->order[fs->w_slot] = fs->count;
    fs->count++;
    fs->w_open = false;
    int rc = commit(fs, fs->w_slot, &m, true);
    if (rc)
        return fail_commit(fs, rc); /* the upload's blocks are free again */
    return NFS_OK;
}

void nfs_abort(nfs_t *fs)
{
    if (!fs->mounted || !fs->w_open)
        return;
    uint16_t b = fs->w_first;
    while (b != NFS_NONE) {
        uint16_t n = fs->next[b];
        set_bit(fs->used, b, false);
        fs->next[b] = NFS_NONE;
        b = n;
    }
    fs->w_open = false;
    fs->w_first = fs->w_last = NFS_NONE;
    fs->w_size = fs->w_page_fill = 0;
}

/* Common checks of the directory changes. */
static int change_ok(const nfs_t *fs, uint16_t slot)
{
    if (!fs->mounted)
        return NFS_ERR_ARG;
    if (fs->w_open)
        return NFS_ERR_BUSY;
    return slot_used(fs, slot) ? NFS_OK : NFS_ERR_NOT_FOUND;
}

int nfs_delete(nfs_t *fs, uint16_t slot)
{
    int rc = change_ok(fs, slot);
    if (rc)
        return rc;
    uint16_t pos = fs->order[slot];
    uint16_t b = fs->first[slot];
    while (b != NFS_NONE) {
        uint16_t n = fs->next[b];
        set_bit(fs->used, b, false);
        fs->next[b] = NFS_NONE;
        b = n;
    }
    fs->first[slot] = fs->order[slot] = NFS_NONE;
    for (uint16_t s = 0; s < NFS_MAX_FILES; s++)
        if (slot_used(fs, s) && fs->order[s] > pos)
            fs->order[s]--;
    fs->count--;
    rc = commit(fs, NFS_NONE, NULL, true);
    return rc ? fail_commit(fs, rc) : NFS_OK;
}

int nfs_set_meta(nfs_t *fs, uint16_t slot, const nfs_meta_t *m)
{
    int rc = change_ok(fs, slot);
    if (rc)
        return rc;
    if (!m || !name_ok(m->name) || m->group > 4u)
        return NFS_ERR_ARG;
    uint16_t other = nfs_find(fs, m->name);
    if (other != NFS_NONE && other != slot)
        return NFS_ERR_EXISTS;
    nfs_meta_t cur;
    rc = nfs_stat(fs, slot, &cur);
    if (rc)
        return rc;
    nfs_meta_t n = *m;
    n.size = cur.size;
    rc = commit(fs, slot, &n, true);
    return rc ? fail_commit(fs, rc) : NFS_OK;
}

int nfs_move(nfs_t *fs, uint16_t slot, uint16_t new_pos)
{
    int rc = change_ok(fs, slot);
    if (rc)
        return rc;
    if (new_pos >= fs->count)
        return NFS_ERR_ARG;
    uint16_t old = fs->order[slot];
    if (old == new_pos)
        return NFS_OK;
    for (uint16_t s = 0; s < NFS_MAX_FILES; s++) {
        if (!slot_used(fs, s) || s == slot)
            continue;
        if (old < new_pos && fs->order[s] > old && fs->order[s] <= new_pos)
            fs->order[s]--;
        else if (old > new_pos && fs->order[s] >= new_pos && fs->order[s] < old)
            fs->order[s]++;
    }
    fs->order[slot] = new_pos;
    rc = commit(fs, NFS_NONE, NULL, true);
    return rc ? fail_commit(fs, rc) : NFS_OK;
}
