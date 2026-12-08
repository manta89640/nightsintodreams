#include "snd_fast.h"

#include <math.h>
#include <string.h>

#include "snd_hw.h"
#include "snd_internal.h"

/* A block is one sequencer period: the driver steps, then every slot that is
 * playing is mixed for the whole period. Envelopes and LFOs are brought to
 * the end of the block by counting their clock ticks, and the level between
 * is a straight line. The sample counter moves in SCSP samples whatever the
 * output rate, so at the end of every block the slots' registers, envelopes
 * and LFOs are the exact player's.
 *
 * Output frames are instants on the same clock, measured in 1/SND_RATE of a
 * frame, so that an SCSP sample is `rate` long. They seldom fall on a block's
 * start: each block knows how far past its start its first frame lies
 * (`ahead`), and notes and level lines begin that far in.
 *
 * Slots with FM are rendered at the SCSP's rate, because how FM sounds depends
 * on it, and brought to the output rate between their samples. That needs the
 * sample after, so everything is played one SCSP sample late. */

#define POS_BITS  15            /* fraction of an ordinary voice's read position */
#define FULL      0x7FFFFFFF    /* a level of 1 */
#define BUS_SHIFT 13            /* buses hold 16-bit samples times this */
#define ATTACK_SAMPLES 22       /* a block with a note starting is cut here, so the attack stays sharp */
#define FADED     (1 << 22)     /* what a released note adds to the mix when it is let go: 48 dB below full */

enum { BUS_LEFT, BUS_RIGHT, BUS_ECHO, BUS_TONE };

/* A machine with some memory quicker than the rest (the DS has) can have the
 * mixing loops and the buffers they work in put there. */
#ifndef SND_FAST_CODE
#define SND_FAST_CODE
#endif
#ifndef SND_FAST_WORK
#define SND_FAST_WORK
#endif

/* The block being mixed: its frames, and before them the careful slots'
 * samples, after their last of the block before. Nothing is kept here between
 * blocks, so every song can use them. */
static int32_t block_bus[SND_FAST_FRAMES][SND_FAST_BUSES] SND_FAST_WORK;
static int32_t careful_bus[1 + SND_TIMER_SEQ][SND_FAST_BUSES] SND_FAST_WORK;

static int32_t clamp16(int32_t v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : v;
}

/* ---- envelope and LFO, a block at a time ----------------------------------- */

/* How far a decay at `rate` (key scaling included) raises the attenuation over
 * the samples [sc, sc + n): its clock ticks counted, not waited for. */
static unsigned decay_rise(unsigned rate, uint32_t sc, unsigned n)
{
    uint32_t end = sc + n;
    if (rate >= 0x18) {
        /* a step on every even sample; odd rates halve every other one */
        unsigned r = rate > 0x1E ? 0x1E : rate, shift = rate > 0x18 ? (32 - r) >> 1 : 4;
        unsigned evens = ((end + 1) >> 1) - ((sc + 1) >> 1);
        if (rate > 0x18 && (r & 1)) {
            unsigned halved = ((end + 1) >> 2) - ((sc + 1) >> 2);       /* samples 2 past a multiple of 4 */
            return (evens - halved) * (16u >> shift) + halved * (16u >> (shift + 1));
        }
        return evens * (16u >> shift);
    }
    unsigned k = (0x18 - rate) >> 1;                /* one step every 2^(k+1) samples... */
    if (rate & 1) {
        /* ...on the multiples of that, except every fourth */
        uint32_t every = (1u << (k + 1)) - 1, fourth = (1u << (k + 3)) - 1;
        return (((end + every) >> (k + 1)) - ((sc + every) >> (k + 1))) -
               (((end + fourth) >> (k + 3)) - ((sc + fourth) >> (k + 3)));
    }
    uint32_t half = (1u << k) - 1;                  /* ...half way between the multiples */
    return ((end + half) >> (k + 1)) - ((sc + half) >> (k + 1));
}

/* The slot's envelope over the samples [sc, sc + n). Decays are worked out in
 * one go; attacks, which are short, and the last stretch before the decay
 * level, where the phase changes, go a sample at a time through the SCSP's own. */
/* An attack, sample by sample as snd_envelope steps it, for up to n samples from
 * sc; returns how many it took, fewer if the attack ended (the slot is then in
 * its first decay). The same arithmetic without the rest of snd_envelope. */
static unsigned attack_run(struct snd_slot *t, uint32_t sc, unsigned n)
{
    unsigned base = t->rate[EG_ATTACK], ks = snd_key_scale(t), level = t->eg_level;
    bool loop_ends = t->lpslnk;
    if (!base || base + ks >= 32) {
        /* never clocked: it ends at once or not at all in these samples */
        if (loop_ends ? t->in_loop : level == 0) {
            t->eg_phase = EG_DECAY1;
            return 1;
        }
        return n;
    }
    unsigned rate = base + ks > 31 ? 31 : base + ks, r = rate > 0x1E ? 0x1E : rate;
    unsigned k = (0x18 - rate) >> 1;
    uint32_t low_mask = rate < 0x18 ? (2u << k) - 1 : 0;
    for (unsigned i = 0; i < n; i++, sc++) {
        bool clock;
        if (rate >= 0x18)
            clock = !(sc & 1);
        else if (rate & 1)
            clock = !(sc & low_mask) && (sc >> (k + 1) & 3);
        else
            clock = (sc & low_mask) == 1u << k;
        unsigned before = level;
        if (clock) {
            unsigned shift = rate > 0x18 ? ((32 - r) >> 1) + (r & 1 & sc >> 1) : 4;
            int down = (int)level - (int)(level >> shift) - 1;
            level = down < 0 ? 0 : (unsigned)down;
        }
        if (loop_ends ? t->in_loop : before == 0) {
            t->eg_level = (uint16_t)level;
            t->eg_phase = EG_DECAY1;
            return i + 1;
        }
    }
    t->eg_level = (uint16_t)level;
    return n;
}

/* The same a sample at a time, for a slot whose level is wanted at every
 * sample: its clock, worked out once... */
struct attack_clock {
    bool never;
    uint8_t rate, r, k;
    uint32_t low_mask;
};

static struct attack_clock attack_clock(const struct snd_slot *t)
{
    unsigned base = t->rate[EG_ATTACK], ks = snd_key_scale(t), rate = base + ks > 31 ? 31 : base + ks;
    struct attack_clock a = { !base || base + ks >= 32, (uint8_t)rate, (uint8_t)(rate > 0x1E ? 0x1E : rate),
                              (uint8_t)((0x18 - rate) >> 1), 0 };
    if (rate < 0x18)
        a.low_mask = (2u << a.k) - 1;
    return a;
}

/* ...and the step of sample sc. */
static inline void attack_step(const struct attack_clock *a, struct snd_slot *t, uint32_t sc)
{
    unsigned level = t->eg_level;
    if (!a->never) {
        bool clock;
        if (a->rate >= 0x18)
            clock = !(sc & 1);
        else if (a->rate & 1)
            clock = !(sc & a->low_mask) && (sc >> (a->k + 1) & 3);
        else
            clock = (sc & a->low_mask) == 1u << a->k;
        if (clock) {
            unsigned shift = a->rate > 0x18 ? ((32 - a->r) >> 1) + (a->r & 1 & sc >> 1) : 4;
            int down = (int)level - (int)(level >> shift) - 1;
            t->eg_level = (uint16_t)(down < 0 ? 0 : down);
        }
    }
    if (t->lpslnk ? t->in_loop : level == 0)
        t->eg_phase = EG_DECAY1;
}

static void envelope_advance(struct snd_slot *t, uint32_t sc, unsigned n)
{
    while (n) {
        if (t->eg_phase == EG_ATTACK) {
            unsigned took = attack_run(t, sc, n);
            sc += took;
            n -= took;
            continue;
        }
        {
            unsigned base = t->rate[t->eg_phase], level = t->eg_level;
            if (base) {
                unsigned rate = base + snd_key_scale(t);
                level += decay_rise(rate > 31 ? 31 : rate, sc, n);
            }
            if (t->eg_phase != EG_DECAY1 || (unsigned)t->eg_level >> 5 > t->dl || level >> 5 < t->dl) {
                t->eg_level = (uint16_t)(level > 0x3FF ? 0x3FF : level);
                return;
            }
        }
        snd_envelope(t, sc++);
        n--;
    }
}

/* Samples to a step of the LFO for each LFOF, and 65536 over that, rounded up. */
static uint16_t lfo_period[32];
static uint32_t lfo_per[32];

static void lfo_tables(void)
{
    for (unsigned lfof = 0; lfof < 32; lfof++) {
        lfo_period[lfof] = (uint16_t)((((8u - (lfof & 3)) << 7) >> (lfof >> 2)) - 4);
        lfo_per[lfof] = 65535 / lfo_period[lfof] + 1;
    }
}

/* n is no more than a block. */
static void lfo_advance(struct snd_slot *t, unsigned n)
{
    unsigned left = t->lfo_time ? t->lfo_time : 0x10000;
    if (n < left) {
        t->lfo_time = (uint16_t)(left - n);
    } else {
        unsigned period = lfo_period[t->lfof], more = n - left;
        unsigned steps = more < period ? 0 : (more * lfo_per[t->lfof]) >> 16;       /* more / period */
        t->lfo_count = (uint8_t)(t->lfo_count + 1 + steps);
        t->lfo_time = (uint16_t)(period - (more - steps * period));
    }
    if (t->lfore)
        t->lfo_count = 0;
}

/* The slot's level, FULL at most: envelope, total level and tremolo add up,
 * 6 dB every 64. */
static int32_t level_now(const struct snd_song *s, const struct snd_slot *t)
{
    if (t->sdir)
        return FULL;
    unsigned att = (t->eg_phase == EG_ATTACK && t->eghold) || t->egbypass ? 0 : t->eg_level;
    att += (unsigned)t->tl << 2;
    att += snd_lfo_level(t, s->lfsr);
    if (att > 0x3FF)
        att = 0x3FF;
    return (int32_t)((((att & 63) ^ 127) << 24) >> (att >> 6));
}

/* Read position moved per SCSP sample, 14 bits of fraction. */
static uint32_t sample_step(const struct snd_song *s, const struct snd_slot *t)
{
    return (((0x400u ^ t->fns) + (unsigned)snd_lfo_pitch(t, s->lfsr)) << (t->oct ^ 8)) >> 4;
}

static uint32_t lfsr_next(uint32_t lfsr)
{
    return lfsr >> 1 | ((lfsr >> 5 ^ lfsr) & 1) << 16;
}

/* fraction is 16.16 */
static int32_t part(int32_t whole, int32_t fraction)
{
    return (int32_t)(((int64_t)whole * fraction) >> 16);
}

