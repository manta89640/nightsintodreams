#include "snd.h"

#include <math.h>
#include <string.h>

#include "be.h"

#define SOUND_RAM_LOAD 0xA000u   /* *SND files load here in sound RAM */
#define LAYER_BYTES    32

/* ---- tables (filled once; libm only at start-up) ------------------------ */

/* SCSP envelope times in ms for a full 96 dB sweep, by effective rate 0-63
 * (MAME's SCSP core, as VGMTrans uses them). 0 means "never". */
static const float ar_ms[64] = {
    0, 0, 8100, 6900, 6000, 4800, 4000, 3400, 3000, 2400, 2000, 1700, 1500, 1200, 1000, 860,
    760, 600, 500, 430, 380, 300, 250, 220, 190, 150, 130, 110, 95, 76, 63, 55,
    47, 38, 31, 27, 24, 19, 15, 13, 12, 9.4f, 7.9f, 6.8f, 6.0f, 4.7f, 3.8f, 3.4f,
    3.0f, 2.4f, 2.0f, 1.8f, 1.6f, 1.3f, 1.1f, 0.93f, 0.85f, 0.65f, 0.53f, 0.44f, 0.40f, 0.35f, 0.01f, 0.01f,
};
static const float dr_ms[64] = {
    0, 0, 118200, 101300, 88600, 70900, 59100, 50700, 44300, 35500, 29600, 25300, 22200, 17700, 14800, 12700,
    11100, 8900, 7400, 6300, 5500, 4400, 3700, 3200, 2800, 2200, 1800, 1600, 1400, 1100, 920, 790,
    690, 550, 460, 390, 340, 270, 230, 200, 170, 140, 110, 98, 85, 68, 57, 49,
    43, 34, 28, 25, 22, 18, 14, 12, 11, 8.5f, 7.1f, 6.1f, 5.4f, 4.3f, 3.6f, 3.1f,
};

/* Headroom for 32 slots summed: the SCSP mixes under a master volume too. */
#ifndef SND_MIX_SHIFT
#define SND_MIX_SHIFT 1
#endif

#define ATT_FULL  (96 * 256)        /* envelope attenuation is in 1/256 dB */
#define ENV_BLOCK 16                /* samples between envelope updates */

/* SCSP LFO (MAME): frequency by LFOF in Hz, pitch depth by PLFOS in cents,
 * amplitude depth by ALFOS in dB */
static const float lfo_hz[32] = {
    0.17f, 0.19f, 0.23f, 0.27f, 0.34f, 0.39f, 0.45f, 0.55f, 0.68f, 0.78f, 0.92f, 1.10f, 1.39f, 1.60f, 1.87f, 2.27f,
    2.87f, 3.31f, 3.92f, 4.79f, 6.15f, 7.18f, 8.60f, 10.8f, 14.4f, 17.2f, 21.5f, 28.7f, 43.1f, 57.4f, 86.1f, 172.3f,
};
static const float plfo_cents[8] = { 0, 7.0f, 13.5f, 27, 55, 112, 230, 494 };
static const float alfo_db[8] = { 0, 0.4f, 0.8f, 1.5f, 3, 6, 12, 24 };
static uint32_t lfo_inc_tab[32];          /* phase step per ENV_BLOCK, 0.32 */

static uint32_t ar_step[64], dr_step[64];   /* per ENV_BLOCK, in 1/256 dB (attack: 1/65536 of full) */
static uint16_t att_gain[ATT_FULL / 16 + 1];/* 1.15 gain per 1/16 dB */
static uint32_t cents_ratio[1200];          /* 2^(c/1200) as 2.30 */
static bool tables_ready;

static void init_tables(void)
{
    for (int r = 0; r < 64; r++) {
        float blocks;
        blocks = ar_ms[r] * SND_RATE / 1000.0f / ENV_BLOCK;
        ar_step[r] = ar_ms[r] > 0 ? (uint32_t)(65536.0f / (blocks < 1 ? 1 : blocks)) : 0;
        blocks = dr_ms[r] * SND_RATE / 1000.0f / ENV_BLOCK;
        dr_step[r] = dr_ms[r] > 0 ? (uint32_t)(ATT_FULL / (blocks < 1 ? 1 : blocks)) + 1 : 0;
    }
    for (unsigned i = 0; i < sizeof att_gain / sizeof att_gain[0]; i++)
        att_gain[i] = (uint16_t)(32767.0 * pow(10.0, -(i / 16.0) / 20.0));
    for (int c = 0; c < 1200; c++)
        cents_ratio[c] = (uint32_t)(pow(2.0, c / 1200.0) * (1u << 30));
    for (int i = 0; i < 32; i++)
        lfo_inc_tab[i] = (uint32_t)(4294967296.0 * lfo_hz[i] * ENV_BLOCK / SND_RATE);
    tables_ready = true;
}

