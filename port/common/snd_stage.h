/* A stage's music, set up the way the game sets it up: its *SND file, the
 * driver, and the playlist of parts (docs/sound.md). */
#ifndef PORT_COMMON_SND_STAGE_H
#define PORT_COMMON_SND_STAGE_H

#include "snd.h"
#include "snd_fast.h"

struct snd_stage {
    uint8_t *snd, *seq, *tsk;
    int16_t *words;             /* snd for the fast renderer (snd_fast_words) */
    size_t snd_size, seq_size, tsk_size;
    struct snd_banks banks;
    struct snd_part parts[SND_PARTS];
    unsigned nparts;
    const uint8_t *playlist;
};

/* stem: ALPS, SNOW, FORE, SEA, RUBB or MAG. variant 0-3 picks the same variant
 * of every part. Logs and returns false if a file is missing. */
bool snd_stage_load(struct snd_stage *st, const char *stem, unsigned variant);
void snd_stage_free(struct snd_stage *st);

bool snd_stage_start(const struct snd_stage *st, struct snd_song *song);
/* The same for the fast renderer, at `rate` frames a second. */
bool snd_stage_start_fast(const struct snd_stage *st, struct snd_fast *fast, unsigned rate);

#endif
