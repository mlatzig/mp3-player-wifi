#include "mp3pw/posstore.h"

#include <string.h>

#include "mp3pw/config.h"   /* config_crc32() */

/* Slot layout (little-endian): magic "M3PS", version u16, payload length u16, seq u32, payload, CRC-32 over all
 * before it, rest 0. Payload: group, volume_att, rewind_s, 0, per group slot u16 + name_crc u32 + pos u32,
 * names 5 x 16, colours 5 x u32. */
#define PS_VERSION 1u
#define PS_HDR 12u
#define PS_PAYLOAD (4u + PS_GROUPS * 10u + PS_GROUPS * PS_GROUP_NAME + PS_GROUPS * 4u)
#define PS_CRC_AT (PS_HDR + PS_PAYLOAD)

typedef char ps_size_check[(PS_CRC_AT + 4u <= PS_SLOT_SIZE) ? 1 : -1];

static const uint8_t magic[4] = { 'M', '3', 'P', 'S' };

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
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16);
}

void ps_defaults(ps_state_t *st)
{
    memset(st, 0, sizeof *st);
    st->rewind_s = PS_REWIND_DEFAULT_S;
    for (unsigned g = 0; g < PS_GROUPS; g++)
        st->pos[g].slot = PS_NO_FILE;
}

/* Returns true and the sequence number if the slot is valid. */
static bool slot_valid(const uint8_t *b, uint32_t *seq)
{
    if (memcmp(b, magic, 4) != 0 || get16(b + 4) != PS_VERSION || get16(b + 6) != PS_PAYLOAD)
        return false;
    if (get32(b + PS_CRC_AT) != config_crc32(b, PS_CRC_AT))
        return false;
    *seq = get32(b + 8);
    return true;
}

static void decode(const uint8_t *b, ps_state_t *st)
{
    const uint8_t *p = b + PS_HDR;
    st->group = p[0] <= 4 ? p[0] : 0;
    st->volume_att = p[1];
    st->rewind_s = p[2] <= PS_REWIND_MAX_S ? p[2] : PS_REWIND_MAX_S;
    p += 4;
    for (unsigned g = 0; g < PS_GROUPS; g++, p += 10) {
        st->pos[g].slot = get16(p);
        st->pos[g].name_crc = get32(p + 2);
        st->pos[g].pos = get32(p + 6);
    }
    for (unsigned g = 0; g < PS_GROUPS; g++, p += PS_GROUP_NAME) {
        memcpy(st->name[g], p, PS_GROUP_NAME);
        st->name[g][PS_GROUP_NAME - 1] = 0;
    }
    for (unsigned g = 0; g < PS_GROUPS; g++, p += 4)
        st->color[g] = get32(p);
}

bool ps_load(posstore_t *ps, const ps_mem_t *mem, ps_state_t *st)
{
    static const uint16_t addr[2] = { PS_SLOT_A, PS_SLOT_B };
    uint8_t buf[PS_CRC_AT + 4u];
    bool found = false;
    uint32_t best = 0;
    unsigned best_slot = 0;

    ps->mem = mem;
    ps->seq = 0;
    ps->next = 0;
    ps->saves = 0;
    ps->save_errors = 0;
    ps_defaults(st);
    for (unsigned i = 0; i < 2; i++) {
        uint32_t seq;
        if (mem->read(mem->ctx, addr[i], buf, sizeof buf) != 0 || !slot_valid(buf, &seq))
            continue;
        if (!found || seq > best) {
            found = true;
            best = seq;
            best_slot = i;
            decode(buf, st);
        }
    }
    if (found) {
        ps->seq = best;
        ps->next = (uint8_t)(1u - best_slot);
    }
    return found;
}

/* Copies a name of at most 15 bytes; a UTF-8 sequence split by the cut is dropped completely. */
static void put_name(uint8_t *dst, const char *src)
{
    size_t len = 0;
    while (len < PS_GROUP_NAME && src[len] != 0)
        len++;
    if (len == PS_GROUP_NAME) {
        len = PS_GROUP_NAME - 1;
        if (((uint8_t)src[len] & 0xC0u) == 0x80u) {   /* cut inside a sequence: remove it with its lead byte */
            while (len > 0 && ((uint8_t)src[len - 1] & 0xC0u) == 0x80u)
                len--;
            if (len > 0)
                len--;
        }
    }
    memset(dst, 0, PS_GROUP_NAME);
    memcpy(dst, src, len);
}

int ps_save(posstore_t *ps, const ps_state_t *st)
{
    uint8_t buf[PS_SLOT_SIZE];
    uint8_t *p;
    const uint32_t addr = ps->next ? PS_SLOT_B : PS_SLOT_A;
    const uint32_t seq = ps->seq + 1;

    memset(buf, 0, sizeof buf);
    put16(buf + 4, PS_VERSION);
    put16(buf + 6, PS_PAYLOAD);
    put32(buf + 8, seq);
    p = buf + PS_HDR;
    p[0] = st->group <= 4 ? st->group : 0;
    p[1] = st->volume_att;
    p[2] = st->rewind_s <= PS_REWIND_MAX_S ? st->rewind_s : PS_REWIND_MAX_S;
    p[3] = 0;
    p += 4;
    for (unsigned g = 0; g < PS_GROUPS; g++, p += 10) {
        put16(p, st->pos[g].slot);
        put32(p + 2, st->pos[g].name_crc);
        put32(p + 6, st->pos[g].pos);
    }
    for (unsigned g = 0; g < PS_GROUPS; g++, p += PS_GROUP_NAME)
        put_name(p, st->name[g]);
    for (unsigned g = 0; g < PS_GROUPS; g++, p += 4)
        put32(p, st->color[g]);

    memcpy(buf, magic, 4);
    put32(buf + PS_CRC_AT, config_crc32(buf, PS_CRC_AT));

    if (ps->mem->write(ps->mem->ctx, addr, buf, PS_SLOT_SIZE) != 0) {
        ps->save_errors++;
        return -1;
    }
    ps->seq = seq;
    ps->next ^= 1u;
    ps->saves++;
    return 0;
}