static int32_t gain_of(int32_t att)
{
    if (att <= 0)
        return 32767;
    if (att >= ATT_FULL)
        return 0;
    return att_gain[att >> 4];
}

/* ---- tone banks ---------------------------------------------------------- */

bool snd_banks_parse(struct snd_banks *b, const uint8_t *snd, size_t size)
{
    memset(b, 0, sizeof *b);
    for (size_t p = 0; p + 8 <= size; p += 8) {
        const uint8_t *e = snd + p;
        if (e[0] == 0xFF && e[1] == 0xFF)
            return true;
        unsigned type = e[0] >> 4, id = e[0] & 15;
        uint32_t addr = (uint32_t)e[1] << 16 | e[2] << 8 | e[3];
        uint32_t len = (uint32_t)e[5] << 16 | e[6] << 8 | e[7];
        if (type != 0 || addr < SOUND_RAM_LOAD || addr - SOUND_RAM_LOAD >= size)
            continue;
        uint32_t off = addr - SOUND_RAM_LOAD;
        b->bank[id] = snd + off;
        b->size[id] = len < size - off ? len : size - off;
    }
    return false;
}

static unsigned bank_voices(const uint8_t *bank, size_t size)
{
    unsigned mixer = size >= 2 ? be16(bank) : 0;
    return mixer >= 8 && mixer <= size ? (mixer - 8) / 2 : 0;
}

static const uint8_t *bank_voice(const struct snd_banks *b, unsigned id, unsigned prog, unsigned *layers)
{
    const uint8_t *bank = id < SND_BANKS ? b->bank[id] : NULL;
    if (!bank || prog >= bank_voices(bank, b->size[id]))
        return NULL;
    unsigned off = be16(bank + 8 + prog * 2);
    if (off + 4 > b->size[id])
        return NULL;
    *layers = bank[off + 2] + 1u;
    if (off + 4 + *layers * LAYER_BYTES > b->size[id])
        return NULL;
    return bank + off;
}

/* ---- voices -------------------------------------------------------------- */

enum { ENV_ATTACK, ENV_DECAY1, ENV_DECAY2, ENV_RELEASE };

/* 2^(cents/1200) as 8.24: up to 256 source samples per output sample, which
 * covers the driver's octave table (+7 octaves), with fine resolution low down */
static uint32_t pitch_step(int cents)
{
    int oct = cents >= 0 ? cents / 1200 : -((-cents + 1199) / 1200);
    uint64_t r = cents_ratio[cents - oct * 1200];  /* 2.30 */
    int shift = 6 - oct;                           /* 2.30 -> 8.24, then the octave */
    r = shift >= 0 ? r >> shift : r << -shift;
    return r > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)r;
}

/* ---- pitch, as the driver computes it (SDDRVS.TSK 0x1486-0x14EE) ---------- */

#define DRV_OCTAVES 0x3FE4      /* 256 bytes: OCT in the high nibble, note in the low */
#define DRV_FNS     0x40A4      /* 12 x 128 bytes: low byte of FNS */
static const uint8_t *drv;
static size_t drv_size;

void snd_driver(const uint8_t *tsk, size_t size)
{
    drv = size > DRV_FNS + 12 * 128 ? tsk : NULL;
    drv_size = size;
}

static uint8_t drv_byte(size_t off)
{
    return off < drv_size ? drv[off] : 0;
}

/* pitch: 8.8 semitones from bend and fine tune. Index arithmetic is the driver's,
 * including where it runs past the end of its octave table (the FM modulators
 * of some voices sit there). */
static int last_oct, last_fns;   /* of the latest driver_step, for key rate scaling */