void snd_fast_words(const uint8_t *snd, size_t size, int16_t *words)
{
    for (size_t i = 0; i + 1 < size; i += 2)
        words[i / 2] = (int16_t)(snd[i] << 8 | snd[i + 1]);
}

/* The slot's sample for the quick loops, if it lies inside the file with
 * `reach` samples to spare at either end: bytes, or for a 16-bit sample the
 * words of f->words. */
static const void *sample_data(const struct snd_fast *f, const struct snd_slot *t, uint32_t reach)
{
    const struct snd_banks *b = f->song.banks;
    uint32_t bytes = t->pcm8 ? 1 : 2;
    uint32_t start = (t->pcm8 ? t->sa & 0xFFFFF : (t->sa >> 1 & 0x7FFFF) << 1) - SND_RAM_SND;
    if (start >= b->snd_size || start < reach * bytes || (t->lea + 1u + reach) * bytes > b->snd_size - start)
        return NULL;
    if (t->pcm8)
        return b->snd + start;
    return f->words ? f->words + start / 2 : NULL;
}

/* What a slot adds to the buses per unit of its sound, 1.14: left, right, and
 * what it sends to the effect DSP, on the bus that goes with its input. */
struct shares {
    int16_t left, right, sent;
    uint8_t bus;                /* BUS_ECHO or BUS_TONE */
};

static struct shares slot_shares(const struct snd_fast *f, const struct snd_slot *t)
{
    struct shares s = { 0, 0, 0, BUS_ECHO };
    if (snd_muted(&f->song, t) || (f->quiet >> (t - f->song.slot) & 1))
        return s;
    s.left = t->direct[0];
    s.right = t->direct[1];
    if (t->imxl && !f->song.no_effect && (f->through[t->isel][0] || f->through[t->isel][1])) {
        int32_t l = s.left + (f->through[t->isel][0] >> (7 - t->imxl));
        int32_t r = s.right + (f->through[t->isel][1] >> (7 - t->imxl));
        s.left = (int16_t)(l > 0x7FFF ? 0x7FFF : l);
        s.right = (int16_t)(r > 0x7FFF ? 0x7FFF : r);
    }
    if (t->imxl && !f->song.no_effect) {
        if (f->tone.on && t->isel == f->tone.input)
            s.bus = BUS_TONE;
        if (s.bus == BUS_TONE || (f->echo.on && t->isel == f->echo.input))
            s.sent = (int16_t)(0x4000 >> (7 - t->imxl));
    }
    return s;
}

/* ---- ordinary voices: one tight loop each ---------------------------------- */

/* Mixes up to `frames` frames of a voice into the buses and returns how many
 * it made: fewer when the sample ended. The arguments after m are constants in
 * each of the loops below: 16-bit samples or 8-bit, the bus it also sends to
 * (0: none), and whether the sample's end can come up within these frames.
 * Written for the ARM9: the multiplications are all 16 bits by 16. */
static inline __attribute__((always_inline)) unsigned
mix_loop(int32_t (*bus)[SND_FAST_BUSES], unsigned frames, struct snd_fast_voice *m, const bool wide,
         const unsigned send, const bool ends)
{
    const int8_t *bytes = m->data;
    const int16_t *words = m->data;
    uint32_t pos = m->pos;
    const uint32_t step = m->step, end = m->end, loop_len = m->loop_len;
    int32_t level = m->level;
    const int32_t ramp = m->ramp;
    const int16_t left = m->left, right = m->right, sent = m->sent;
    int32_t *out = bus[0], *const stop = bus[frames];
    while (out != stop) {
        int32_t a, b, v;
        if (wide) {
            const int16_t *at = words + (pos >> POS_BITS);
            int16_t fraction = (int16_t)(pos << (32 - POS_BITS) >> (32 - POS_BITS));
            a = at[0];
            b = at[1];
            v = a + (((int16_t)((b - a) >> 1) * fraction) >> 14);
        } else {
            const int8_t *at = bytes + (pos >> POS_BITS);
            int16_t fraction = (int16_t)(pos << (32 - POS_BITS) >> (32 - POS_BITS + 1));
            a = at[0];
            b = at[1];
            v = a * 256 + (((int16_t)(b - a) * fraction) >> 6);
        }
        v = ((level >> 16) * (int16_t)v) >> 16;         /* 15 bits */
        level += ramp;
        out[BUS_LEFT] += v * left;
        out[BUS_RIGHT] += v * right;
        if (send)
            out[send] += v * sent;
        out += SND_FAST_BUSES;
        pos += step;
        if (ends && pos >= end) {
            if (!loop_len)
                break;
            pos -= loop_len;
        }
    }
    m->pos = pos;
    m->level = level;
    return (unsigned)(out - bus[0]) / SND_FAST_BUSES;
}

#define MIX_LOOP(name, wide, send, ends)                                                           \
    static SND_FAST_CODE unsigned name(int32_t (*bus)[SND_FAST_BUSES], unsigned frames,            \
                                       struct snd_fast_voice *m)                                   \
    {                                                                                              \
        return mix_loop(bus, frames, m, wide, send, ends);                                         \
    }
MIX_LOOP(mix_8, false, 0, false)
MIX_LOOP(mix_8_ends, false, 0, true)
MIX_LOOP(mix_8_echo, false, BUS_ECHO, false)
MIX_LOOP(mix_8_echo_ends, false, BUS_ECHO, true)
MIX_LOOP(mix_8_tone, false, BUS_TONE, false)
MIX_LOOP(mix_8_tone_ends, false, BUS_TONE, true)
MIX_LOOP(mix_16, true, 0, false)
MIX_LOOP(mix_16_ends, true, 0, true)
MIX_LOOP(mix_16_echo, true, BUS_ECHO, false)
MIX_LOOP(mix_16_echo_ends, true, BUS_ECHO, true)
MIX_LOOP(mix_16_tone, true, BUS_TONE, false)
MIX_LOOP(mix_16_tone_ends, true, BUS_TONE, true)

typedef unsigned mix_fn(int32_t (*bus)[SND_FAST_BUSES], unsigned frames, struct snd_fast_voice *m);
static mix_fn *const mix_loops[2][SND_FAST_BUSES][2] = {    /* [16-bit][bus sent to][ends] */
    { { mix_8, mix_8_ends }, { mix_8, mix_8_ends }, { mix_8_echo, mix_8_echo_ends }, { mix_8_tone, mix_8_tone_ends } },
    { { mix_16, mix_16_ends }, { mix_16, mix_16_ends }, { mix_16_echo, mix_16_echo_ends },
      { mix_16_tone, mix_16_tone_ends } },
};

/* A level's line across a block's frames: the fractions (16.16) of the whole
 * rise reached at the block's first frame, and added by each frame. */
struct line {
    int32_t lead, per_frame;
};

/* Gets slot n ready for the quick loops, if they can play it: an ordinary
 * sample inside the file, read forward, whose loop is longer than one frame's
 * step. `starts`: it begins a note, `into` of a frame (16.16) before the
 * block's first frame for it; `was_plain`: the last block mixed it this way. */
static bool plain_voice(struct snd_fast *f, unsigned n, bool starts, bool was_plain, uint32_t into)
{
    const struct snd_slot *t = &f->song.slot[n];
    struct snd_fast_voice *m = &f->voice[n];
    /* a note goes on as it was until a register is written; only an LFO moves its pitch */
    bool same = was_plain && !starts && !t->touched;
    if (!same || t->plfos) {
        /* The step has 15 more bits than a position can take in; what they come to
         * over a block is put right at the next, or low notes would run slow. */
        uint64_t step = (uint64_t)sample_step(&f->song, t) * f->pitch_scale;
        m->step = (uint32_t)(step >> 23);
        m->step_rest = (uint16_t)(step >> 8 & 0x7FFF);
    }
    if (starts) {
        m->pos = (uint32_t)(((uint64_t)m->step * into) >> 16);
        m->owed = 0;
    } else if (was_plain) {
        m->pos += m->owed >> 15;
        m->owed &= 0x7FFF;
        if (m->pos >= m->end && m->loop_len)
            m->pos -= m->loop_len;
    } else {
        m->pos = (uint32_t)t->addr << POS_BITS | (uint32_t)t->frac << (POS_BITS - 14);
        m->owed = 0;
    }
    if (!same) {
        struct shares shares = slot_shares(f, t);
        const void *data = sample_data(f, t, 0);
        if (t->noise || t->silent || !t->lea || t->lsa > t->lea || !data)
            return false;
        m->data = data;
        m->end = (uint32_t)t->lea << POS_BITS;
        m->loop_len = t->loop ? (uint32_t)(t->lea - t->lsa) << POS_BITS : 0;
        m->left = shares.left;
        m->right = shares.right;
        m->sent = shares.sent;
        m->wide = !t->pcm8;
        m->send = (uint8_t)(shares.sent ? shares.bus : 0);
    }
    return m->pos < m->end && (!m->loop_len || m->step <= m->loop_len) && m->step < 1u << 26;
}

/* Mixes a slot from `wait` frames into the block (a new note waits for its
 * start) to the block's end, its level going from `from` to `to`. */
static void mix_plain(struct snd_fast *f, unsigned n, int32_t from, int32_t to, unsigned frames, unsigned wait,
                      const struct line *line)
{
    struct snd_slot *t = &f->song.slot[n];
    struct snd_fast_voice *m = &f->voice[n];
    int32_t reached = line->lead + line->per_frame * (int32_t)wait;
    m->level = from + part(to - from, reached < 0 ? 0 : reached);
    m->ramp = part(to - from, line->per_frame);
    frames -= wait;
    /* the sample's end is out of reach when even the whole block's steps stop short of it */
    bool ends = m->step >= 1u << 22 || m->end - m->pos <= m->step * frames;
    unsigned made = mix_loops[m->wide][m->send][ends](block_bus + wait, frames, m);
    m->owed += m->step_rest * made;
    if (made < frames)
        t->playing = false;
    t->addr = (uint16_t)(m->pos >> POS_BITS);
    t->frac = (uint16_t)(m->pos >> (POS_BITS - 14) & 0x3FFF);
    if (t->addr >= t->lsa)
        t->in_loop = true;
}

/* The note a slot was playing, for the frames before its next one starts: on
 * as the last block left it. */
static void mix_tail(struct snd_fast *f, unsigned n, unsigned frames)
{
    struct snd_fast_voice m = f->voice[n];
    m.ramp = 0;
    mix_loops[m.wide][m.send][1](block_bus, frames, &m);
}

/* An ordinary voice nobody hears (or that a hardware channel plays): its read
 * position moved on `made` frames, where the mixing loop would have left it. */
