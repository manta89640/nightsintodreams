/*
 * Hardware voices for the fast renderer (snd_fast.h): its ordinary voices, the
 * ones it mixes with a plain read-interpolate-scale loop, handed to a console's
 * own sound channels instead (the DS has 16: sample start, loop, volume, pan and
 * rate, no interpolation). The renderer keeps the driver, the envelopes, FM and
 * the effect DSP, and still mixes what it can't hand on; for each voice it hands
 * on it writes timed events: start a channel on a sample, set its volume and pan,
 * set its rate, stop it. The platform plays the events when the renderer's own
 * output reaches their time. docs/sound.md, "Hardware voices".
 */
#ifndef PORT_COMMON_SND_HW_H
#define PORT_COMMON_SND_HW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "snd.h"

#define SND_HW_CHANNELS 16
#define SND_HW_EVENTS   4096    /* events waiting to be played: more than an eighth of a second's */
#define SND_HW_SAMPLES  1024    /* different samples a stage's tone banks can hold */
#define SND_HW_VOLUME   2048    /* a channel's volume: 0-2047, linear */
#define SND_HW_CLOCK    16756991u   /* the DS's sound clock: a channel's timer counts this, per second */

/* A layer's sample as a channel plays it: 16-bit little-endian or signed 8-bit
 * words, 4-byte aligned, its loop start a whole number of words in (silence
 * is put before it for that) and its loop a whole number of words long (the
 * loop is repeated for that). */
struct snd_hw_sample {
    uint32_t key[2];            /* the slot registers it plays for: start address and format, loop start and end */
    void *data;
    uint32_t loop_words, words; /* where the loop starts, and the whole, in 32-bit words */
    uint16_t pad;               /* samples of silence before the sample's own first */
    bool pcm16, loop;
};

enum { SND_HW_START, SND_HW_LEVEL, SND_HW_RATE, SND_HW_STOP };

struct snd_hw_event {
    uint32_t frame;             /* when: the renderer's output frame (it plays at its own rate) */
    uint8_t op, ch;
    uint16_t volume;            /* START, LEVEL: 0-2047 */
    uint8_t pan;                /* START, LEVEL: 0 left - 64 - 127 right */
    uint16_t timer;             /* START, RATE: the channel's timer, sound clock periods a sample */
    const struct snd_hw_sample *sample;     /* START */
};

struct snd_hw_stats {
    uint32_t starts;            /* notes started on a channel */
    uint32_t taken;             /* of those, on a channel taken from a voice still sounding */
    uint32_t moved;             /* voices so taken from that went on in the renderer's own mix */
    uint32_t dropped;           /* voices so taken from that were let go (released, quiet) */
    uint32_t mixed;             /* notes left to the renderer's own mix: no channel, or no sample for them */
    uint32_t events, lost;      /* events written, and not written for want of room */
    uint32_t blocks, own, sent; /* blocks, and the ordinary voices in them the renderer mixed, and sends it made */
};

struct snd_hw {
    unsigned channels;          /* how many channels voices may use */
    uint8_t channel[SND_HW_CHANNELS];       /* the console's numbers for them */
    bool sends;                 /* voices still send to the effect DSP (mixed in software, mono) */
    /* the voices */
    int8_t slot_channel[SND_SLOTS];         /* which of `channels` a slot plays on, -1: none */
    int8_t channel_slot[SND_HW_CHANNELS];
    uint32_t started[SND_HW_CHANNELS];      /* the block its note started on */
    const struct snd_hw_sample *playing[SND_HW_CHANNELS];
    uint16_t volume[SND_HW_CHANNELS], timer[SND_HW_CHANNELS];
    uint32_t step[SND_HW_CHANNELS], sides[SND_HW_CHANNELS];    /* what the timer and the pan were worked out from */
    uint8_t pan[SND_HW_CHANNELS];
    uint32_t blocks;
    /* the samples, by the slot registers that play them */
    struct snd_hw_sample sample[SND_HW_SAMPLES];
    unsigned samples;
    size_t sample_bytes;
    /* events, from the renderer to the player: one writer, one reader */
    struct snd_hw_event event[SND_HW_EVENTS];
    volatile uint32_t head, tail;
    struct snd_hw_stats stats;
};

/* Sets hw up to use `channels` of the console's channels (their numbers in
 * `numbers`), and converts every layer's sample of the stage's tone banks.
 * words is the *SND file by snd_fast_words. False if memory ran out. */
bool snd_hw_init(struct snd_hw *hw, const struct snd_banks *banks, const int16_t *words, const uint8_t *numbers,
                 unsigned channels);
void snd_hw_free(struct snd_hw *hw);

/* The next event, if there is one due by `frame` (or any, with frame -1). */
bool snd_hw_next(struct snd_hw *hw, uint32_t frame, struct snd_hw_event *e);

/* For the renderer (snd_fast.c). */
const struct snd_hw_sample *snd_hw_find(const struct snd_hw *hw, const struct snd_slot *t);
void snd_hw_put(struct snd_hw *hw, const struct snd_hw_event *e);

#endif
