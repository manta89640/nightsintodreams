#include "snd_stage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset.h"
#include "be.h"
#include "platform/platform.h"

/* From the game (func_06032608 and after, snd_variant_order_table): the
 * playlist written to sound RAM 0x7C0, and which of a part's four sequence
 * banks each variant number selects. Same as tools/snd_render.py. */
static const struct {
    const char *stem;
    uint8_t playlist[12];
    uint8_t order[4];
} stages[] = {
    { "ALPS", { 0, 1, 2, 3, 4, 5, 6, 0x80, 0, 0xFF }, { 0, 3, 1, 2 } },
    { "SNOW", { 0, 1, 2, 3, 4, 5, 0x80, 0, 0xFF }, { 0, 1, 3, 2 } },
    { "FORE", { 0, 1, 2, 3, 4, 0x80, 0, 0xFF }, { 0, 1, 2, 3 } },
    { "SEA", { 0, 1, 2, 3, 4, 5, 0x80, 1, 0xFF }, { 0, 2, 1, 3 } },
    { "RUBB", { 0, 1, 2, 3, 4, 5, 0x80, 0, 0xFF }, { 0, 1, 3, 2 } },
    { "MAG", { 0, 1, 2, 3, 4, 5, 0x80, 0, 0xFF }, { 0, 3, 2, 1 } },
};

/* The *SEQ file: a copy of the area map, then four one-song sequence banks per part. */
static unsigned find_banks(const uint8_t *seq, size_t size, uint32_t *off, unsigned max)
{
    unsigned n = 0;
    for (size_t o = 0x1000; o + 16 < size && n < max; o += 2) {
        if (be16(seq + o) != 1 || be32(seq + o + 2) != 6)
            continue;
        unsigned ppqn = be16(seq + o + 6), ntempo = be16(seq + o + 8);
        unsigned track = be16(seq + o + 10), loop = be16(seq + o + 12);
        if (8 + ntempo * 8 == track && loop < track && ppqn >= 24 && ppqn <= 960)
            off[n++] = (uint32_t)o;
    }
    return n;
}

bool snd_stage_load(struct snd_stage *st, const char *stem, unsigned variant)
{
    char name[24];
    unsigned which = 0;
    memset(st, 0, sizeof *st);
    while (which < sizeof stages / sizeof stages[0] && strcmp(stages[which].stem, stem))
        which++;
    if (which == sizeof stages / sizeof stages[0])
        return false;

    snprintf(name, sizeof name, "%sSND.PRS", stem);
    st->snd = asset_load(name, &st->snd_size);
    snprintf(name, sizeof name, "%sSEQ.PRS", stem);
    st->seq = asset_load(name, &st->seq_size);
    st->tsk = asset_load("SDDRVS.TSK", &st->tsk_size);
    st->words = st->snd ? malloc(st->snd_size) : NULL;
    if (!st->snd || !st->seq || !st->tsk || !st->words || !snd_banks_parse(&st->banks, st->snd, st->snd_size)) {
        snd_stage_free(st);
        return false;
    }
    snd_fast_words(st->snd, st->snd_size, st->words);

    uint32_t off[SND_PARTS * 4];
    unsigned n = find_banks(st->seq, st->seq_size, off, SND_PARTS * 4);
    st->nparts = n / 4;
    for (unsigned p = 0; p < st->nparts; p++) {
        uint32_t o = off[p * 4 + stages[which].order[variant & 3]];
        st->parts[p] = (struct snd_part){ st->seq + o, st->seq_size - o };
    }
    st->playlist = stages[which].playlist;
    return st->nparts > 0;
}

void snd_stage_free(struct snd_stage *st)
{
    free(st->snd);
    free(st->seq);
    free(st->tsk);
    free(st->words);
    memset(st, 0, sizeof *st);
}

bool snd_stage_start(const struct snd_stage *st, struct snd_song *song)
{
    snd_driver(st->tsk, st->tsk_size);
    return snd_song_start(song, &st->banks, st->parts, st->nparts, st->playlist);
}

bool snd_stage_start_fast(const struct snd_stage *st, struct snd_fast *fast, unsigned rate)
{
    snd_driver(st->tsk, st->tsk_size);
    return snd_fast_start(fast, &st->banks, st->parts, st->nparts, st->playlist, rate, st->words);
}

unsigned snd_stage_effect_script(const struct snd_stage *st, struct snd_command *cmd, unsigned max)
{
    unsigned n = 0, i = 0;
    for (unsigned bank = 1; bank <= 3; bank++) {
        const struct snd_banks *b = &st->banks;
        if (!b->seq[bank] || b->seq_size[bank] < 2)
            continue;
        unsigned songs = be16(st->snd + (b->seq[bank] - SND_RAM_SND));
        for (unsigned song = 0; song < songs; song++, i++) {
            uint32_t at = SND_RATE + 6615u * i;
            unsigned ctl = 1 + i % 7;
            if (n < max)
                cmd[n++] = (struct snd_command){ at, 1, (uint8_t)ctl, (uint8_t)bank, (uint8_t)song };
            if (i % 4 == 3 && n < max)
                cmd[n++] = (struct snd_command){ at + 3087, 2, (uint8_t)ctl, 0, 0 };
        }
    }
    return n;
}