static void voice_skip(struct snd_fast *f, unsigned n, unsigned made)
{
    struct snd_slot *t = &f->song.slot[n];
    struct snd_fast_voice *m = &f->voice[n];
    uint32_t pos = m->pos + m->step * made;  /* the step is under 2^26, a block under 128 frames */
    m->owed += m->step_rest * made;
    if (pos >= m->end) {
        if (!m->loop_len) {
            pos = m->end;
            t->playing = false;
        } else if (pos - m->end < m->loop_len) {
            pos -= m->loop_len;
        } else {
            pos -= ((pos - m->end) / m->loop_len + 1) * m->loop_len;
        }
    }
    m->pos = pos;
    t->addr = (uint16_t)(m->pos >> POS_BITS);
    t->frac = (uint16_t)(m->pos >> (POS_BITS - 14) & 0x3FFF);
    if (t->addr >= t->lsa)
        t->in_loop = true;
}

/* ---- ordinary voices handed to hardware channels (snd_hw.h) ---------------- */

/* A hardware voice's send to the effect DSP is still the renderer's to make: a
 * channel's sound can't be had back. It is made cheaply: every SEND_EVERY-th
 * frame, the sample nearest, and a straight line between, which keeps what the
 * effect is sent below a quarter of the output rate (it echoes the voice a
 * little duller). */
#define SEND_EVERY 8
#define HW_SEND_LEAST (FADED * 2)       /* 42 dB below full */
static int32_t send_bus[SND_FAST_FRAMES / SEND_EVERY + 2][2] SND_FAST_WORK;

static SND_FAST_CODE __attribute__((noinline)) void hw_send(struct snd_fast *f, unsigned n, int32_t from, int32_t to, unsigned frames,
                                  unsigned wait, const struct line *line)
{
    const struct snd_fast_voice *m = &f->voice[n];
    const int8_t *bytes = m->data;
    const int16_t *words = m->data;
    int32_t (*out)[2] = send_bus;
    const unsigned bus = m->send == BUS_TONE;
    const uint32_t step = m->step * SEND_EVERY, end = m->end, loop_len = m->loop_len;
    const int16_t sent = m->sent;
    unsigned first = (wait + SEND_EVERY - 1) / SEND_EVERY, last = (frames + SEND_EVERY - 1) / SEND_EVERY;
    uint32_t pos = m->pos + m->step * (first * SEND_EVERY - wait);
    int32_t level = from + part(to - from, line->lead + line->per_frame * (int32_t)(first * SEND_EVERY));
    const int32_t ramp = part(to - from, line->per_frame * SEND_EVERY);
    for (unsigned j = first; j <= last; j++) {
        while (pos >= end) {
            if (!loop_len)
                return;
            pos -= loop_len;
        }
        int32_t v = m->wide ? words[pos >> POS_BITS] : bytes[pos >> POS_BITS] * 256;
        out[j][bus] += (((level >> 16) * (int16_t)v) >> 16) * sent;
        level += ramp;
        pos += step;
    }
}

/* The sends, brought to every frame and onto the effect's buses. */
static SND_FAST_CODE __attribute__((noinline)) void hw_sends_out(unsigned frames)
{
    for (unsigned i = 0; i < frames; i++) {
        unsigned j = i / SEND_EVERY, k = i % SEND_EVERY;
        for (unsigned b = 0; b < 2; b++)
            block_bus[i][BUS_ECHO + b] +=
                send_bus[j][b] + (send_bus[j + 1][b] - send_bus[j][b]) / SEND_EVERY * (int32_t)k;
    }
}

/* What a channel's volume (0-2047) and pan (0-127) come to for an ordinary voice
 * at `level`. The channels' pan halves a centred sound, so everything is put at
 * half its level, the renderer's own output too (the platform plays it at half). */
static uint16_t hw_volume(const struct snd_fast_voice *m, int32_t level)
{
    uint32_t v = (uint32_t)(level >> 16) * ((uint32_t)m->left + (uint32_t)m->right) >> 19;
    return (uint16_t)(v > SND_HW_VOLUME - 1 ? SND_HW_VOLUME - 1 : v);
}

static uint8_t hw_pan(const struct snd_fast_voice *m)
{
    uint32_t sides = (uint32_t)m->left + (uint32_t)m->right;
    uint32_t p = sides ? ((uint32_t)m->right * 128 + sides / 2) / sides : 64;
    return (uint8_t)(p > 127 ? 127 : p);
}

/* A channel's timer for the slot's pitch: sound clock periods a sample, for a
 * step of 14 bits of fraction per SCSP sample. */
#define HW_TIMER_STEP ((uint32_t)(((uint64_t)SND_HW_CLOCK << 14) / SND_RATE))

static uint16_t hw_timer(uint32_t step)
{
    uint32_t timer = step ? (HW_TIMER_STEP + step / 2) / step : 0xFFFF;
    return (uint16_t)(timer < 1 ? 1 : timer > 0xFFFF ? 0xFFFF : timer);
}

static void hw_event(struct snd_hw *hw, unsigned op, unsigned c, uint32_t frame, const struct snd_hw_sample *sample)
{
    struct snd_hw_event e = { frame, (uint8_t)op, hw->channel[c], hw->volume[c], hw->pan[c], hw->timer[c], sample };
    snd_hw_put(hw, &e);
}

static void hw_release(struct snd_hw *hw, unsigned c, uint32_t frame)
{
    hw_event(hw, SND_HW_STOP, c, frame, NULL);
    hw->slot_channel[hw->channel_slot[c]] = -1;
    hw->channel_slot[c] = -1;
    hw->playing[c] = NULL;
}

/* What a released voice adds to the mix, at most, for it to be let go when its
 * channel is wanted: 30 dB below full, as FADED is 48. */
#define HW_LET_GO (FADED * 8)

/* A channel for a note starting on slot n: a free one, else one taken from a
 * voice that has been let go (the quietest), else from the one that has sounded
 * longest, as the driver takes slots. The voice taken from goes on in the
 * renderer's own mix, or stops if it is let go and quiet. -1 if every channel
 * starts a note in this block. */
static int hw_channel(struct snd_fast *f, const int32_t *to, uint32_t fresh, uint32_t *plain)
{
    struct snd_hw *hw = f->hw;
    int best = -1;
    for (unsigned c = 0; c < hw->channels; c++)
        if (hw->channel_slot[c] < 0)
            return (int)c;
    for (unsigned c = 0; c < hw->channels; c++) {
        unsigned n = (unsigned)hw->channel_slot[c];
        if (fresh >> n & 1)
            continue;
        if (best < 0) {
            best = (int)c;
            continue;
        }
        unsigned b = (unsigned)hw->channel_slot[best];
        bool released = f->song.slot[n].eg_phase == EG_RELEASE, best_released = f->song.slot[b].eg_phase == EG_RELEASE;
        if (released != best_released ? released
                                      : released ? to[n] < to[b] : (int32_t)(hw->started[c] - hw->started[best]) < 0)
            best = (int)c;
    }
    if (best < 0)
        return -1;
    unsigned n = (unsigned)hw->channel_slot[best];
    hw->stats.taken++;
    const struct snd_fast_voice *m = &f->voice[n];
    if (f->song.slot[n].eg_phase == EG_RELEASE && (to[n] >> 15) * (m->left > m->right ? m->left : m->right) < HW_LET_GO) {
        f->song.slot[n].playing = false;
        *plain &= ~(1u << n);
        hw->stats.dropped++;
    } else {
        hw->stats.moved++;
    }
    hw_release(hw, (unsigned)best, f->frame);
    return best;
}

/* Hands the ordinary voices it can to hardware channels for this block, and
 * returns them: the notes that start get a channel, the voices that have one
 * keep it while they stay ordinary voices on the same sample. Their read
 * positions go on as the mixing loops would move them. */
static SND_FAST_CODE __attribute__((noinline)) uint32_t hw_block(struct snd_fast *f, uint32_t *plain, uint32_t fresh, const int32_t *to, unsigned frames,
                         unsigned wait, const struct line *line)
{
    struct snd_hw *hw = f->hw;
    struct snd_song *s = &f->song;
    uint32_t mine = 0, sent_by = 0;
    bool sends = false;
    for (unsigned c = 0; c < hw->channels; c++) {
        int n = hw->channel_slot[c];
        if (n >= 0 && (!(*plain >> n & 1) ||
                       (!(fresh >> n & 1) && s->slot[n].touched && snd_hw_find(hw, &s->slot[n]) != hw->playing[c])))
            hw_release(hw, c, f->frame);
    }
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        if (!(*plain >> n & 1) || !(fresh >> n & 1))
            continue;
        const struct snd_hw_sample *sample = snd_hw_find(hw, &s->slot[n]);
        int c = hw->slot_channel[n];
        if (!sample) {
            if (c >= 0)
                hw_release(hw, (unsigned)c, f->frame);
            hw->stats.mixed++;
            continue;
        }
        if (c < 0 && (c = hw_channel(f, to, fresh, plain)) < 0) {
            hw->stats.mixed++;
            continue;
        }
        hw->slot_channel[n] = (int8_t)c;
        hw->channel_slot[c] = (int8_t)n;
        hw->playing[c] = sample;
        hw->started[c] = hw->blocks;
        hw->stats.starts++;
        hw->volume[c] = hw_volume(&f->voice[n], f->level[n] / 2 + to[n] / 2);
        hw->pan[c] = hw_pan(&f->voice[n]);
        hw->sides[c] = (uint32_t)f->voice[n].left << 16 | (uint16_t)f->voice[n].right;
        hw->step[c] = sample_step(s, &s->slot[n]);
        hw->timer[c] = hw_timer(hw->step[c]);
        hw_event(hw, SND_HW_START, (unsigned)c, f->frame + wait, sample);
    }
    for (unsigned c = 0; c < hw->channels; c++) {
        int n = hw->channel_slot[c];
        if (n < 0)
            continue;
        struct snd_slot *t = &s->slot[n];
        struct snd_fast_voice *m = &f->voice[n];
        mine |= 1u << n;
        if (!(fresh >> n & 1)) {
            uint16_t volume = hw_volume(m, f->level[n] / 2 + to[n] / 2);
            uint32_t sides = (uint32_t)m->left << 16 | (uint16_t)m->right, step = sample_step(s, t);
            if (sides != hw->sides[c]) {
                hw->sides[c] = sides;
                hw->pan[c] = hw_pan(m);
                hw->volume[c] = (uint16_t)~volume;      /* sent again, with the pan */
            }
            if (volume != hw->volume[c]) {
                hw->volume[c] = volume;
                hw_event(hw, SND_HW_LEVEL, c, f->frame, NULL);
            }
            if (step != hw->step[c]) {
                hw->step[c] = step;
                uint16_t timer = hw_timer(step);
                if (timer != hw->timer[c]) {
                    hw->timer[c] = timer;
                    hw_event(hw, SND_HW_RATE, c, f->frame, NULL);
                }
            }
        }
        /* a send too quiet to hear in the effect isn't made: it costs as much as a loud one */
        if (hw->sends && m->send && !s->no_effect && (to[n] >> 15) * m->sent >= HW_SEND_LEAST) {
            if (!sends)
                memset(send_bus, 0, sizeof send_bus);
            sends = true;
            sent_by |= 1u << n;
            hw_send(f, (unsigned)n, f->level[n], to[n], frames, fresh >> n & 1 ? wait : 0, line);
        }
        voice_skip(f, (unsigned)n, frames - (fresh >> n & 1 ? wait : 0));
    }
    if (sends)
        hw_sends_out(frames);
    hw->stats.blocks++;
    hw->stats.own += (unsigned)__builtin_popcount(*plain & ~mine);
    hw->stats.sent += (unsigned)__builtin_popcount(mine & sent_by);
    return mine;
}

