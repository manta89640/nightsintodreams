/* What the fast renderer (snd_fast.c) shares with the exact player (snd.c):
 * the driver's two timers and the SCSP's envelope and LFO, so that both play
 * the same notes at the same levels. */
#ifndef PORT_COMMON_SND_INTERNAL_H
#define PORT_COMMON_SND_INTERNAL_H

#include "snd.h"

#define SND_TIMER_SEQ   88  /* samples between sequencer steps: the driver's timer B */
/* Its main loop passes over 8 slots every timer A period of 179 samples, but
 * loses about one period in four: the sequencer interrupt clears timer A's flag
 * along with its own. On the reference the passes average 245-249 samples apart
 * over the six stage songs. */
#define SND_TIMER_PITCH 246

enum { EG_ATTACK, EG_DECAY1, EG_DECAY2, EG_RELEASE };

#define EG_SILENT 0x3C0     /* the slot stops reading its sample from here */

/* One-bit fields of an MPRO step. Those of its low word keep their places in
 * snd_dsp_step.flags; those of the high word go where MASA was. */
#define F_NXADR 0x00000001u
#define F_ADRGB 0x00000002u
#define F_IWT   0x00000004u
#define F_XSEL  0x00000008u
#define F_TWT   0x00000010u
#define F_YSEL  0x00000060u
#define F_NOFL  0x00000100u
#define F_BSEL  0x00010000u
#define F_ZERO  0x00020000u
#define F_NEGB  0x00040000u
#define F_YRL   0x00080000u
#define F_FRCL  0x00400000u
#define F_ADRL  0x00800000u
#define F_EWT   0x10000000u
#define F_MRT   0x20000000u
#define F_MWT   0x40000000u
#define F_TABLE 0x80000000u

/* The driver: its timer B interrupt (note offs, the track, the events they
 * queue) and one pass of its main loop over 8 slots' pitch. */
void snd_sequencer(struct snd_song *s);
void snd_pitch_pass(struct snd_song *s);

/* Whether tools have left the slot's sequence or music channel out of the mix. */
static inline bool snd_muted(const struct snd_song *s, const struct snd_slot *t)
{
    return (s->mute_seq >> t->seq & 1) || (t->seq == 0 && (s->mute >> t->ch & 1));
}

/* The effect DSP's answer to an impulse of `level` (as MIXS holds it) on one of
 * its inputs: each of its 16 outputs over `samples` samples. Leaves the DSP as
 * the stage's program left it at the start. */
void snd_dsp_impulse(struct snd_song *s, unsigned input, int32_t level, unsigned samples, int16_t (*out)[16]);

/* The SCSP. */
void snd_key_execute(struct snd_song *s);
unsigned snd_key_scale(const struct snd_slot *t);
void snd_envelope(struct snd_slot *t, uint32_t sample_count);    /* one sample */
int snd_lfo_pitch(const struct snd_slot *t, uint32_t lfsr);
unsigned snd_lfo_level(const struct snd_slot *t, uint32_t lfsr);
int snd_wave(const struct snd_song *s, const struct snd_slot *t, int32_t index);

#endif
