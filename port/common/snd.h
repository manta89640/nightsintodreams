/*
 * The Saturn's music without its 68000 sound driver: Sega's sound area map, tone
 * banks and sequences (docs/sound.md), played the way the driver (SDDRVS.TSK)
 * plays them, on a software model of the SCSP's 32 slots and its effect DSP.
 * Checked against the real driver running on an emulated SCSP (tools/snd_compare.py).
 */
#ifndef PORT_COMMON_SND_H
#define PORT_COMMON_SND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SND_RATE    44100   /* the SCSP's output rate */
#define SND_SLOTS   32
#define SND_BANKS   16
#define SND_PARTS   8       /* sequences a playlist can name */
#define SND_SEQS    8       /* sequence control numbers: 0 is the music, the game's effects use 1-7 */
#define SND_RAM_SND 0xA000u /* where *SND files load in sound RAM */

/* A *SND file as the game loads it: tone banks and sequence banks by id, and the
 * effect (DSP) program with the work RAM its delay lines get, all by sound RAM
 * address. Sequence banks 1-3 hold the game's sound effects. */
struct snd_banks {
    const uint8_t *snd;
    size_t snd_size;
    uint32_t bank[SND_BANKS];   /* 0: none */
    uint32_t seq[SND_BANKS], seq_size[SND_BANKS];   /* the first of each id; 0: none */
    uint32_t effect;            /* DSP program 0 (an .EXB), 0: none */
    uint32_t work;              /* its work RAM, which holds its delay memory; 0: none */
};

/* The 68000 driver (SDDRVS.TSK): its pitch tables decide how far notes can go
 * (docs/sound.md). Without it, pitch is the plain key - unity key formula. */
void snd_driver(const uint8_t *tsk, size_t size);

/* snd is a *SND file, which the game loads at sound RAM 0xA000. */
bool snd_banks_parse(struct snd_banks *b, const uint8_t *snd, size_t size);

/* A sequence bank holding one song: one part of the music, in one of its variants. */
struct snd_part {
    const uint8_t *seq;
    size_t size;
};

/* An SCSP slot: its registers as the driver sets them, its sound generator
 * state, and the driver's own notes on what it is playing. */
struct snd_slot {
    uint16_t reg[12];
    /* decoded from the registers */
    uint32_t sa;
    uint16_t lsa, lea;
    uint8_t rate[4];            /* AR, D1R, D2R, RR */
    uint8_t dl, krs, tl, mdl, mdxsl, mdysl, oct, lfof, plfows, plfos, alfows, alfos, isel, imxl;
    uint16_t fns;
    bool kyonb, pcm8, loop, noise, silent, eghold, lpslnk, egbypass, sdir, stwinh, lfore;
    int16_t direct[2], effect[2];   /* send levels, left and right, 1.14 */
    /* sound generator */
    uint8_t eg_phase;
    uint16_t eg_level;          /* attenuation, 0-0x3FF */
    bool playing, in_loop;
    bool struck, touched;       /* keyed on, a register written: a renderer that wants to know clears them */
    uint16_t addr;              /* sample position */
    uint16_t frac;              /* and its 14-bit fraction */
    uint8_t lfo_count;
    uint16_t lfo_time;
    /* the driver's slot work area */
    bool busy, held, level_tl, soft_lfo;
    uint8_t seq, ch, key, vel;  /* seq: the sequence control number that played the note */
    uint8_t level;              /* velocity and total level combined, 1-128 */
    uint8_t loud;               /* that with the volume, 0-255 */
    uint8_t sent;               /* the direct send level and pan the note began with */
    const uint8_t *layer;
    int16_t pitch_seen;         /* bend and vibrato last written to the pitch register */
    int32_t lfo_value, lfo_rate, lfo_step;      /* software vibrato, 16.16 semitones / 256 */
    int16_t lfo_delay, lfo_period, lfo_left, lfo_fade;
    /* pitch envelope (layer byte +2 bit 7): its stage, the delay before it moves, and its
     * value, rate and target, 8.8 semitones in the high half */
    bool penv;
    uint8_t penv_stage;
    uint16_t penv_delay;
    int32_t penv_value, penv_rate, penv_target;
    const uint8_t *penv_table;
};