/* ---- FM, and anything else out of the ordinary: at the SCSP's rate ---------- */

#define FM_REACH 1025           /* how far FM can move a read, in samples */

struct careful {
    uint8_t n;
    uint8_t fm_shift;           /* FM: 16 - MDL; 0: none */
    bool heard;                 /* directly or through the effect; an FM modulator often isn't */
    uint32_t sources;           /* the other slots it listens to, bit per slot */
    const void *wave;           /* FM: the sample, for the quick FM loops */
    const void *data;           /* no FM: the sample, for the quick loops */
    uint32_t pos, step;         /* 14 bits of fraction */
    uint32_t end, loop_len;
    int32_t level, ramp;        /* its level and what each sample adds */
    struct shares shares;
    const int16_t *in[2];       /* FM: in[i][k] is the slot output MDXSL or MDYSL picks at sample k */
    int16_t *out;               /* its own outputs */
};

static const int16_t silence[SND_FAST_PAST + SND_TIMER_SEQ];

/* Samples k of an FM slot for from <= k < to. Two slot outputs move the read,
 * in 64ths of a sample, wrapping past 1024 samples; like the SCSP, it weighs
 * the two samples it reads by 64ths. Constant in each loop below: 16-bit
 * samples or 8-bit, whether the two outputs are different ones, whether the
 * slot is heard or only listened to by other slots, and half rate. */
static inline __attribute__((always_inline)) void
fm_loop(int32_t (*bus)[SND_FAST_BUSES], struct careful *c, unsigned from, unsigned to, const bool wide,
        const bool two, const bool heard, const bool half)
{
    const int16_t *words = c->wave, *in0 = c->in[0] + from, *in1 = c->in[1] + from;
    const int8_t *bytes = c->wave;
    int16_t *out = c->out + from, *const stop = c->out + to;
    uint32_t pos = c->pos;
    const uint32_t step = c->step, end = c->end, loop_len = c->loop_len;
    const unsigned fm_shift = c->fm_shift, send = c->shares.bus;
    const int16_t left = c->shares.left, right = c->shares.right, sent = c->shares.sent;
    const int32_t ramp = c->ramp;
    int32_t level = c->level, *mixed = bus[from];
    do {
        /* at half rate, two samples alike, the second where the first was worked out */
        const bool pair = half && stop - out >= 2;
        int32_t moved = two ? in0[0] + in1[0] : in0[0] * 2;
        uint32_t read = ((uint32_t)((moved * 64) >> fm_shift) & ~1u) + (pos >> 8 & 63);
        int32_t at = (int32_t)(pos >> 14) + ((int32_t)(read << 15) >> 21), v;
        if (wide) {
            v = words[at];
            v += ((words[at + 1] - v) * (int32_t)(read & 63)) >> 6;
        } else {
            v = bytes[at] * 256 + (((bytes[at + 1] - bytes[at]) * (int32_t)(read & 63)) << 2);
        }
        v = (level >> 16) * (int16_t)v;
        out[0] = (int16_t)(v >> 15);
        if (pair)
            out[1] = out[0];
        if (heard) {
            v >>= 16;
            mixed[BUS_LEFT] += v * left;
            mixed[BUS_RIGHT] += v * right;
            mixed[send] += v * sent;
            if (pair) {
                mixed[SND_FAST_BUSES + BUS_LEFT] += v * left;
                mixed[SND_FAST_BUSES + BUS_RIGHT] += v * right;
                mixed[SND_FAST_BUSES + send] += v * sent;
            }
            mixed += pair ? 2 * SND_FAST_BUSES : SND_FAST_BUSES;
        }
        if (pair) {
            in0 += 2, in1 += 2, out += 2;
            level += ramp * 2;
            pos += step * 2;
            if (pos >= end)
                pos -= loop_len;
            if (pos >= end)
                pos -= loop_len;
        } else {
            in0++, in1++, out++;
            level += ramp;
            pos += step;
            if (pos >= end)
                pos -= loop_len;
        }
    } while (out != stop);
    c->pos = pos;
    c->level = level;
}

/* The DS plays FM at half rate (fm_half): those loops are the ones in its fast memory. */
#define FM_LOOP(name, wide, two, heard, half, where)                                                 \
    static where void name(int32_t (*bus)[SND_FAST_BUSES], struct careful *c, unsigned from,         \
                           unsigned to)                                                              \
    {                                                                                                \
        fm_loop(bus, c, from, to, wide, two, heard, half);                                           \
    }
FM_LOOP(fm_one, true, false, true, false, )
FM_LOOP(fm_one_unheard, true, false, false, false, )
FM_LOOP(fm_two, true, true, true, false, )
FM_LOOP(fm_two_unheard, true, true, false, false, )
FM_LOOP(fm_one_half, true, false, true, true, SND_FAST_CODE)
FM_LOOP(fm_one_unheard_half, true, false, false, true, SND_FAST_CODE)
FM_LOOP(fm_two_half, true, true, true, true, SND_FAST_CODE)
FM_LOOP(fm_two_unheard_half, true, true, false, true, SND_FAST_CODE)
FM_LOOP(fm8_one, false, false, true, false, )
FM_LOOP(fm8_one_unheard, false, false, false, false, )
FM_LOOP(fm8_two, false, true, true, false, )
FM_LOOP(fm8_two_unheard, false, true, false, false, )
FM_LOOP(fm8_one_half, false, false, true, true, SND_FAST_CODE)
FM_LOOP(fm8_one_unheard_half, false, false, false, true, SND_FAST_CODE)
FM_LOOP(fm8_two_half, false, true, true, true, SND_FAST_CODE)
FM_LOOP(fm8_two_unheard_half, false, true, false, true, SND_FAST_CODE)

typedef void fm_fn(int32_t (*bus)[SND_FAST_BUSES], struct careful *c, unsigned from, unsigned to);
static fm_fn *const fm_loops[2][2][2][2] = {    /* [16-bit][half rate][two inputs][unheard] */
    { { { fm8_one, fm8_one_unheard }, { fm8_two, fm8_two_unheard } },
      { { fm8_one_half, fm8_one_unheard_half }, { fm8_two_half, fm8_two_unheard_half } } },
    { { { fm_one, fm_one_unheard }, { fm_two, fm_two_unheard } },
      { { fm_one_half, fm_one_unheard_half }, { fm_two_half, fm_two_unheard_half } } },
};

/* Samples k of a careful slot without FM for from <= k < to; returns where it
 * stopped, short of `to` if the sample ended. Constant in each loop below:
 * 16-bit samples or 8-bit, heard or only listened to. */
static inline __attribute__((always_inline)) unsigned
careful_loop(int32_t (*bus)[SND_FAST_BUSES], struct careful *c, unsigned from, unsigned to, const bool wide,
             const bool heard)
{
    const int8_t *bytes = c->data;
    const int16_t *words = c->data;
    int16_t *out = c->out;
    uint32_t pos = c->pos;
    const uint32_t step = c->step, end = c->end, loop_len = c->loop_len;
    const unsigned send = c->shares.bus;
    const int16_t left = c->shares.left, right = c->shares.right, sent = c->shares.sent;
    const int32_t ramp = c->ramp;
    int32_t level = c->level;
    unsigned k = from;
    while (k < to) {
        uint32_t at = pos >> 14;
        int16_t fraction = (int16_t)(pos & 0x3FFF);
        int32_t a, b, v;
        if (wide) {
            a = words[at];
            b = words[at + 1];
            v = a + (((int16_t)((b - a) >> 1) * fraction) >> 13);
        } else {
            a = bytes[at];
            b = bytes[at + 1];
            v = a * 256 + (((int16_t)(b - a) * fraction) >> 6);
        }
        v = (level >> 16) * (int16_t)v;
        level += ramp;
        out[k] = (int16_t)(v >> 15);
        if (heard) {
            v >>= 16;
            bus[k][BUS_LEFT] += v * left;
            bus[k][BUS_RIGHT] += v * right;
            bus[k][send] += v * sent;
        }
        k++;
        pos += step;
        if (pos >= end) {
            if (!loop_len)
                break;
            pos -= loop_len;
        }
    }
    c->pos = pos;
    c->level = level;
    return k;
}

#define CAREFUL_LOOP(name, wide, heard)                                                                  \
    static SND_FAST_CODE unsigned name(int32_t (*bus)[SND_FAST_BUSES], struct careful *c, unsigned from, \
                                       unsigned to)                                                      \
    {                                                                                                    \
        return careful_loop(bus, c, from, to, wide, heard);                                              \
    }
CAREFUL_LOOP(careful_8, false, true)
CAREFUL_LOOP(careful_8_unheard, false, false)
CAREFUL_LOOP(careful_16, true, true)
CAREFUL_LOOP(careful_16_unheard, true, false)

typedef unsigned careful_fn(int32_t (*bus)[SND_FAST_BUSES], struct careful *c, unsigned from, unsigned to);
static careful_fn *const careful_loops[2][2] = {    /* [16-bit][unheard] */
    { careful_8, careful_8_unheard },
    { careful_16, careful_16_unheard },
};

/* The same by the SCSP's own rules, for what the quick loops leave out: noise,
 * loops that aren't in order, reads that leave the file. */