static uint32_t driver_step(unsigned key, unsigned unity, int pitch)
{
    if (!drv) {
        int semis = (int)key - (int)unity + pitch / 256;
        last_oct = semis >= 0 ? semis / 12 : -((-semis + 11) / 12);
        last_fns = 0;
        return pitch_step(((int)key - (int)unity) * 100 + pitch * 100 / 256);
    }
    unsigned word = (unsigned)pitch & 0xFFFF;
    unsigned idx = ((word >> 8) + key + 96 - unity) & 255;
    unsigned t = drv_byte(DRV_OCTAVES + idx);
    int oct = (int8_t)(uint8_t)t >> 4;
    unsigned fi = (((t << 8) | (word & 0xFF)) & 0x0FFE) >> 1;
    unsigned fns = drv_byte(DRV_FNS + fi) + 256u * ((fi >= 495) + (fi >= 899) + (fi >= 1241));
    last_oct = oct;
    last_fns = (int)fns;
    /* SCSP: 2^OCT * (1024 + FNS) / 1024 source samples per output sample, as 8.24 */
    uint64_t step = (uint64_t)(1024 + fns) << 14;
    step = oct >= 0 ? step << oct : step >> -oct;
    return step > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)step;
}

static void voice_gain(struct snd_song *s, struct snd_voice *v, unsigned vel)
{
    const uint8_t *l = v->layer;
    static const int16_t disdl_db[8] = { -1, 36, 30, 24, 18, 12, 6, 0 };
    unsigned disdl = l[24] >> 5, dipan = l[24] & 0x1F;

    /* What the slot outputs (and what FM reads): total level, 0.375 dB a step, and velocity. */
    v->level = gain_of(l[15] * 96) * (int32_t)vel / 127;

    if (disdl_db[disdl] < 0) {                               /* no direct output: FM source only */
        v->gain_l = v->gain_r = 0;
        return;
    }
    int32_t g = gain_of(disdl_db[disdl] * 256);
    g = g * s->volume[v->ch] / 127 * s->expression[v->ch] / 127;

    int32_t pan_att = (dipan & 15) == 15 ? ATT_FULL : (dipan & 15) * 3 * 256;   /* 3 dB a step */
    int32_t gl = g, gr = g;
    if (dipan & 0x10)
        gl = gl * gain_of(pan_att) >> 15;
    else
        gr = gr * gain_of(pan_att) >> 15;
    unsigned p = s->pan[v->ch];                              /* sequence pan, 64 = centre */
    gl = gl * (p <= 64 ? 127 : 127 - (int)(p - 64) * 2) / 127;
    gr = gr * (p >= 64 ? 127 : 127 - (int)(64 - p) * 2) / 127;
    v->gain_l = gl;
    v->gain_r = gr;
}

static struct snd_voice *alloc_voice(struct snd_song *s)
{
    struct snd_voice *best = NULL, *free_voice = NULL;
    unsigned busy = 0;
    for (int i = 0; i < SND_VOICES; i++) {
        struct snd_voice *v = &s->voice[i];
        if (!v->on) {
            if (!free_voice)
                free_voice = v;
            continue;
        }
        busy++;
        if (!best || (v->released && !best->released) ||
            (v->released == best->released && v->env > best->env))
            best = v;
    }
    if (busy + 1 > s->voices_peak)
        s->voices_peak = (uint8_t)(busy + 1);
    if (free_voice)
        return free_voice;
    s->steals++;
    return best;
}

