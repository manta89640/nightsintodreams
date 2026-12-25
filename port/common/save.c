#include "save.h"

#include <string.h>

#include "be.h"

/* {magic, version, bytes, checksum of the rest}, then the record, then the scores */
#define MAGIC 0x4E694733u                /* "NiG3" */
enum { VERSION = 1, HEAD = 12, NAME = 8 };

/* CRC-32, as in zip files */
static uint32_t checksum(const uint8_t *p, size_t n)
{
    uint32_t crc = ~0u;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    return ~crc;
}

void save_pack(uint8_t out[SAVE_BYTES], const struct select_record *record, const struct score_table *scores)
{
    memset(out, 0, SAVE_BYTES);
    uint8_t *to = out + HEAD;
    memcpy(to, record->name, NAME);
    to[NAME] = (uint8_t)record->place;
    to += NAME + 4;
    for (unsigned i = 0; i < SELECT_PLACES; i++, to += 4)
        store_be32(to, record->best[i]);
    for (unsigned i = 0; i < SCORE_DREAMS * SCORE_PLACES; i++, to += 24) {
        const struct score_entry *e = &scores->best[i / SCORE_PLACES][i % SCORE_PLACES];
        to[0] = e->who;
        to[1] = (uint8_t)e->boss;
        to[2] = e->times;
        to[3] = e->link;
        store_be32(to + 4, e->total);
        for (unsigned m = 0; m < SCORE_MARES; m++)
            store_be32(to + 8 + 4 * m, e->mare[m]);
    }
    store_be32(out, MAGIC);
    store_be16(out + 4, VERSION);
    store_be16(out + 6, SAVE_BYTES);
    store_be32(out + 8, checksum(out + HEAD, SAVE_BYTES - HEAD));
}

bool save_unpack(const uint8_t *in, size_t size, struct select_record *record, struct score_table *scores)
{
    if (size != SAVE_BYTES || be32(in) != MAGIC || be16(in + 4) != VERSION || be16(in + 6) != SAVE_BYTES ||
        be32(in + 8) != checksum(in + HEAD, SAVE_BYTES - HEAD) || in[HEAD + NAME] >= SELECT_PLACES)
        return false;
    const uint8_t *from = in + HEAD;
    memset(record, 0, sizeof *record);
    memcpy(record->name, from, NAME);
    record->place = (int8_t)from[NAME];
    from += NAME + 4;
    for (unsigned i = 0; i < SELECT_PLACES; i++, from += 4)
        record->best[i] = be32(from);
    for (unsigned i = 0; i < SCORE_DREAMS * SCORE_PLACES; i++, from += 24) {
        struct score_entry *e = &scores->best[i / SCORE_PLACES][i % SCORE_PLACES];
        *e = (struct score_entry){ .who = from[0], .boss = (int8_t)from[1], .times = from[2], .link = from[3],
                                   .total = be32(from + 4) };
        for (unsigned m = 0; m < SCORE_MARES; m++)
            e->mare[m] = be32(from + 8 + 4 * m);
    }
    return true;
}