static void careful_slowly(struct snd_fast *f, struct careful *c, unsigned from, unsigned to)
{
    struct snd_song *s = &f->song;
    struct snd_slot *t = &s->slot[c->n];
    for (unsigned k = from; k < to; k++) {
        int32_t v = 0;
        if (t->playing) {
            uint32_t addr = c->pos >> 14;
            if (!t->in_loop) {
                if (addr + 1 > t->lsa)
                    t->in_loop = true;
            } else if (addr + 1 > t->lea) {
                if (!t->loop)
                    t->playing = false;
                c->pos = ((addr + t->lsa - t->lea) & 0xFFFF) << 14 | (c->pos & 0x3FFF);
            }
        }
        if (t->playing) {
            int32_t at = (int32_t)(c->pos >> 14);
            uint32_t fraction = c->pos & 0x3FFF;
            if (c->fm_shift) {
                uint32_t read = ((uint32_t)(((c->in[0][k] + c->in[1][k]) * 64) >> c->fm_shift) & ~1u) + (fraction >> 8);
                at += (int32_t)(read << 15) >> 21;
                fraction = (read & 63) << 8;
            }
            int32_t a = snd_wave(s, t, at), b = snd_wave(s, t, at + 1);
            if (!t->noise && !t->silent)
                v = a + ((((b - a) >> 1) * (int32_t)fraction) >> 13);
            c->pos = (c->pos + c->step) & 0x3FFFFFFF;
        }
        if (t->noise) {
            s->lfsr = lfsr_next(s->lfsr);
            v = (int16_t)(s->lfsr << 8);
        }
        v = (c->level >> 16) * v;
        c->level += c->ramp;
        c->out[k] = (int16_t)(v >> 15);
        v >>= 16;
        careful_bus[1 + k][BUS_LEFT] += v * c->shares.left;
        careful_bus[1 + k][BUS_RIGHT] += v * c->shares.right;
        careful_bus[1 + k][c->shares.bus] += v * c->shares.sent;
    }
}

static void careful_run(struct snd_fast *f, struct careful *c, unsigned from, unsigned to)
{
    struct snd_slot *t = &f->song.slot[c->n];
    if (c->wave) {
        fm_loops[!t->pcm8][f->fm_half][c->in[0] != c->in[1]][!c->heard](careful_bus + 1, c, from, to);
    } else if (c->data) {
        unsigned made = careful_loops[!t->pcm8][!c->heard](careful_bus + 1, c, from, to);
        if (made < to) {
            t->playing = false;
            c->data = NULL;                     /* the rest is silence */
            memset(c->out + made, 0, (to - made) * sizeof c->out[0]);
        }
    } else {
        careful_slowly(f, c, from, to);
    }
}

/* What a block's envelopes were before it, for the slots that were in their attack. */
struct attacks {
    uint32_t slots;
    unsigned skip;              /* samples whose envelope step had been taken */
    uint16_t level[SND_SLOTS];
};

/* A careful slot in its attack, for a whole block: its level follows the
 * envelope sample by sample, because the level of an FM modulator is the
 * timbre. It is rendered a run at a time, each as long as the envelope stays
 * on one step: a slow attack's steps are many samples apart. */
static void careful_attack(struct snd_fast *f, struct careful *c, unsigned samples, const struct attacks *attacks)
{
    struct snd_song *s = &f->song;
    struct snd_slot envelope = s->slot[c->n];
    envelope.eg_phase = EG_ATTACK;
    envelope.eg_level = attacks->level[c->n];
    const struct attack_clock clock = attack_clock(&envelope);
    c->ramp = 0;
    unsigned from = 0;
    uint16_t eg_level = 0xFFFF;
    uint8_t eg_phase = 0xFF;
    int32_t level = 0;
    for (unsigned k = 0; k < samples; k++) {
        if (k >= attacks->skip) {
            if (envelope.eg_phase == EG_ATTACK)
                attack_step(&clock, &envelope, s->sample + k);
            else
                snd_envelope(&envelope, s->sample + k);
        }
        if (envelope.eg_level == eg_level && envelope.eg_phase == eg_phase)
            continue;
        eg_level = envelope.eg_level;
        eg_phase = envelope.eg_phase;
        int32_t now = level_now(s, &envelope);
        if (now == level && k)
            continue;
        if (k > from) {
            c->level = level;
            careful_run(f, c, from, k);
        }
        from = k;
        level = now;
    }
    c->level = level;
    careful_run(f, c, from, samples);
}

/* An FM input: MDXSL or MDYSL picks one of the last two samples of some slot
 * out of the SCSP's stack, which is written four slots late. That comes to
 * the slot's output 0 to 3 samples ago. */
static void fm_input(struct snd_fast *f, struct careful *c, unsigned which, unsigned select, uint32_t careful)
{
    unsigned n = c->n, at = n + select, m = at & 31, ago;
    if (at >> 5 & 1)
        ago = m < 28 || m - 28 < n ? 1 : 3;
    else
        ago = m + 4 < n ? 0 : 2;
    c->in[which] = (careful >> m & 1 ? f->past[m] : silence) + SND_FAST_PAST - ago;
    if (m != n && (careful >> m & 1))
        c->sources |= 1u << m;
}

/* A careful slot that nobody hears, directly or through a slot that is heard:
 * its read position moved on as the quick loops would have moved it, and its
 * outputs silence. */
static void careful_skip(struct snd_fast *f, struct careful *c, unsigned samples)
{
    uint64_t pos = c->pos + (uint64_t)c->step * samples;
    if (pos >= c->end) {
        if (!c->loop_len) {
            f->song.slot[c->n].playing = false;
            pos = c->end;
        } else {
            pos = c->end - c->loop_len + (pos - c->end) % c->loop_len;
        }
    }
    c->pos = (uint32_t)pos;
    memset(c->out, 0, samples * sizeof c->out[0]);
}

/* Renders the careful slots' next `samples` samples into their own buses. */
static void mix_careful(struct snd_fast *f, uint32_t slots, const int32_t *from, const int32_t *to,
                        unsigned samples, const struct attacks *attacks)
{
    int32_t per_sample = 0x10000 / (int32_t)samples;
    struct snd_song *s = &f->song;
    struct careful list[SND_SLOTS];
    unsigned count = 0;
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        if (!(slots >> n & 1))
            continue;
        struct careful *c = &list[count++];
        struct snd_slot *t = &s->slot[n];
        c->n = (uint8_t)n;
        c->pos = (uint32_t)t->addr << 14 | t->frac;
        c->step = sample_step(s, t);
        c->end = (uint32_t)t->lea << 14;
        c->loop_len = t->loop ? (uint32_t)(t->lea - t->lsa) << 14 : 0;
        c->level = from[n];
        c->ramp = part(to[n] - from[n], per_sample);
        c->shares = slot_shares(f, t);
        c->heard = c->shares.left || c->shares.right || c->shares.sent;
        c->out = f->past[n] + SND_FAST_PAST;
        c->fm_shift = (uint8_t)(t->mdl > 4 ? 16 - t->mdl : 0);
        c->sources = 0;
        c->in[0] = c->in[1] = silence;
        c->wave = NULL;
        c->data = NULL;
        bool ordinary = !t->noise && !t->silent && t->lea && t->lsa <= t->lea && c->pos < c->end &&
                        (!t->loop || c->step <= c->loop_len);
        if (c->fm_shift) {
            fm_input(f, c, 0, t->mdxsl, slots);
            fm_input(f, c, 1, t->mdysl, slots);
            if (ordinary && t->loop)
                c->wave = sample_data(f, t, FM_REACH);
        } else if (ordinary) {
            c->data = sample_data(f, t, 0);
        }
    }

    /* What is left out of the mix (quiet notes, a tool's mute) and isn't listened
     * to by what is heard isn't worked out, if the quick loops would play it. */
    uint32_t needed = 0, before = ~0u;
    for (struct careful *c = list; c < list + count; c++)
        if (c->heard)
            needed |= 1u << c->n;
    while (needed != before) {
        before = needed;
        for (struct careful *c = list; c < list + count; c++)
            if (needed >> c->n & 1)
                needed |= c->sources;
    }
    uint32_t left = slots;
    for (struct careful *c = list; c < list + count; c++)
        if (!(needed >> c->n & 1) && (c->wave || c->data)) {
            careful_skip(f, c, samples);
            left &= ~(1u << c->n);
        }

    /* A slot can go through the whole block at once when the slots it listens
     * to have. If some listen to each other in a ring, they take turns. */
    while (left) {
        uint32_t before = left;
        for (struct careful *c = list; c < list + count; c++)
            if ((left >> c->n & 1) && !(c->sources & left)) {
                if (attacks->slots >> c->n & 1)
                    careful_attack(f, c, samples, attacks);
                else
                    careful_run(f, c, 0, samples);
                left &= ~(1u << c->n);
            }
        if (left == before) {
            for (unsigned k = 0; k < samples; k++)
                for (struct careful *c = list; c < list + count; c++)
                    if (left >> c->n & 1)
                        careful_run(f, c, k, k + 1);
            left = 0;
        }
    }

    for (struct careful *c = list; c < list + count; c++) {
        struct snd_slot *t = &s->slot[c->n];
        t->addr = (uint16_t)(c->pos >> 14);
        t->frac = (uint16_t)(c->pos & 0x3FFF);
        if (t->addr >= t->lsa)
            t->in_loop = true;
    }
}

/* Adds the careful slots' buses to the block's, a sample late: each frame lies
 * between the sample before its instant and the one at it. */
static SND_FAST_CODE void add_careful(struct snd_fast *f, unsigned frames)
{
    const uint32_t rate = f->rate, per_rate = f->per_rate;
    uint32_t into = f->ahead;                       /* how far into its sample the frame lies */
    const int32_t *a = careful_bus[0];
    int32_t *out = block_bus[0], *const stop = block_bus[frames];
    for (; out != stop; out += SND_FAST_BUSES, into += SND_RATE) {
        while (into >= rate) {
            into -= rate;
            a += SND_FAST_BUSES;
        }
        int32_t weight = (int32_t)((into * per_rate) >> 16);    /* 0-4095 */
        for (unsigned c = 0; c < SND_FAST_BUSES; c++)
            out[c] += a[c] + ((a[c + SND_FAST_BUSES] - a[c]) >> 12) * weight;
    }
}

/* ---- the effect ------------------------------------------------------------- */

/* Both take their input a frame late: the DSP works on the sample before. */
static SND_FAST_CODE void run_echo(struct snd_fast *f, unsigned frames)
{
    struct snd_fast_echo *e = &f->echo;
    const struct snd_slot *back = f->song.slot;
    /* each tap returns through its slot's effect level and pan: what a tap and the input add to each side */
    const int32_t l0 = back[e->out[0]].effect[0] >> (14 - BUS_SHIFT), r0 = back[e->out[0]].effect[1] >> (14 - BUS_SHIFT);
    const int32_t l1 = back[e->out[1]].effect[0] >> (14 - BUS_SHIFT), r1 = back[e->out[1]].effect[1] >> (14 - BUS_SHIFT);
    const int32_t wet_l0 = e->wet * l0 >> 12, wet_l1 = e->wet * l1 >> 12, dry_l = e->dry * (l0 + l1) >> 12;
    const int32_t wet_r0 = e->wet * r0 >> 12, wet_r1 = e->wet * r1 >> 12, dry_r = e->dry * (r0 + r1) >> 12;
    const int32_t damp_a = e->damp_a, damp_b = e->damp_b, feedback = e->feedback, gain = e->gain;
    const uint32_t mask = SND_FAST_DELAY - 1, tap0 = e->tap[0], tap1 = e->tap[1];
    int16_t *const delay = f->delay;
    uint32_t at = e->at;
    int32_t low0 = e->low[0], low1 = e->low[1], next = e->held;
    /* the word after each tap is the tap of the frame before */
    int32_t a1 = delay[(at + tap0 + 1) & mask], b1 = delay[(at + tap1 + 1) & mask];
    for (int32_t *out = block_bus[0], *const stop = block_bus[frames]; out != stop; out += SND_FAST_BUSES) {
        int32_t in = next;
        next = clamp16(out[BUS_ECHO] >> BUS_SHIFT);
        int32_t a0 = delay[(at + tap0) & mask], b0 = delay[(at + tap1) & mask];
        low0 = (damp_a * low0 + damp_b * (a0 + a1)) >> 12;
        low1 = (damp_a * low1 + damp_b * (b0 + b1)) >> 12;
        a1 = a0;
        b1 = b0;
        delay[at] = (int16_t)clamp16((gain * in + feedback * (low0 + low1)) >> 12);
        at = (at - 1) & mask;
        out[BUS_LEFT] += a0 * wet_l0 + b0 * wet_l1 + in * dry_l;
        out[BUS_RIGHT] += a0 * wet_r0 + b0 * wet_r1 + in * dry_r;
    }
    e->at = at;
    e->low[0] = low0;
    e->low[1] = low1;
    e->held = next;
}