static void note_on(struct snd_song *s, unsigned ch, unsigned key, unsigned vel, uint32_t gate)
{
    unsigned layers;
    const uint8_t *voice = bank_voice(s->banks, s->bank[ch], s->program[ch], &layers);
    if (!voice || vel == 0 || (s->mute >> ch & 1))
        return;
    const uint8_t *bank = s->banks->bank[s->bank[ch]];
    size_t bank_size = s->banks->size[s->bank[ch]];
    for (unsigned i = 0; i < layers; i++) {
        const uint8_t *l = voice + 4 + i * LAYER_BYTES;
        if (l[0] == 0xFF || key < l[0] || key > l[1])
            continue;
        bool pcm8 = l[3] & 0x10;
        uint32_t addr = ((uint32_t)(l[3] & 7) << 16 | be16(l + 4)) & (pcm8 ? 0x7FFFFu : 0x7FFFEu);
        uint32_t lsa = be16(l + 6), lea = be16(l + 8);
        if (addr + (lea + 1) * (pcm8 ? 1u : 2u) > bank_size || lea == 0)
            continue;

        /* The driver retriggers the slot already playing this channel and key
         * (SDDRVS.TSK 0x36EC-0x371E) rather than taking another. */
        struct snd_voice *v = NULL;
        for (int j = 0; j < SND_VOICES && !v; j++) {
            struct snd_voice *w = &s->voice[j];
            if (w->on && w->ch == ch && w->key == key && w->layer == l)
                v = w;
        }
        if (!v)
            v = alloc_voice(s);
        memset(v, 0, sizeof *v);
        v->on = true;
        v->ch = (uint8_t)ch;
        v->key = (uint8_t)key;
        v->layer = l;
        v->pcm8 = pcm8 ? (const int8_t *)(bank + addr) : NULL;
        v->pcm16 = pcm8 ? NULL : bank + addr;
        v->loop_mode = l[3] >> 5 & 3;
        v->loop_start = lsa < lea ? lsa : 0;
        v->loop_end = lea;
        v->gate = gate;
        v->env = 0;
        v->attack = 0;
        v->env_stage = ENV_ATTACK;
        v->bend_range = voice[0];
        /* At the layer's unity key the sample plays at 44.1 kHz. */
        v->unity = l[25];
        v->fine = (int8_t)l[26];
        v->step = driver_step(key, v->unity, v->fine);
        /* Key rate scaling (MAME's SCSP): unless KRS is 15, every rate gets
         * octave + 2 * KRS + FNS bit 9, so higher notes run their envelopes faster. */
        unsigned krs = be16(l + 12) >> 10 & 15;
        v->rate_base = (int8_t)(krs == 15 ? 0 : last_oct + 2 * (int)krs + (last_fns >> 9 & 1));
        voice_gain(s, v, vel);
        /* The driver copies bytes +16-17 to the slot's MDL/MDXSL/MDYSL register as they are
         * (SDDRVS.TSK 0x3846-0x3858), and STWINH from byte +14. */
        unsigned mod = be16(l + 16);
        v->mdl = mod >> 12;
        v->mdxsl = mod >> 6 & 63;
        v->mdysl = mod & 63;
        v->stack_write = !(l[14] & 0x02);
        v->lfo = be16(l + 20);
        v->lfo_inc = lfo_inc_tab[v->lfo >> 10 & 31];
        v->noise = 0x12345;
    }
}

/* Advances a slot's LFO by one ENV_BLOCK: -32768..32767 by waveform. */
static int32_t lfo_wave(struct snd_voice *v, unsigned ws)
{
    uint32_t ph = v->lfo_phase;
    switch (ws) {
    case 0: return (int32_t)(ph >> 16) - 32768;                         /* saw */
    case 1: return ph & 0x80000000u ? -32767 : 32767;                   /* square */
    case 2: {                                                           /* triangle */
        int32_t t = (int32_t)(ph >> 15);                                /* 0..131071 */
        return t < 65536 ? t - 32768 : 98303 - t;
    }
    default:                                                            /* noise */
        v->noise = v->noise * 1103515245u + 12345u;
        return (int32_t)(v->noise >> 16) - 32768;
    }
}

static void lfo_step(struct snd_voice *v)
{
    unsigned plfos = v->lfo >> 5 & 7, alfos = v->lfo & 7;
    if (!plfos && !alfos)
        return;
    v->lfo_phase += v->lfo_inc;
    if (plfos)
        v->lfo_cents = (int32_t)(lfo_wave(v, v->lfo >> 8 & 3) * plfo_cents[plfos] / 32768);
    if (alfos) {
        /* amplitude: attenuation from 0 to the depth, following the wave */
        int32_t w = lfo_wave(v, v->lfo >> 3 & 3) + 32768;               /* 0..65535 */
        v->lfo_att = (int32_t)(w * alfo_db[alfos] * 256 / 65536);
    }
}

static void key_off(struct snd_voice *v)
{
    if (v->env_stage == ENV_ATTACK)   /* release from wherever the attack got to */
        v->env = 0;
    v->released = true;
    v->env_stage = ENV_RELEASE;
}