struct snd_channel {
    const uint8_t *bank;        /* tone bank, and where it sits in sound RAM */
    uint32_t bank_addr;
    uint8_t program;
    uint8_t pan;                /* bit 7: set by controller 10; bits 0-4: DIPAN */
    bool sustain;
    int16_t bend;               /* 8.8 semitones */
    uint8_t volume, expression; /* controllers 7 and 11, plus 1 */
    uint8_t level;              /* the two combined, 1-128 */
    int8_t bias;                /* the voice's volume bias */
};

struct snd_note_off {
    bool on;
    uint8_t seq, ch, key;
    int32_t left;               /* 24.8 ticks */
};

/* A step of the effect DSP's program, taken apart. */
struct snd_dsp_step {
    uint32_t flags;
    uint8_t tra, twa, ira, iwa, cra, ewa, masa, shft;
};

/* The effect DSP: its program, registers and delay memory. */
struct snd_dsp {
    bool on;
    uint8_t steps;              /* program steps to run */
    struct snd_dsp_step step[128];
    int16_t coef[64];
    uint16_t madrs[32];
    int32_t temp[128], mems[32], mixs[16];
    int16_t efreg[16];
    uint16_t ring[0x8000];      /* delay memory, in the DSP's 16-bit floating point */
    uint32_t ring_mask, mdec;
    int32_t inputs, sft, y, read_value;
    uint16_t frc, adrs, write_value;
    uint32_t rw_addr;
    uint16_t pan_coef;          /* the first of the 16 coefficients that pan inputs 1-4 */
    bool can_pan, panned;       /* panned: they were set; a renderer that wants to know clears it */
    uint8_t read_pending;
    bool write_pending;
};

/* A sequence control number of the driver (0x5E42, 0x9100): a sequence playing,
 * with its own 16 channels. Number 0 is the music and plays a playlist of parts. */
struct snd_seq {
    bool on;
    bool ended;                 /* at the end of its track, waiting for its notes to end */
    const uint8_t *track, *end; /* the track, and the end of the sequence bank it is in */
    const uint8_t *pos;         /* next event */
    const uint8_t *call_return;
    unsigned call_left;
    const uint8_t *loop;        /* after its first loop mark (not the music's) */
    uint16_t ppqn;
    uint32_t rate;              /* 24.8 ticks per sequencer timer period */
    int32_t wait;               /* 24.8 ticks until the pending event */
    uint32_t tempo_left;        /* 24.8 ticks until the next tempo event (not the music's) */
    const uint8_t *tempo, *tempo_loop;  /* the next tempo event, and where they go on from after the last */
    struct {                    /* the event that wait counts down to */
        bool on;
        uint8_t status, ch, a, b;
        uint32_t gate;
    } pending;
    uint8_t held;               /* notes waiting for their note off */
    bool mod_off;               /* the modulation wheel was last set below 64 */
    int16_t level_offset;       /* added to every note's level, in TL steps */
    /* the volume: what each new note's velocity loses, and a fade on its way there */
    uint8_t cut;
    bool fading, fade_started;  /* fade_started: until the fade is over, even if there was nothing to do */
    uint16_t fade_cut, fade_step;   /* 8.8 */
    uint8_t fade_wait;          /* sequencer steps to the next step of the fade */
    uint8_t transpose;          /* added to every new note's key, in semitones */
    struct snd_channel chan[16];
};