/* The echo at half the output rate (effect_half): its input the mean of two
 * frames, its output held for two. */
static SND_FAST_CODE void run_echo_half(struct snd_fast *f, unsigned frames)
{
    struct snd_fast_echo *e = &f->echo;
    const struct snd_slot *back = f->song.slot;
    const int32_t l0 = back[e->out[0]].effect[0] >> (14 - BUS_SHIFT), r0 = back[e->out[0]].effect[1] >> (14 - BUS_SHIFT);
    const int32_t l1 = back[e->out[1]].effect[0] >> (14 - BUS_SHIFT), r1 = back[e->out[1]].effect[1] >> (14 - BUS_SHIFT);
    const int32_t wet_l0 = e->wet * l0 >> 12, wet_l1 = e->wet * l1 >> 12, dry_l = e->dry * (l0 + l1) >> 12;
    const int32_t wet_r0 = e->wet * r0 >> 12, wet_r1 = e->wet * r1 >> 12, dry_r = e->dry * (r0 + r1) >> 12;
    const int32_t damp_a = e->damp_a, damp_b = e->damp_b, feedback = e->feedback, gain = e->gain;
    const uint32_t mask = SND_FAST_DELAY - 1, tap0 = e->tap[0], tap1 = e->tap[1];
    int16_t *const delay = f->delay;
    uint32_t at = e->at;
    int32_t low0 = e->low[0], low1 = e->low[1], next = e->held, left = e->out_held[0], right = e->out_held[1];
    int32_t a1 = delay[(at + tap0 + 1) & mask], b1 = delay[(at + tap1 + 1) & mask];
    bool odd = e->odd;
    for (int32_t *out = block_bus[0], *const stop = block_bus[frames]; out != stop; out += SND_FAST_BUSES) {
        int32_t input = clamp16(out[BUS_ECHO] >> BUS_SHIFT);
        if (!odd) {
            e->first = input;
        } else {
            int32_t in = next;
            next = (e->first + input) >> 1;
            int32_t a0 = delay[(at + tap0) & mask], b0 = delay[(at + tap1) & mask];
            low0 = (damp_a * low0 + damp_b * (a0 + a1)) >> 12;
            low1 = (damp_a * low1 + damp_b * (b0 + b1)) >> 12;
            a1 = a0;
            b1 = b0;
            delay[at] = (int16_t)clamp16((gain * in + feedback * (low0 + low1)) >> 12);
            at = (at - 1) & mask;
            left = a0 * wet_l0 + b0 * wet_l1 + in * dry_l;
            right = a0 * wet_r0 + b0 * wet_r1 + in * dry_r;
        }
        odd = !odd;
        out[BUS_LEFT] += left;
        out[BUS_RIGHT] += right;
    }
    e->at = at;
    e->low[0] = low0;
    e->low[1] = low1;
    e->held = next;
    e->out_held[0] = left;
    e->out_held[1] = right;
    e->odd = odd;
}

/* The tone filter at half the output rate, as the echo. */
static SND_FAST_CODE void run_tone_half(struct snd_fast *f, unsigned frames)
{
    struct snd_fast_tone *q = &f->tone;
    const struct snd_slot *back = &f->song.slot[q->out];
    const int32_t l = back->effect[0] >> (14 - BUS_SHIFT), r = back->effect[1] >> (14 - BUS_SHIFT);
    const int32_t b0 = q->b[0], b1 = q->b[1], b2 = q->b[2], a1 = q->a[0], a2 = q->a[1];
    int32_t x1 = q->x[0], x2 = q->x[1], y1 = q->y[0], y2 = q->y[1], next = q->held, y = q->out_held;
    bool odd = q->odd;
    for (int32_t *out = block_bus[0], *const stop = block_bus[frames]; out != stop; out += SND_FAST_BUSES) {
        int32_t input = out[BUS_TONE] >> (BUS_SHIFT - 4);
        if (!odd) {
            q->first = input;
        } else {
            int32_t x = next;
            next = (q->first + input) >> 1;
            y = (int32_t)(((int64_t)b0 * x + (int64_t)b1 * x1 + (int64_t)b2 * x2 + (int64_t)a1 * y1 +
                           (int64_t)a2 * y2) >> 14);
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
        }
        odd = !odd;
        out[BUS_LEFT] += (y >> 4) * l;
        out[BUS_RIGHT] += (y >> 4) * r;
    }
    q->x[0] = x1;
    q->x[1] = x2;
    q->y[0] = y1;
    q->y[1] = y2;
    q->held = next;
    q->out_held = y;
    q->odd = odd;
}

static SND_FAST_CODE void run_tone(struct snd_fast *f, unsigned frames)
{
    struct snd_fast_tone *q = &f->tone;
    const struct snd_slot *back = &f->song.slot[q->out];
    const int32_t l = back->effect[0] >> (14 - BUS_SHIFT), r = back->effect[1] >> (14 - BUS_SHIFT);
    const int32_t b0 = q->b[0], b1 = q->b[1], b2 = q->b[2], a1 = q->a[0], a2 = q->a[1];
    int32_t x1 = q->x[0], x2 = q->x[1], y1 = q->y[0], y2 = q->y[1], next = q->held;
    for (int32_t *out = block_bus[0], *const stop = block_bus[frames]; out != stop; out += SND_FAST_BUSES) {
        int32_t x = next;
        next = out[BUS_TONE] >> (BUS_SHIFT - 4);            /* four more bits than the samples have */
        int32_t y = (int32_t)(((int64_t)b0 * x + (int64_t)b1 * x1 + (int64_t)b2 * x2 + (int64_t)a1 * y1 +
                               (int64_t)a2 * y2) >> 14);
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        out[BUS_LEFT] += (y >> 4) * l;
        out[BUS_RIGHT] += (y >> 4) * r;
    }
    q->x[0] = x1;
    q->x[1] = x2;
    q->y[0] = y1;
    q->y[1] = y2;
    q->held = next;
}

/* ---- recognising the effect program ----------------------------------------- */

/* The rate the effect runs at: the output rate, or half of it (effect_half). */
static unsigned effect_rate(const struct snd_fast *f)
{
    return f->effect_half ? f->rate / 2 : f->rate;
}

static bool is_product(const struct snd_dsp_step *p)
{
    return (p->flags & F_YSEL) >> 5 == 1;           /* times a coefficient */
}

/* The DSP input a work register holds before step `before`: the programs copy
 * their inputs into registers first. -1 if it isn't one. */
static int register_input(const struct snd_dsp *d, unsigned reg, unsigned before, int *gain)
{
    for (unsigned j = 1; j < before; j++) {
        const struct snd_dsp_step *copy = &d->step[j - 1], *store = &d->step[j];
        if ((store->flags & F_TWT) && store->twa == reg && (copy->flags & F_XSEL) && (copy->flags & F_ZERO) &&
            is_product(copy) && copy->ira >= 0x20 && copy->ira < 0x30) {
            *gain = *gain * d->coef[copy->cra] >> 12;
            return copy->ira & 15;
        }
    }
    return -1;
}

/* The DSP output a work register is copied to after step `after`, or -1. */
static int register_output(const struct snd_dsp *d, unsigned reg, unsigned after, int *gain)
{
    for (unsigned j = after; j + 1 < d->steps; j++) {
        const struct snd_dsp_step *copy = &d->step[j], *store = &d->step[j + 1];
        if (!(copy->flags & F_XSEL) && (copy->flags & F_ZERO) && is_product(copy) && copy->tra == reg &&
            (store->flags & F_EWT)) {
            *gain = *gain * d->coef[copy->cra] >> 12;
            return store->ewa;
        }
    }
    return -1;
}

/* A pole of a filter made for the SCSP's rate, moved so that the filter turns
 * at the same frequency at the output rate (as the bilinear transform has it). */
static void move_pole(double scale, double *re, double *im)
{
    double dr = *re + 1, norm = dr * dr + *im * *im;
    if (norm < 1e-12)
        return;
    double sr = ((*re - 1) * dr + *im * *im) / norm, si = (*im * dr - (*re - 1) * *im) / norm;  /* (z - 1) / (z + 1) */
    double size = sqrt(sr * sr + si * si);
    if (size < 1e-9)
        return;
    double angle = atan(size) * scale;
    double grow = tan(angle > 1.5 ? 1.5 : angle) / size;
    sr *= grow;
    si *= grow;
    dr = 1 - sr;
    norm = dr * dr + si * si;
    *re = ((1 + sr) * dr - si * si) / norm;                                                     /* (1 + s) / (1 - s) */
    *im = (si * dr + (1 + sr) * si) / norm;
}

/* The echo, as every stage's program has it. From its first read of the delay
 * memory (step r):
 *   r, r+2, r+4, r+6   read each tap and the word after it
 *   r+3..r+10          each tap's low-pass: a * itself + b * word + b' * next word
 *   r+11..r+14         input + feedback * (the two low-passes), written to the memory
 *   r+14..r+18         wet * tap + dry * input, for each tap
 * and a little later each of those is copied to a DSP output. */