static void envelope(struct snd_voice *v)
{
    const uint8_t *l = v->layer;
    unsigned adsr1 = be16(l + 10), adsr2 = be16(l + 12);
    unsigned ar = adsr1 & 31, d1r = adsr1 >> 6 & 31, d2r = adsr1 >> 11 & 31;
    unsigned rr = adsr2 & 31, dl = adsr2 >> 5 & 31;
    /* effective rate: 0 stays 0 (never moves), else 2R plus key rate scaling */
#define RATE(r) ((r) == 0 ? 0 : ((int)(r) * 2 + v->rate_base > 63 ? 63 : \
                 (int)(r) * 2 + v->rate_base < 0 ? 0 : (int)(r) * 2 + v->rate_base))

    switch (v->env_stage) {
    case ENV_ATTACK:
        /* Linear in amplitude, from silence to full. */
        v->attack += ar_step[RATE(ar)];
        if (v->attack >= 65536 || ar >= 31) {
            v->env = 0;
            v->env_stage = ENV_DECAY1;
        }
        break;
    case ENV_DECAY1:
        v->env += (int32_t)dr_step[RATE(d1r)];
        if (v->env >= (int32_t)(dl * 3 * 256)) {
            v->env = (int32_t)(dl * 3 * 256);
            v->env_stage = ENV_DECAY2;
        }
        break;
    case ENV_DECAY2:
        v->env += (int32_t)dr_step[RATE(d2r)];
        break;
    default:
        v->env += (int32_t)dr_step[RATE(rr)];
        break;
    }
#undef RATE
    if (v->env >= ATT_FULL)
        v->on = false;
}

static int32_t fetch(const struct snd_voice *v, uint32_t i)
{
    return v->pcm8 ? (int32_t)v->pcm8[i] * 256 : (int16_t)be16(v->pcm16 + i * 2);
}

/* Wraps a sample index into the sample: past the end it continues in the loop. */
static bool wrap(const struct snd_voice *v, int64_t *i)
{
    if (*i < 0)
        *i = 0;
    if (*i < (int64_t)v->loop_end)
        return true;
    uint32_t len = v->loop_end - v->loop_start;
    if (v->loop_mode == 0 || !len)
        return false;
    *i = v->loop_start + (*i - v->loop_start) % len;
    return true;
}

/* One sample of a slot: its output before the direct send, as the stack holds it.
 * mod is the FM input from the stack. */
static int32_t slot_sample(struct snd_voice *v, uint32_t step, int32_t mod_in)
{
    int32_t mod = 0;
    if (v->mdl) {
        /* MAME's SCSP: ((x + y) / 2) << 10 >> (26 - MDL) samples, doubled for 16-bit */
        mod = (mod_in << 10) >> (26 - v->mdl);
        if (!v->pcm8)
            mod <<= 1;
    }

    int64_t i = (int64_t)(v->pos >> 32);
    if (!wrap(v, &i)) {
        v->on = false;
        return 0;
    }
    v->pos = (uint64_t)i << 32 | (uint32_t)v->pos;           /* keep the base position wrapped */
    int64_t a_i = i + mod, b_i = a_i + 1;
    int32_t a = wrap(v, &a_i) ? fetch(v, (uint32_t)a_i) : 0;
    int32_t b = wrap(v, &b_i) ? fetch(v, (uint32_t)b_i) : a;
    int32_t frac = (int32_t)((v->pos >> 17) & 0x7FFF);
    int32_t smp = a + (((b - a) * frac) >> 15);

    int32_t g = v->env_stage == ENV_ATTACK ? (int32_t)(v->attack >> 1) : gain_of(v->env);
    if (v->lfo_att)
        g = g * gain_of(v->lfo_att) >> 15;
    smp = (smp * g >> 15) * v->level >> 15;
    v->pos += (uint64_t)step << 8;                /* pos is 32.32 */
    return smp;
}

static uint32_t voice_step(const struct snd_song *s, const struct snd_voice *v)
{
    uint32_t step = v->step;
    if (s->bend[v->ch]) {
        int bend = s->bend[v->ch] * (int)v->bend_range * 256 / 8192;   /* 8.8 semitones */
        step = driver_step(v->key, v->unity, bend + v->fine);
    }
    if (v->lfo_cents)               /* the LFO acts on the slot's pitch directly */
        step = (uint32_t)((uint64_t)step * pitch_step(v->lfo_cents) >> 24);
    return step;
}

/* All 32 slots in order, a sample at a time, like the SCSP: each slot can read
 * the stack of the last 64 slot outputs (its own entry from two samples back is
 * at offset 0, the slot before it this sample at 63), then pushes its own. */