struct snd_song {
    const struct snd_banks *banks;
    /* the music's playlist */
    struct snd_part part[SND_PARTS];
    unsigned parts, cur;        /* cur: the part playing */
    uint8_t playlist[64];
    unsigned list_pos, list_repeat;
    /* sequencer */
    struct snd_seq seq[SND_SEQS];
    struct snd_note_off off[32];
    struct {                    /* events of this sequencer step, for the driver to act on after it */
        uint8_t status, seq, ch, a, b;
    } queued[64];
    unsigned queue_len;
    uint16_t timer_seq, timer_pitch;    /* samples until the driver's two timers fire */
    /* driver */
    uint8_t queue[SND_SLOTS];   /* slots: sounding ones from tail to head, then the free ones, oldest first */
    uint8_t q_head, q_tail, q_free;
    uint8_t group;              /* which 8 slots get their pitch refreshed next */
    /* SCSP */
    struct snd_slot slot[SND_SLOTS];
    uint32_t sample;            /* sample counter: clocks the envelopes */
    uint32_t lfsr;
    int16_t stack[64];          /* the last two samples of every slot, for FM */
    int16_t delay[4];           /* slot outputs on their way to the stack */
    bool kyonex;                /* a key on/off execute was written */
    struct snd_dsp dsp;
    /* for tools */
    uint16_t mute;              /* music channels left out of the mix (bit per channel) */
    uint8_t mute_seq;           /* sequence control numbers left out of the mix (bit per number) */
    bool no_effect;             /* nothing is sent to the DSP */
    uint32_t steals;            /* notes that took a slot still held by another */
    uint8_t slots_peak;         /* most slots held at once */
};

/* Starts the music: parts are the sequence banks the playlist's numbers name, and
 * playlist is what the game writes to sound RAM 0x7C0 before starting sequence 0
 * (part numbers; 0x80 n: go to entry n; 0xFF: end). */
bool snd_song_start(struct snd_song *s, const struct snd_banks *banks, const struct snd_part *parts,
                    unsigned nparts, const uint8_t *playlist);

/* The game's sound effects: sequence start and stop (driver commands 1 and 2,
 * which the game's snd_seq_start and snd_seq_stop send). ctl is the sequence
 * control number, 1-7; bank and song pick the sequence (banks 1-3 of the *SND
 * file are the effects). Starting a number that is playing stops what it plays
 * first. Both act at once, as the driver's main loop does between two sequencer
 * steps: a stop lets the notes go, a start plays its first events at the next
 * step. False if there is no such number or song. */
bool snd_effect_start(struct snd_song *s, unsigned ctl, unsigned bank, unsigned song);
bool snd_effect_stop(struct snd_song *s, unsigned ctl);

/* Driver commands 0x17 and 0x0E, as snd_seq_transpose and snd_seq_pan send them:
 * the new notes of ctl sound `semitones` higher until told otherwise, whatever is
 * started on it; the pans its channels were given are forgotten. */
void snd_effect_transpose(struct snd_song *s, unsigned ctl, unsigned semitones);
void snd_effect_unpan(struct snd_song *s, unsigned ctl);

/* Command 5, snd_seq_volume: ctl (0, the music, too) plays its new notes with
 * 127 - volume less velocity. At once if rate is 0, else in `rate` steps of a tenth of
 * a second; a fade to volume 0 ends with the sequence stopped. */
void snd_volume(struct snd_song *s, unsigned ctl, unsigned volume, unsigned rate);

/* Command 0x18, snd_seq_level: a level offset for ctl's notes, in the SCSP's steps of
 * 0.375 dB; negative is quieter. */
void snd_level(struct snd_song *s, unsigned ctl, int offset);

/* Command 0x11: where the effect program puts what the slots send to its inputs 1-4:
 * 0 left, 15 the middle, 30 right, with bit 7 set; a byte without it changes nothing. */
void snd_input_pans(struct snd_song *s, const uint8_t pans[4]);

/* One of these by its driver command number, with the command's first four parameters:
 * 1 start (ctl, bank, song), 2 stop (ctl), 5 volume (ctl, volume, rate), 0x0E pan (ctl),
 * 0x11 the inputs' pans, 0x17 transpose (ctl, semitones), 0x18 level (ctl, offset). */
struct snd_driver_command {
    uint8_t op, p[4];
};
void snd_effect_command(struct snd_song *s, const struct snd_driver_command *c);

/* Renders frames of interleaved stereo at SND_RATE. */
void snd_render(struct snd_song *s, int16_t *out, unsigned frames);

/* Tools can watch the player: called when a slot keys on or off. */
extern void (*snd_trace)(const struct snd_song *s, unsigned slot, bool on);

#endif
