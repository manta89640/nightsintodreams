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

/* A sound effect command, at sample `at` (of SND_RATE): op 1 starts bank:song
 * on control number ctl, op 2 stops ctl. */
struct snd_command {
    uint32_t at;
    uint8_t op, ctl, bank, song;
};

/* Every sound effect of the stage, one each 150 ms from 1 s on, each on the
 * next of control numbers 1-7 and every fourth stopped 70 ms in: what tools/
 * snd_render.py effect_script plays, for checks. Returns how many, at most max. */
unsigned snd_stage_effect_script(const struct snd_stage *st, struct snd_command *cmd, unsigned max);

#endif