static void mix(struct snd_song *s, int32_t *acc, unsigned frames)
{
    uint32_t step[SND_VOICES];
    for (int i = 0; i < SND_VOICES; i++)
        step[i] = s->voice[i].on ? voice_step(s, &s->voice[i]) : 0;

    for (unsigned f = 0; f < frames; f++, s->samples++) {
        int32_t l = 0, r = 0;
        for (int i = 0; i < SND_VOICES; i++) {
            struct snd_voice *v = &s->voice[i];
            unsigned pos = s->stack_pos;
            s->stack_pos = (pos + 1) & 63;
            if (v->on && (s->samples & (ENV_BLOCK - 1)) == 0) {
                envelope(v);
                lfo_step(v);
                step[i] = voice_step(s, v);
            }
            if (!v->on) {
                s->stack[pos] = 0;
                continue;
            }
            int32_t mod = (s->stack[(pos + v->mdxsl) & 63] + s->stack[(pos + v->mdysl) & 63]) / 2;
            int32_t out = slot_sample(v, step[i], mod);
            s->stack[pos] = v->stack_write ? out : 0;
            l += out * v->gain_l >> 15;
            r += out * v->gain_r >> 15;
        }
        acc[f * 2] = l;
        acc[f * 2 + 1] = r;
    }
}

/* ---- sequencer ----------------------------------------------------------- */

static void set_tempo(struct snd_song *s, uint32_t mpqn)
{
    /* output samples per tick, 16.16 */
    s->us_per_tick = (uint32_t)(((uint64_t)mpqn * SND_RATE << 16) / (1000000ull * s->ppqn));
}

static void tempo_advance(struct snd_song *s)
{
    while (s->tempo < s->tempo_end && s->tick >= s->tempo_next) {
        set_tempo(s, be32(s->tempo + 4));
        s->tempo += 8;
        if (s->tempo < s->tempo_end)
            s->tempo_next += be32(s->tempo);
    }
}

bool snd_song_start(struct snd_song *s, const struct snd_banks *banks, const uint8_t *seq,
                    size_t size, unsigned song)
{
    if (!tables_ready)
        init_tables();
    memset(s, 0, sizeof *s);
    if (size < 6 || song >= be16(seq))
        return false;
    uint32_t off = be32(seq + 2 + song * 4);
    if (off + 8 > size)
        return false;
    const uint8_t *h = seq + off;
    unsigned ntempo = be16(h + 2), track = be16(h + 4);
    if (8 + ntempo * 8 != track || off + track >= size)
        return false;

    s->banks = banks;
    s->seq = h;
    s->seq_size = size - off;
    s->ppqn = be16(h);
    s->tempo = h + 8;
    s->tempo_end = h + track;
    s->tempo_next = ntempo ? be32(h + 8) : 0;
    set_tempo(s, ntempo ? be32(h + 12) : 500000);
    s->track = s->pos = h + track;
    s->end = seq + size;
    for (int c = 0; c < 16; c++) {
        s->volume[c] = 127;
        s->expression[c] = 127;
        s->pan[c] = 64;
    }
    return true;
}

static bool need(struct snd_song *s, unsigned n)
{
    if (s->pos + n > s->end) {
        s->ended = true;
        return false;
    }
    return true;
}

static void execute(struct snd_song *s, const uint8_t *e)
{
    unsigned st = e[0], ch = st & 15;
    if (st < 0x80) {
        uint32_t gate = ((st & 0x40u) << 2 | e[3]) + s->gate_extra;
        s->gate_extra = 0;
        note_on(s, ch, e[1], e[2], gate ? gate : 1);
        return;
    }
    switch (st & 0xF0) {
    case 0xB0: {
        unsigned val = e[2] & 0x7F;
        switch (e[1]) {
        case 7:  s->volume[ch] = (uint8_t)val; break;
        case 10: s->pan[ch] = (uint8_t)val; break;
        case 11: s->expression[ch] = (uint8_t)val; break;
        case 32: s->bank[ch] = (uint8_t)(val & 15); break;
        default: break;
        }
        break;
    }
    case 0xC0: s->program[ch] = e[1] & 0x7F; break;
    case 0xE0: s->bend[ch] = (int16_t)((e[1] << 7) - 8192); break;
    default: break;
    }
}

