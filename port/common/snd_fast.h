/*
 * The music for machines that can't afford the exact player (snd.h): the same
 * driver and sequencer deciding what every slot plays, and a mixer that works
 * a sequencer period (2 ms) at a time instead of a sample at a time, at any
 * output rate. What it approximates is in docs/sound.md; tests/test_snd_fast.py
 * holds it to the exact player.
 */
#ifndef PORT_COMMON_SND_FAST_H
#define PORT_COMMON_SND_FAST_H

#include "snd.h"

#define SND_FAST_RATE_MIN 8000
#define SND_FAST_RATE_MAX 48000
#define SND_FAST_FRAMES   100       /* most output frames in one sequencer period */
#define SND_FAST_BUSES    4         /* left, right, and what is sent to the echo and to the tone filter */
#define SND_FAST_DELAY    16384     /* echo memory, in output frames */
#define SND_FAST_PAST     4         /* samples back that FM can listen */

/* The stage's effect program (docs/sound.md), recognised and rebuilt for the
 * output rate: an echo with two taps, each fed back through a low-pass... */
struct snd_fast_echo {
    bool on;
    uint8_t input;              /* the DSP input (ISEL) it takes */
    uint8_t out[2];             /* the DSP outputs (EFREG) of its two taps */
    uint16_t tap[2];            /* their delays, in output frames */
    int16_t damp_a, damp_b;     /* the low-pass: y = a * y + b * (x + x'), 1.12 */
    int16_t feedback, wet, dry, gain;
    int32_t low[2], held;       /* low-pass state, and the input of the frame before */
    uint32_t at;                /* where the next frame is written */
    int32_t first, out_held[2]; /* at half rate: the first frame of a pair, and the output held */
    bool odd;
};

/* ...and a two-pole filter on another input: y = b . x + a . y, 1.14. */
struct snd_fast_tone {
    bool on;
    uint8_t input, out;
    int32_t b[3], a[2];
    int32_t x[2], y[2], held;
    int32_t first, out_held;    /* at half rate, as the echo's */
    bool odd;
};

/* An ordinary slot as its mixing loop takes it and leaves it. */
struct snd_fast_voice {
    const void *data;           /* the sample: bytes, or 16-bit words in the machine's byte order */
    uint32_t pos, step;         /* read position and its step per frame, 15 bits of fraction */
    uint32_t owed;              /* steps' lost bits added up: 15 more bits of position */
    uint16_t step_rest;         /* the 15 bits of the step below its last */
    uint32_t end, loop_len;     /* where the sample ends and how far back it loops (0: it stops) */
    int32_t level, ramp;        /* its level (0x7FFFFFFF: full) and what each frame adds */
    int16_t left, right, sent;  /* what it adds to each bus, 1.14 */
    uint8_t wide, send;         /* which loop mixes it: 16-bit samples, and the bus it sends to (0: none) */
};

struct snd_hw;

struct snd_fast {
    struct snd_song song;       /* the driver, and the slots' registers and envelopes */
    struct snd_hw *hw;          /* hardware voices (snd_hw.h) to hand ordinary voices to, or NULL */
    uint32_t frame;             /* output frames made so far: the hardware voices' clock */
    bool fm_half;               /* FM worked out every other SCSP sample, each held for two: half the cost */
    bool effect_half;           /* the effect at half the output rate (snd_fast_effect_half) */
    const int16_t *words;       /* the *SND file as 16-bit words in the machine's byte order */
    uint32_t rate;
    uint32_t pitch_scale;       /* SCSP samples per output frame, 8.24 */
    uint32_t per_rate;          /* (1 << 28) / rate */
    uint32_t ahead;             /* from the start of the next block to the next output frame, in 1/SND_RATE of a frame */
    bool started;
    uint16_t until_pitch;       /* SCSP samples until the driver's next pitch pass */
    int32_t level[SND_SLOTS];   /* each slot's level where the last block left it */
    struct snd_fast_voice voice[SND_SLOTS];
    uint32_t plain;             /* the slots the last block mixed as ordinary voices and left playing */
    uint32_t faded;             /* released notes the last block faded out */
    /* Slots rendered at the SCSP's rate, FM and what it listens to: which they
     * were in the last block (bit per slot) and how many samples it had, their
     * outputs then after the few before, and their sum after its last before. */
    uint32_t careful;
    uint8_t careful_samples;
    int16_t past[SND_SLOTS][SND_FAST_PAST + 88];
    int32_t careful_last[SND_FAST_BUSES];
    struct snd_fast_echo echo;
    struct snd_fast_tone tone;
    int16_t through[16][2];     /* DSP inputs that the program only passes on: their level, left and right, 1.14 */
    /* Notes played some other way (snd_fast_quiet): the sequence control numbers
     * whose notes are, bit per number, and the slots playing such notes. */
    uint8_t quiet_seq;
    uint32_t quiet;
    /* frames rendered and not yet taken */
    unsigned out_at, out_left;
    int16_t out[SND_FAST_FRAMES * 2];
    int16_t delay[SND_FAST_DELAY];
};

/* The *SND file as the mixing loops read 16-bit samples from it: every two
 * bytes a word in the machine's byte order. words has room for size / 2. */
void snd_fast_words(const uint8_t *snd, size_t size, int16_t *words);

/* As snd_song_start, for output at `rate` frames a second. words is the file by
 * snd_fast_words, and has to stay; without it (NULL) 16-bit samples still
 * play, but slowly. */
bool snd_fast_start(struct snd_fast *f, const struct snd_banks *banks, const struct snd_part *parts,
                    unsigned nparts, const uint8_t *playlist, unsigned rate, const int16_t *words);

/* Where the time goes, for checks: set snd_fast_clock to a running counter
 * (NULL, as at the start: not measured), and the renderer adds its readings up
 * in snd_fast_profile by what it was doing: the driver, envelopes and the rest
 * of each block's bookkeeping, the hardware voices', FM and what it listens to
 * (at the SCSP's rate) and bringing it to the output rate, the ordinary voices
 * it mixes, the effect. */
struct snd_fast_profile {
    uint32_t slots, hardware, careful, careful_out, plain, effect;
};
extern uint32_t (*snd_fast_clock)(void);
extern struct snd_fast_profile snd_fast_profile;

/* The effect (echo and tone filter) at half the output rate from now on: half
 * its cost, and nothing above a quarter of the rate in what comes back from it. */
void snd_fast_effect_half(struct snd_fast *f);

/* Leaves the notes that sequence control number ctl starts from now on out of
 * the mix (quiet), or brings them back: the platform plays them some other way,
 * as a recording, say. The driver still plays them, so they take the slots
 * they would. With quiet false, the notes ctl is playing are heard again from
 * the next sequencer period on (a released note's tail, say), and so are those
 * it starts after.
 * What is left out of the mix, so or by song.mute and song.mute_seq, is not
 * worked out either, unless a slot that is heard listens to it (FM). */
void snd_fast_quiet(struct snd_fast *f, unsigned ctl, bool quiet);

/* With hardware voices, set f->hw after snd_fast_start: the voices it can hand
 * on are no longer in what it renders, but in hw's events. */

/* Renders frames of interleaved stereo at the rate it was started with.
 * song.mute and song.no_effect, for tools, are to be set before the first.
 * Songs share the buffers a block is mixed in: not for two threads at once. */
void snd_fast_render(struct snd_fast *f, int16_t *out, unsigned frames);

#endif