static void find_echo(struct snd_fast *f)
{
    const struct snd_dsp *d = &f->song.dsp;
    struct snd_fast_echo *e = &f->echo;
    unsigned r = 0;
    while (r < d->steps && !(d->step[r].flags & F_MRT))
        r++;
    if (r + 20 > d->steps)
        return;
    const struct snd_dsp_step *p = &d->step[r];
    static const uint8_t reads[] = { 0, 2, 4, 6 }, products[] = { 3, 4, 5, 7, 8, 9, 11, 12, 13, 14, 15, 16, 17 };
    for (unsigned k = 0; k < sizeof reads; k++)
        if ((p[reads[k]].flags & (F_MRT | F_NXADR | F_TABLE | F_NOFL | F_ADRGB)) != (F_MRT | (k & 1 ? F_NXADR : 0)))
            return;
    for (unsigned k = 0; k < sizeof products; k++)
        if (!is_product(&p[products[k]]))
            return;
    if (p[0].masa != p[2].masa || p[4].masa != p[6].masa || !(p[14].flags & F_MWT) || (p[14].flags & (F_TABLE | F_NOFL)))
        return;
    /* the words read go to the low-passes and the outputs in the order described */
    if (!(p[2].flags & F_IWT) || !(p[4].flags & F_IWT) || !(p[6].flags & F_IWT) || !(p[8].flags & F_IWT) ||
        p[4].ira != p[2].iwa || p[5].ira != p[4].iwa || p[8].ira != p[6].iwa || p[9].ira != p[8].iwa ||
        p[14].ira != p[2].iwa || p[16].ira != p[6].iwa)
        return;
    if (!(p[6].flags & F_TWT) || !(p[10].flags & F_TWT) || !(p[16].flags & F_TWT) || !(p[18].flags & F_TWT) ||
        p[11].tra != p[6].twa || p[12].tra != p[10].twa || p[15].tra != p[13].tra || p[17].tra != p[13].tra)
        return;
    int a = d->coef[p[3].cra], b = d->coef[p[4].cra], gain = d->coef[p[13].cra], out_gain[2] = { 4096, 4096 };
    if (d->coef[p[7].cra] != a || d->coef[p[5].cra] != b || d->coef[p[8].cra] != b || d->coef[p[9].cra] != b ||
        d->coef[p[12].cra] != d->coef[p[11].cra] || d->coef[p[16].cra] != d->coef[p[14].cra] ||
        d->coef[p[17].cra] != d->coef[p[15].cra] || a < 0 || a >= 4096)
        return;
    int input = register_input(d, p[13].tra, r + 13, &gain);
    int out0 = register_output(d, p[16].twa, r + 16, &out_gain[0]);
    int out1 = register_output(d, p[18].twa, r + 18, &out_gain[1]);
    if (input < 0 || out0 < 0 || out1 < 0 || out_gain[0] != out_gain[1])
        return;

    e->input = (uint8_t)input;
    e->out[0] = (uint8_t)out0;
    e->out[1] = (uint8_t)out1;
    for (unsigned k = 0; k < 2; k++) {
        uint32_t samples = (d->madrs[p[k * 4].masa] - d->madrs[p[14].masa]) & d->ring_mask;
        uint32_t frames = (uint32_t)(((uint64_t)samples * effect_rate(f) + SND_RATE / 2) / SND_RATE);
        e->tap[k] = (uint16_t)(frames < 1 ? 1 : frames > SND_FAST_DELAY - 2 ? SND_FAST_DELAY - 2 : frames);
    }
    /* the low-pass, (b + b z^-1) / (1 - a z^-1), turning at the same frequency */
    if (effect_rate(f) != SND_RATE) {
        double pole = a / 4096.0, none = 0, through = 2 * b / 4096.0 / (1 - pole);
        move_pole((double)SND_RATE / effect_rate(f), &pole, &none);
        a = (int)floor(pole * 4096 + 0.5);
        b = (int)floor(through * (1 - pole) / 2 * 4096 + 0.5);
    }
    e->damp_a = (int16_t)a;
    e->damp_b = (int16_t)b;
    e->gain = (int16_t)gain;
    e->feedback = d->coef[p[11].cra];
    e->wet = (int16_t)(d->coef[p[14].cra] * out_gain[0] >> 12);
    e->dry = (int16_t)(d->coef[p[15].cra] * out_gain[0] >> 12);
    e->on = true;
}

/* The tone filter some programs put on another input: from step q,
 *   q..q+4      b2 * x'' + b1 * x' + b0 * x + a1 * y' + a2 * y''
 *   q+5, q+6    twice that is y, kept and passed on
 * with the input copied in before and the result copied to a DSP output after. */
static void find_tone(struct snd_fast *f)
{
    const struct snd_dsp *d = &f->song.dsp;
    struct snd_fast_tone *t = &f->tone;
    for (unsigned q = 1; q + 8 < d->steps; q++) {
        const struct snd_dsp_step *p = &d->step[q];
        bool fits = (p[0].flags & (F_TWT | F_ZERO)) == (F_TWT | F_ZERO) && (p[5].flags & F_TWT) && p[5].shft == 1 &&
                    (p[6].flags & F_TWT) && p[6].shft == 1 && !d->coef[p[5].cra] && is_product(&p[5]);
        for (unsigned k = 0; k < 5 && fits; k++)
            fits = is_product(&p[k]) && !(p[k].flags & F_XSEL) && (!k || (p[k].flags & F_BSEL)) &&
                   p[k].tra == (k < 3 ? p[0].twa + 2 - k : p[5].twa + k - 2);
        if (!fits || !is_product(&p[-1]) || (p[-1].flags & (F_XSEL | F_ZERO)) != F_ZERO)
            continue;
        int gain = d->coef[p[-1].cra], out_gain = 4096;
        int input = register_input(d, p[-1].tra, q - 1, &gain);
        int out = register_output(d, p[6].twa, q + 6, &out_gain);
        if (input < 0 || out < 0)
            continue;

        /* x and y terms of twice the sum, as the program has them */
        double b[3] = { d->coef[p[2].cra] / 2048.0, d->coef[p[1].cra] / 2048.0, d->coef[p[0].cra] / 2048.0 };
        double a[2] = { d->coef[p[3].cra] / 2048.0, d->coef[p[4].cra] / 2048.0 };
        if (effect_rate(f) != SND_RATE) {
            /* its poles moved to turn at the same frequency, its level at 0 Hz kept */
            double through = (b[0] + b[1] + b[2]) / (1 - a[0] - a[1]), split = a[0] * a[0] + 4 * a[1];
            double re[2] = { a[0] / 2, a[0] / 2 }, im[2] = { 0, 0 };
            if (split >= 0) {
                re[0] += sqrt(split) / 2;
                re[1] -= sqrt(split) / 2;
            } else {
                im[0] = sqrt(-split) / 2;
                im[1] = -im[0];
            }
            move_pole((double)SND_RATE / effect_rate(f), &re[0], &im[0]);
            move_pole((double)SND_RATE / effect_rate(f), &re[1], &im[1]);
            a[0] = re[0] + re[1];
            a[1] = -(re[0] * re[1] - im[0] * im[1]);
            double shape = b[0] + b[1] + b[2];
            for (unsigned k = 0; k < 3; k++)
                b[k] = shape ? b[k] / shape * through * (1 - a[0] - a[1]) : 0;
        }
        for (unsigned k = 0; k < 3; k++)
            t->b[k] = (int32_t)floor(b[k] * gain / 4096 * out_gain / 4096 * 16384 + 0.5);
        t->a[0] = (int32_t)floor(a[0] * 16384 + 0.5);
        t->a[1] = (int32_t)floor(a[1] * 16384 + 0.5);
        t->input = (uint8_t)input;
        t->out = (uint8_t)out;
        t->on = true;
        return;
    }
}

/* The rest of the inputs, if the program does no more than pass them on to its
 * outputs: in the stages' programs, inputs 1-4 (which some sound effects send to)
 * go through filters whose coefficients are 0, and come out of one or two outputs
 * as they went in. Found by an impulse; such an input's level, through the
 * outputs' slots, joins the direct one of each voice that sends to it (a sample
 * or two early). */
static void find_through(struct snd_fast *f)
{
    enum { PROBE = 1 << 18, SAMPLES = 8 };      /* a sample of 16384 at full send level */
    int16_t answer[SAMPLES][16];
    for (unsigned in = 0; in < 16; in++) {
        if ((f->echo.on && in == f->echo.input) || (f->tone.on && in == f->tone.input))
            continue;
        snd_dsp_impulse(&f->song, in, PROBE, SAMPLES, answer);
        int32_t l = 0, r = 0;
        bool plain = true;
        for (unsigned o = 0; o < 16 && plain; o++) {
            unsigned heard = 0;
            for (unsigned t = 0; t < SAMPLES; t++)
                if (answer[t][o]) {
                    heard++;
                    l += answer[t][o] * f->song.slot[o].effect[0] / 16384;
                    r += answer[t][o] * f->song.slot[o].effect[1] / 16384;
                }
            plain = heard <= 1;
        }
        if (plain) {
            f->through[in][0] = (int16_t)(l > 0x7FFF ? 0x7FFF : l);
            f->through[in][1] = (int16_t)(r > 0x7FFF ? 0x7FFF : r);
        }
    }
}

/* ---- blocks ------------------------------------------------------------------ */

/* The next `samples` SCSP samples: the output frames that lie in them are
 * written to `out`, and counted. The first `skip` samples' envelope steps have
 * been taken already; the slots in `fresh` begin a note with these samples. */
uint32_t (*snd_fast_clock)(void);
struct snd_fast_profile snd_fast_profile;

/* Time since `*mark` into `*into`, if there is a clock. */
static void spent(uint32_t *mark, uint32_t *into)
{
    if (snd_fast_clock) {
        uint32_t now = snd_fast_clock();
        *into += now - *mark;
        *mark = now;
    }
}