/* Reads the next event; returns its delta, sets *ev (NULL for timing-only events). */
static uint32_t read_event(struct snd_song *s, const uint8_t **ev)
{
    *ev = NULL;
    if (!need(s, 1))
        return 0;
    const uint8_t *e = s->pos;
    unsigned st = e[0];
    bool counted = !(st >= 0x80 && st <= 0x8F);
    uint32_t delta = 0;

    if (st < 0x80) {
        if (!need(s, 5))
            return 0;
        delta = (st & 0x20u) << 3 | e[4];
        s->pos += 5;
        *ev = e;
    } else if ((st & 0xF0) == 0xB0) {
        if (!need(s, 4))
            return 0;
        delta = (e[2] & 0x80u) << 1 | e[3];
        s->pos += 4;
        *ev = e;
    } else if ((st & 0xF0) >= 0xC0) {
        if (!need(s, 3))
            return 0;
        delta = e[2];
        s->pos += 3;
        *ev = e;
    } else {
        switch (st) {
        case 0x81:                               /* call: play `count` events at target */
            if (!need(s, 4))
                return 0;
            if (s->call_return) {                /* no nesting */
                s->ended = true;
                return 0;
            }
            s->call_return = s->pos + 4;
            s->call_left = e[3];
            s->pos = s->track + be16(e + 1);
            return 0;
        case 0x82:                               /* loop point / loop back */
            if (!need(s, 2))
                return 0;
            delta = e[1];
            s->pos += 2;
            if (!s->loop_start)
                s->loop_start = s->pos;
            else
                s->pos = s->loop_start;
            return delta;
        case 0x83:
            s->ended = true;
            return 0;
        case 0x87: s->gate_extra += 256;  s->pos++; return 0;
        case 0x88: s->gate_extra += 512;  s->pos++; return 0;
        case 0x89: s->gate_extra += 2048; s->pos++; return 0;
        case 0x8A: s->gate_extra += 4096; s->pos++; return 0;
        case 0x8B: s->gate_extra += 8192; s->pos++; return 0;
        case 0x8C: s->pos++; return 256;
        case 0x8D: s->pos++; return 512;
        case 0x8E: s->pos++; return 2048;
        case 0x8F: s->pos++; return 4096;
        default:
            s->ended = true;                     /* 0x80, 0x84-0x86: unknown */
            return 0;
        }
    }
    if (counted && s->call_return && --s->call_left == 0) {
        s->pos = s->call_return;
        s->call_return = NULL;
    }
    return delta;
}

/* Runs events until one carries a delay. Each event's delta comes before it
 * takes effect, so such an event is kept until the delta has passed. */
static void run_events(struct snd_song *s)
{
    while (!s->ended && s->wait == 0) {
        if (s->pending) {
            execute(s, s->pending);
            s->pending = NULL;
        }
        const uint8_t *ev;
        uint32_t delta = read_event(s, &ev);
        if (s->ended)
            break;
        if (delta == 0) {
            if (ev)
                execute(s, ev);
        } else {
            s->pending = ev;
            s->wait = delta;
        }
    }
}

static void tick(struct snd_song *s)
{
    for (int i = 0; i < SND_VOICES; i++) {
        struct snd_voice *v = &s->voice[i];
        if (v->on && !v->released && v->gate && --v->gate == 0)
            key_off(v);
    }
    s->tick++;
    if (s->wait)
        s->wait--;
    tempo_advance(s);
}

void snd_render(struct snd_song *s, int16_t *out, unsigned frames)
{
    static int32_t acc[2 * 256];
    while (frames) {
        run_events(s);
        /* samples until the next tick */
        uint32_t until = (uint32_t)(((uint64_t)s->us_per_tick - s->tick_frac + 0xFFFF) >> 16);
        unsigned n = frames < 256 ? frames : 256;
        if (until && n > until)
            n = until;
        if (!n)
            n = 1;
        mix(s, acc, n);
        for (unsigned f = 0; f < n * 2; f++) {
            int32_t x = acc[f] >> SND_MIX_SHIFT;
            out[f] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        }
        out += n * 2;
        frames -= n;
        s->tick_frac += (uint64_t)n << 16;
        while (s->tick_frac >= s->us_per_tick && s->us_per_tick) {
            s->tick_frac -= s->us_per_tick;
            tick(s);
        }
    }
}
