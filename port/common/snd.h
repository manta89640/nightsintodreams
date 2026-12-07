/*
 * Saturn sound data played without the 68000 driver: Sega's sound area map,
 * tone banks and sequences (docs/sound.md), a sequencer, and a software mixer
 * standing in for the SCSP's 32 slots.
 */
#ifndef PORT_COMMON_SND_H
#define PORT_COMMON_SND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SND_RATE   44100   /* the SCSP's output rate */
#define SND_VOICES 32      /* SCSP slots */
#define SND_BANKS  16

/* The tone banks of a *SND file, by bank id, as its area map places them. */
struct snd_banks {
    const uint8_t *bank[SND_BANKS];
    size_t size[SND_BANKS];
};

/* The 68000 driver (SDDRVS.TSK): its pitch tables decide how far notes can go
 * (docs/sound.md). Without it, pitch is the plain key - unity key formula. */
void snd_driver(const uint8_t *tsk, size_t size);

/* snd is a *SND file, which the game loads at sound RAM 0xA000. */
bool snd_banks_parse(struct snd_banks *b, const uint8_t *snd, size_t size);

struct snd_voice {
    bool on, released;
    uint8_t ch, key;
    const uint8_t *layer;   /* the tone bank layer playing */
    const int8_t *pcm8;
    const uint8_t *pcm16;   /* big-endian */
    uint32_t loop_start, loop_end;   /* samples */
    uint8_t loop_mode;
    uint64_t pos;           /* 32.32 sample position */
    uint32_t step;          /* 8.24 source samples per output sample, before bend and LFO */
    uint8_t unity;          /* the layer's unity key */
    int8_t rate_base;       /* key rate scaling: added to every envelope rate */
    int8_t fine;            /* 1/256 semitone */
    int32_t env;            /* envelope attenuation, 1/256 dB (0 = full) */
    uint32_t attack;        /* attack ramp, linear 0-65536 */
    uint8_t bend_range;     /* semitones */
    uint8_t env_stage;      /* attack, decay 1, decay 2, release */
    int32_t level;          /* slot output level: total level and velocity, 1.15 */
    int32_t gain_l, gain_r; /* direct send: send level, pan, channel volume; 1.15 */
    /* FM: the slot adds two entries of the SCSP's stack of recent slot outputs
     * to its sample read position (docs/sound.md) */
    uint8_t mdl;            /* modulation level, 0 = none */
    uint8_t mdxsl, mdysl;   /* stack positions, relative to this slot's own */
    bool stack_write;       /* STWINH clear: the slot's output goes on the stack */
    /* LFO, from the layer's copy of slot register 0x12 */
    uint16_t lfo;           /* LFORE, LFOF, PLFOWS, PLFOS, ALFOWS, ALFOS */
    uint32_t lfo_phase, lfo_inc;
    int32_t lfo_cents;      /* current pitch offset */
    int32_t lfo_att;        /* current amplitude attenuation, 1/256 dB */
    uint32_t noise;
    uint32_t gate;          /* ticks left until key off */
};

struct snd_song {
    const struct snd_banks *banks;
    const uint8_t *seq;     /* this song's header */
    size_t seq_size;
    unsigned ppqn;
    /* tempo map */
    const uint8_t *tempo, *tempo_end;
    uint32_t tempo_next;    /* tick of the next tempo event */
    uint32_t us_per_tick;   /* 16.16 */
    /* track */
    const uint8_t *track, *pos, *end;
    const uint8_t *loop_start;
    const uint8_t *call_return;
    unsigned call_left;
    uint32_t gate_extra;
    uint32_t wait;          /* ticks until the next event */
    const uint8_t *pending; /* event waiting out its delta */
    uint32_t samples;       /* output samples rendered, for envelope timing */
    int32_t stack[64];      /* the last 64 slot outputs: two samples of 32 slots */
    unsigned stack_pos;
    uint32_t tick;
    uint64_t tick_frac;     /* 16.16 output samples into the current tick */
    bool ended;
    /* channels */
    uint8_t program[16], bank[16], volume[16], expression[16], pan[16];
    uint16_t mute;          /* channels left silent (bit per channel), for isolating parts */
    uint32_t steals;        /* notes that had to cut off a sounding voice */
    uint8_t voices_peak;    /* most voices sounding at once */
    int16_t bend[16];
    struct snd_voice voice[SND_VOICES];
};

/* seq is a sequence bank (a song table followed by its songs). */
bool snd_song_start(struct snd_song *s, const struct snd_banks *banks, const uint8_t *seq,
                    size_t size, unsigned song);

/* Renders frames of interleaved stereo at SND_RATE. Songs loop forever. */
void snd_render(struct snd_song *s, int16_t *out, unsigned frames);

#endif