static unsigned segment(struct snd_fast *f, int16_t *out, unsigned samples, unsigned skip, uint32_t fresh)
{
    struct snd_song *s = &f->song;
    struct snd_fast_profile *pr = &snd_fast_profile;
    uint32_t mark = snd_fast_clock ? snd_fast_clock() : 0;
    uint32_t span = samples * f->rate;
    unsigned frames = span > f->ahead ? (span - f->ahead + SND_RATE - 1) / SND_RATE : 0;
    /* everything sounds one sample late, so the lines start one sample in */
    struct line line;
    line.per_frame = (int32_t)(((uint32_t)SND_RATE << 8) / (span >> 8));
    line.lead = ((int32_t)f->ahead - (int32_t)f->rate) * line.per_frame / SND_RATE;
    int32_t to[SND_SLOTS];
    uint32_t careful = 0, plain = 0;
    struct attacks attacks = { 0, skip, { 0 } };
    /* A note starts one sample into the block: at the first frame from there on,
     * after `wait` frames, it is as far into its sample as that frame is past the start. */
    unsigned wait = 0;
    uint32_t start = f->ahead;
    while (start < f->rate) {
        start += SND_RATE;
        wait++;
    }
    uint32_t into = ((start - f->rate) << 16) / SND_RATE;       /* of a frame, 16.16 */

    if (frames)
        memset(block_bus, 0, frames * sizeof block_bus[0]);

    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        if (t->playing && t->mdl > 4) {
            /* FM, and the slots it listens to */
            careful |= 1u << n | 1u << ((n + t->mdxsl) & 31) | 1u << ((n + t->mdysl) & 31);
        }
        if (t->eg_level >= EG_SILENT && !t->egbypass)
            t->playing = false;
        unsigned before = t->eg_level;
        bool still = !t->touched && !t->alfos && t->eg_phase != EG_ATTACK && !(fresh >> n & 1);
        if (t->eg_phase == EG_ATTACK) {
            attacks.slots |= 1u << n;
            attacks.level[n] = t->eg_level;
        }
        if (t->eg_level < 0x3FF || t->eg_phase != EG_RELEASE)
            envelope_advance(t, s->sample + skip, samples - skip);
        /* a level that nothing has moved is the last block's */
        if (t->playing)
            to[n] = still && t->eg_level == before ? f->level[n] : level_now(s, t);
    }
    /* a note that has been careful stays so: the two kinds of slot keep time differently */
    careful |= f->careful & ~fresh;
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        bool was_plain = f->plain >> n & 1, starts = fresh >> n & 1;
        if (!t->playing) {
            careful &= ~(1u << n);
            continue;
        }
        /* what the slot was playing sounds on until the new note starts (on its channel, if it has one) */
        if (was_plain && starts && wait && frames && !(f->hw && f->hw->slot_channel[n] >= 0))
            mix_tail(f, n, wait < frames ? wait : frames);
        if (!(careful >> n & 1) && wait < frames && plain_voice(f, n, starts, was_plain, into)) {
            plain |= 1u << n;
        } else if (was_plain && !starts) {
            /* An ordinary voice turning careful in mid-note. It sounds on to where the
             * careful one comes in; its position is that of the block's first frame, and
             * has to be that of the block's start, a sample later. */
            uint32_t step = sample_step(s, t);
            int64_t pos = (int64_t)t->addr << 14 | t->frac;
            if (wait && frames)
                mix_tail(f, n, wait < frames ? wait : frames);
            pos += (int64_t)step * ((int32_t)f->rate - (int32_t)f->ahead) / (int32_t)f->rate;
            if (pos < 0)
                pos = 0;
            t->addr = (uint16_t)(pos >> 14);
            t->frac = (uint16_t)(pos & 0x3FFF);
            careful |= 1u << n;
        } else {
            careful |= 1u << n;
        }
    }

    /* The SCSP lets a released note ring on to 90 dB down. Nobody hears the last
     * of it: once it adds little enough to the mix, it fades out over a block. */
    uint32_t faded = f->faded & ~fresh;
    f->faded = 0;
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        if (!t->playing || t->eg_phase != EG_RELEASE)
            continue;
        if (faded >> n & 1) {
            t->playing = false;
            plain &= ~(1u << n);
            careful &= ~(1u << n);
            continue;
        }
        int32_t most = 0x4000;                  /* a slot that is only listened to: its level alone */
        if (plain >> n & 1) {
            const struct snd_fast_voice *m = &f->voice[n];
            most = m->left > m->right ? m->left : m->right;
            if (m->sent >> 1 > most)
                most = m->sent >> 1;
        } else {
            struct shares shares = slot_shares(f, t);
            if (shares.left || shares.right || shares.sent) {
                most = shares.left > shares.right ? shares.left : shares.right;
                if (shares.sent >> 1 > most)
                    most = shares.sent >> 1;
            }
        }
        if ((to[n] >> 15) * most < FADED) {
            to[n] = 0;
            f->faded |= 1u << n;
        }
    }

    /* Quiet ordinary voices move on without a channel or a mix. (Those a tool
     * mutes keep theirs, so that what is heard plays as in the whole mix.) */
    uint32_t silent = plain & f->quiet;
    plain &= ~silent;
    spent(&mark, &pr->slots);
    uint32_t hardware = f->hw && frames ? hw_block(f, &plain, fresh, to, frames, wait, &line) : 0;
    spent(&mark, &pr->hardware);

    /* each careful slot's last outputs, for FM to reach back to */
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        if (careful >> n & 1) {
            if (f->careful >> n & 1)
                memmove(f->past[n], f->past[n] + f->careful_samples, SND_FAST_PAST * sizeof f->past[n][0]);
            else
                memset(f->past[n], 0, SND_FAST_PAST * sizeof f->past[n][0]);
        }
    }
    bool had_careful = f->careful != 0;
    f->careful = careful;
    f->careful_samples = (uint8_t)samples;
    if (careful || had_careful) {
        memcpy(careful_bus[0], f->careful_last, sizeof careful_bus[0]);
        memset(careful_bus[1], 0, samples * sizeof careful_bus[0]);
        if (careful)
            mix_careful(f, careful, f->level, to, samples, &attacks);
        memcpy(f->careful_last, careful_bus[samples], sizeof careful_bus[0]);
    }
    spent(&mark, &pr->careful);

    if (frames) {
        for (unsigned n = 0; n < SND_SLOTS; n++) {
            if ((plain & ~hardware) >> n & 1)
                mix_plain(f, n, f->level[n], to[n], frames, fresh >> n & 1 ? wait : 0, &line);
            else if (silent >> n & 1)
                voice_skip(f, n, frames - (fresh >> n & 1 ? wait : 0));
        }
        spent(&mark, &pr->plain);
        if (careful || had_careful)
            add_careful(f, frames);
        spent(&mark, &pr->careful_out);
        if (f->echo.on && !s->no_effect)
            (f->effect_half ? run_echo_half : run_echo)(f, frames);
        if (f->tone.on && !s->no_effect)
            (f->effect_half ? run_tone_half : run_tone)(f, frames);
        spent(&mark, &pr->effect);
        for (unsigned i = 0; i < frames; i++) {
            out[i * 2] = (int16_t)clamp16(block_bus[i][BUS_LEFT] >> BUS_SHIFT);
            out[i * 2 + 1] = (int16_t)clamp16(block_bus[i][BUS_RIGHT] >> BUS_SHIFT);
        }
    }
    f->plain = 0;
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        lfo_advance(t, samples);
        t->touched = false;
        if (t->playing) {
            f->level[n] = to[n];
            f->plain |= (plain | silent) & 1u << n;
        }
    }
    spent(&mark, &pr->slots);
    f->ahead += frames * SND_RATE - span;
    f->frame += frames;
    if (f->hw)
        f->hw->blocks++;
    s->sample += samples;
    s->lfsr = lfsr_next(lfsr_next(s->lfsr));
    return frames;
}

/* One sequencer period: the driver, then the period's sound, written to `out`
 * (up to SND_FAST_FRAMES frames; returns how many). */
static unsigned block(struct snd_fast *f, int16_t *out)
{
    struct snd_song *s = &f->song;
    unsigned samples = SND_TIMER_SEQ, skip = 0;
    uint32_t fresh = 0;
    bool attack = false;

    if (!f->started) {
        f->started = true;
        samples = SND_TIMER_SEQ - 1;        /* the driver's first step comes one sample early */
    } else {
        snd_sequencer(s);
        /* The pitch pass due somewhere in this period is made at its start: no
         * event lies between, so it writes what it would have written. */
        if (f->until_pitch < SND_TIMER_SEQ) {
            snd_pitch_pass(s);
            f->until_pitch += SND_TIMER_PITCH;
        }
    }
    f->until_pitch = (uint16_t)(f->until_pitch - samples);

    if (s->kyonex) {
        /* Notes start after the period's first envelope step, as on the SCSP. */
        for (unsigned n = 0; n < SND_SLOTS; n++) {
            struct snd_slot *t = &s->slot[n];
            if (t->eg_level >= EG_SILENT && !t->egbypass)
                t->playing = false;
            if (t->eg_level < 0x3FF || t->eg_phase != EG_RELEASE)
                envelope_advance(t, s->sample, 1);
        }
        snd_key_execute(s);
        skip = 1;
    }
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        if (t->struck) {
            t->struck = false;
            fresh |= 1u << n;
            f->quiet = (f->quiet & ~(1u << n)) | (uint32_t)(f->quiet_seq >> t->seq & 1) << n;
            f->level[n] = level_now(s, t);
        }
        attack |= t->playing && t->eg_phase == EG_ATTACK;
    }

    if (attack && samples > ATTACK_SAMPLES) {
        unsigned first = segment(f, out, ATTACK_SAMPLES, skip, fresh);
        return first + segment(f, out + first * 2, samples - ATTACK_SAMPLES, 0, 0);
    }
    return segment(f, out, samples, skip, fresh);
}

void snd_fast_quiet(struct snd_fast *f, unsigned ctl, bool quiet)
{
    if (ctl >= SND_SEQS)
        return;
    if (quiet) {
        f->quiet_seq |= (uint8_t)(1u << ctl);
        return;
    }
    f->quiet_seq &= (uint8_t)~(1u << ctl);
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &f->song.slot[n];
        if ((f->quiet >> n & 1) && t->seq == ctl) {
            f->quiet &= ~(1u << n);
            t->touched = true;          /* an ordinary voice takes its levels again */
        }
    }
}

void snd_fast_effect_half(struct snd_fast *f)
{
    f->effect_half = true;
    memset(&f->echo, 0, sizeof f->echo);
    memset(&f->tone, 0, sizeof f->tone);
    if (f->song.dsp.on) {
        find_echo(f);
        find_tone(f);
    }
}

bool snd_fast_start(struct snd_fast *f, const struct snd_banks *banks, const struct snd_part *parts,
                    unsigned nparts, const uint8_t *playlist, unsigned rate, const int16_t *words)
{
    if (rate < SND_FAST_RATE_MIN || rate > SND_FAST_RATE_MAX)
        return false;
    if (!snd_song_start(&f->song, banks, parts, nparts, playlist))
        return false;
    memset((char *)f + sizeof f->song, 0, sizeof *f - sizeof f->song);
    lfo_tables();
    f->words = words;
    f->rate = rate;
    f->pitch_scale = (uint32_t)((((uint64_t)SND_RATE << 24) + rate / 2) / rate);
    f->per_rate = (1u << 28) / rate;
    f->until_pitch = SND_TIMER_PITCH - 1;
    if (f->song.dsp.on) {
        find_echo(f);
        find_tone(f);
        find_through(f);
    }
    return true;
}

void snd_fast_render(struct snd_fast *f, int16_t *out, unsigned frames)
{
    while (frames) {
        if (f->out_left) {
            unsigned n = frames < f->out_left ? frames : f->out_left;
            memcpy(out, f->out + f->out_at * 2, n * 2 * sizeof *out);
            f->out_at += n;
            f->out_left -= n;
            out += n * 2;
            frames -= n;
        } else if (frames >= SND_FAST_FRAMES) {
            unsigned n = block(f, out);         /* a whole block fits: straight into the caller's */
            out += n * 2;
            frames -= n;
        } else {
            f->out_at = 0;
            f->out_left = block(f, f->out);
        }
    }
}
