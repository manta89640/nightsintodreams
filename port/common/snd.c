#include "snd.h"

#include <math.h>
#include <string.h>

#include "be.h"

#define LAYER_BYTES 32
#define TIMER_SEQ   88      /* samples between sequencer steps: the driver's timer B */
/* Its main loop passes over 8 slots every timer A period of 179 samples, but
 * loses about one period in four: the sequencer interrupt clears timer A's flag
 * along with its own. On the reference the passes average 245-249 samples apart
 * over the six stage songs. */
#define TIMER_PITCH 246

void (*snd_trace)(const struct snd_song *s, unsigned slot, bool on);

/* ---- sound RAM ------------------------------------------------------------ */

bool snd_banks_parse(struct snd_banks *b, const uint8_t *snd, size_t size)
{
    memset(b, 0, sizeof *b);
    b->snd = snd;
    b->snd_size = size;
    for (size_t p = 0; p + 8 <= size; p += 8) {
        const uint8_t *e = snd + p;
        if (e[0] == 0xFF && e[1] == 0xFF)
            return true;
        unsigned type = e[0] >> 4, id = e[0] & 15;
        uint32_t addr = be32(e) & 0xFFFFF, len = be32(e + 4) & 0xFFFFF;
        if (addr < SND_RAM_SND || addr - SND_RAM_SND >= size)
            continue;
        if (type == 0)
            b->bank[id] = addr;
        else if (type == 2 && id == 0 && len >= 0x540)
            b->effect = addr;
    }
    return false;
}

/* n bytes of the *SND file at a sound RAM address, or NULL. */
static const uint8_t *ram(const struct snd_banks *b, uint32_t addr, uint32_t n)
{
    uint32_t off = addr - SND_RAM_SND;
    return addr >= SND_RAM_SND && off <= b->snd_size && n <= b->snd_size - off ? b->snd + off : NULL;
}

/* ---- pitch, as the driver computes it (SDDRVS.TSK 0x1486-0x14EE) ---------- */

#define DRV_OCTAVES 0x3FE4      /* 256 bytes: OCT in the high nibble, note in the low */
#define DRV_FNS     0x40A4      /* 12 x 128 bytes: low byte of FNS */

static uint8_t oct_tab[256];
static uint16_t fns_tab[2048];
static bool tables_ready, have_driver;

static void formula_tables(void)
{
    for (int i = 0; i < 256; i++) {
        int semis = i < 192 ? i - 96 : 0, oct = semis >= 0 ? semis / 12 : -((-semis + 11) / 12);
        oct_tab[i] = (uint8_t)((oct & 15) << 4 | (semis - oct * 12));
    }
    for (int i = 0; i < 2048; i++)
        fns_tab[i] = i < 12 * 128 ? (uint16_t)(1024.0 * (pow(2.0, i / 128.0 / 12.0) - 1.0) + 0.5) : 0;
}

void snd_driver(const uint8_t *tsk, size_t size)
{
    have_driver = tsk && size >= DRV_FNS + 2048;
    tables_ready = true;
    if (!have_driver) {
        formula_tables();
        return;
    }
    memcpy(oct_tab, tsk + DRV_OCTAVES, 256);
    /* The table holds the low byte; the driver adds 256 at each of these indexes.
     * It reads on past the 12 notes for the keys beyond its octave table. */
    for (unsigned i = 0; i < 2048; i++)
        fns_tab[i] = (uint16_t)(tsk[DRV_FNS + i] + 256u * ((i >= 495) + (i >= 899) + (i >= 1241)));
}

/* The slot's pitch register (OCT, FNS) for a key. pitch is 8.8 semitones of bend,
 * vibrato and fine tune. Past +95 semitones the driver runs off its octave table,
 * and some FM modulators depend on what it finds there. */
static uint16_t pitch_reg(unsigned key, unsigned unity, int pitch)
{
    unsigned word = (unsigned)pitch & 0xFFFF;
    unsigned t = oct_tab[((word >> 8) + key + 96 - unity) & 255];
    unsigned i = (((t << 8) | (word & 0xFF)) & 0x0FFE) >> 1;
    return (uint16_t)((t >> 4) << 11 | fns_tab[i]);
}

/* ---- SCSP slots ------------------------------------------------------------ */

enum { EG_ATTACK, EG_DECAY1, EG_DECAY2, EG_RELEASE };

#define EG_SILENT 0x3C0     /* the slot stops reading its sample from here */

/* DISDL/EFSDL (6 dB a step, 0 off) and DIPAN/EFPAN (3 dB a step off the left,
 * or with bit 4 off the right; 15 mutes it) as left and right gains, 1.14. */
static void send_levels(int16_t *lr, unsigned level, unsigned pan)
{
    int full = level ? 0x80 << level : 0;
    int cut = full >> ((pan & 15) >> 1);
    if (pan & 1)
        cut -= cut >> 2;
    if ((pan & 15) == 15)
        cut = 0;
    lr[0] = (int16_t)(pan & 16 ? full : cut);
    lr[1] = (int16_t)(pan & 16 ? cut : full);
}

static void slot_write(struct snd_song *s, unsigned n, unsigned r, unsigned v)
{
    struct snd_slot *t = &s->slot[n];
    switch (r) {
    case 0:
        if (v & 0x1000)
            s->kyonex = true;
        v &= 0x0FFF;
        t->kyonb = v & 0x800;
        t->noise = (v >> 7 & 3) == 1;
        t->silent = v >> 8 & 1;         /* SSCTL 2, 3: no source */
        t->loop = v >> 5 & 3;           /* reverse and alternating loops play forward */
        t->pcm8 = v & 0x10;
        t->sa = (t->sa & 0xFFFF) | (v & 15) << 16;
        break;
    case 1: t->sa = (t->sa & 0xF0000) | v; break;
    case 2: t->lsa = (uint16_t)v; break;
    case 3: t->lea = (uint16_t)v; break;
    case 4:
        t->rate[EG_ATTACK] = v & 31;
        t->eghold = v & 0x20;
        t->rate[EG_DECAY1] = v >> 6 & 31;
        t->rate[EG_DECAY2] = v >> 11 & 31;
        break;
    case 5:
        t->rate[EG_RELEASE] = v & 31;
        t->dl = v >> 5 & 31;
        t->krs = v >> 10 & 15;
        t->lpslnk = v & 0x4000;
        t->egbypass = v & 0x8000;
        break;
    case 6:
        v &= 0x0FFF;
        t->tl = v & 0xFF;
        t->sdir = v & 0x100;
        t->stwinh = v & 0x200;
        break;
    case 7:
        t->mdysl = v & 63;
        t->mdxsl = v >> 6 & 63;
        t->mdl = v >> 12;
        break;
    case 8:
        t->fns = v & 0x7FF;
        t->oct = v >> 11 & 15;
        break;
    case 9:
        t->alfos = v & 7;
        t->alfows = v >> 3 & 3;
        t->plfos = v >> 5 & 7;
        t->plfows = v >> 8 & 3;
        t->lfof = v >> 10 & 31;
        t->lfore = v & 0x8000;
        break;
    case 10:
        v &= 0xFF;
        t->imxl = v & 7;
        t->isel = v >> 3 & 15;
        break;
    case 11:
        send_levels(t->direct, v >> 13, v >> 8 & 31);
        send_levels(t->effect, v >> 5 & 7, v & 31);
        break;
    default:
        return;
    }
    t->reg[r] = (uint16_t)v;
}

/* Key rate scaling: added to every envelope rate. */
static unsigned key_scale(const struct snd_slot *t)
{
    if (t->krs == 15)
        return 0;
    int k = t->krs + (t->oct & 8 ? (int)t->oct - 16 : (int)t->oct);
    return k < 0 ? 0 : k > 15 ? 15 : (unsigned)k;
}

/* KYONEX: every slot whose KYONB disagrees with what it is doing starts or releases. */
static void key_execute(struct snd_song *s)
{
    s->kyonex = false;
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        if (t->kyonb != (t->eg_phase == EG_RELEASE))
            continue;
        if (!t->kyonb) {
            t->eg_phase = EG_RELEASE;
        } else {
            t->eg_phase = EG_ATTACK;
            /* attacks start 60 dB down, except the fastest, which start at full level */
            t->eg_level = t->rate[EG_ATTACK] + key_scale(t) >= 32 ? 0 : 0x280;
            t->addr = t->frac = 0;
            t->in_loop = false;
            t->playing = true;
        }
        if (snd_trace)
            snd_trace(s, n, t->kyonb);
    }
}

/* One sample of a slot's envelope. Rates below 0x18 move a step every 2^n samples
 * (odd rates on three of every four such), faster ones every other sample by
 * bigger steps; an attack closes a fraction of what is left instead. */
static void envelope(struct snd_slot *t, uint32_t sc)
{
    unsigned level = t->eg_level, base = t->rate[t->eg_phase], ks = key_scale(t);
    unsigned rate = base + ks > 31 ? 31 : base + ks;
    bool clock;
    if (rate >= 0x18) {
        clock = !(sc & 1);
    } else {
        unsigned n = (0x18 - rate) >> 1;
        uint32_t low = sc & ((2u << n) - 1);
        clock = rate & 1 ? !low && (sc >> (n + 1) & 3) : low == 1u << n;
    }
    if (!base || (t->eg_phase == EG_ATTACK && base + ks >= 32))
        clock = false;
    if (clock) {
        unsigned shift = 4;
        if (rate > 0x18) {
            unsigned r = rate > 0x1E ? 0x1E : rate;
            shift = ((32 - r) >> 1) + (r & 1 & sc >> 1);
        }
        if (t->eg_phase == EG_ATTACK) {
            int down = (int)level - (int)(level >> shift) - 1;
            t->eg_level = (uint16_t)(down < 0 ? 0 : down);
        } else {
            unsigned up = level + (16u >> shift);
            t->eg_level = (uint16_t)(up > 0x3FF ? 0x3FF : up);
        }
    }
    /* phase changes follow the level from before this sample's step */
    if (t->eg_phase == EG_DECAY1) {
        if (level >> 5 == t->dl)
            t->eg_phase = EG_DECAY2;
    } else if (t->eg_phase == EG_ATTACK) {
        if (t->lpslnk ? t->in_loop : level == 0)
            t->eg_phase = EG_DECAY1;
    }
}

/* The slot's LFO counter (0-255) as a pitch offset and as an attenuation. */
static int lfo_pitch(const struct snd_slot *t, uint32_t lfsr)
{
    unsigned c = t->lfo_count;
    int w;
    if (!t->plfos)
        return 0;
    switch (t->plfows) {
    case 0:  w = (int8_t)(c & ~1u); break;                              /* saw */
    case 1:  w = c & 0x80 ? -128 : 126; break;                          /* square */
    case 2:  w = (int8_t)(((c & 0x3F) ^ (c & 0x40 ? 0x3F : 0) ^ (c & 0x80 ? 0x7F : 0)) << 1); break;
    default: w = (int8_t)(lfsr & ~1u); break;                           /* noise */
    }
    w >>= 7 - t->plfos;
    return ((int)(0x40 ^ t->fns >> 4) * w) >> 6;
}

static unsigned lfo_level(const struct snd_slot *t, uint32_t lfsr)
{
    unsigned c = t->lfo_count, w;
    if (!t->alfos)
        return 0;
    switch (t->alfows) {
    case 0:  w = c & ~1u; break;
    case 1:  w = c & 0x80 ? 0xFE : 0; break;
    case 2:  w = ((c ^ (c & 0x80 ? 0xFF : 0)) << 1) & 0xFF; break;
    default: w = lfsr & 0xFE; break;
    }
    return w >> (7 - t->alfos);
}

/* A sample word of a slot's waveform, by index from its start address. */
static int wave(const struct snd_banks *b, const struct snd_slot *t, int32_t i)
{
    if (t->pcm8) {
        uint32_t off = ((t->sa + (uint32_t)i) & 0xFFFFF) - SND_RAM_SND;
        return off < b->snd_size ? (int8_t)b->snd[off] * 256 : 0;
    }
    uint32_t off = ((((t->sa >> 1) + (uint32_t)i) & 0x7FFFF) << 1) - SND_RAM_SND;
    return off + 1 < b->snd_size ? (int16_t)be16(b->snd + off) : 0;
}

/* ---- effect DSP ------------------------------------------------------------ */

#define EXB_REGS 0x40       /* the .EXB's image of SCSP registers 0x700-0xBFF: COEF, MADRS, MPRO */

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

static int32_t sext(int32_t v, unsigned bits)
{
    uint32_t sign = 1u << (bits - 1);
    return (int32_t)(((uint32_t)v & ((sign << 1) - 1)) ^ sign) - (int32_t)sign;
}

/* Delay memory holds 16-bit floats: sign, 4-bit exponent, 11-bit mantissa. */
static int32_t dsp_unpack(unsigned f)
{
    unsigned e = f >> 11 & 15, sign = f >> 15;
    int32_t m = sext((int32_t)(sign << 12 | ((e < 12) ^ sign) << 11 | (f & 0x7FF)), 13);
    return (m * 2048) >> (e > 11 ? 11 : e);
}

static unsigned dsp_pack(int32_t x)
{
    uint32_t m = (uint32_t)(x ^ (x >> 31)) & 0x7FFFFF;
    unsigned e = 0;
    while (e < 12 && !(m & 0x400000)) {
        m <<= 1;
        e++;
    }
    return ((unsigned)(x >> (11 - (e > 11 ? 11 : e))) & 0x87FF) | e << 11;
}

static void dsp_load(struct snd_song *s)
{
    struct snd_dsp *d = &s->dsp;
    const uint8_t *exb = s->banks->effect ? ram(s->banks, s->banks->effect, 0x540) : NULL;
    memset(d, 0, sizeof *d);
    if (!exb)
        return;
    unsigned rbl = exb[32] & 3;
    uint32_t words = 0x2000u << rbl;
    if (words > sizeof d->ring / sizeof d->ring[0])
        return;
    d->ring_mask = words - 1;
    for (unsigned i = 0; i < sizeof d->ring / sizeof d->ring[0]; i++)
        d->ring[i] = 0x6000;                        /* zero, as the driver clears it */
    const uint8_t *r = exb + EXB_REGS;
    for (unsigned i = 0; i < 64; i++)
        d->coef[i] = (int16_t)((int16_t)be16(r + i * 2) >> 3);
    for (unsigned i = 0; i < 32; i++)
        d->madrs[i] = be16(r + 0x80 + i * 2);
    unsigned last = 0;
    for (unsigned i = 0; i < 128; i++) {
        uint32_t hi = be32(r + 0x100 + i * 8), lo = be32(r + 0x104 + i * 8);
        struct snd_dsp_step *p = &d->step[i];
        p->flags = (lo & (F_NXADR | F_ADRGB | F_NOFL | F_BSEL | F_ZERO | F_NEGB | F_YRL | F_FRCL | F_ADRL | F_EWT |
                          F_MRT | F_MWT | F_TABLE)) |
                   (hi >> 5 & 1 ? F_IWT : 0) | (hi >> 15 & 1 ? F_XSEL : 0) | (hi >> 23 & 1 ? F_TWT : 0) |
                   (hi >> 13 & 3) << 5;
        p->tra = hi >> 24 & 127;
        p->twa = hi >> 16 & 127;
        p->ira = hi >> 6 & 63;
        p->iwa = hi & 31;
        p->cra = lo >> 9 & 63;
        p->ewa = lo >> 24 & 15;
        p->masa = lo >> 2 & 31;
        p->shft = lo >> 20 & 3;
        if (hi | lo)
            last = i + 1;
    }
    /* Empty steps after the program still run on the SCSP, but all leave the
     * same state behind: two of them stand for the rest. */
    d->steps = (uint8_t)(last ? (last + 2 > 128 ? 128 : last + 2) : 0);
    d->on = d->steps;
}

static uint16_t *dsp_cell(struct snd_dsp *d)
{
    return d->rw_addr < sizeof d->ring / sizeof d->ring[0] ? &d->ring[d->rw_addr] : NULL;
}

/* One sample of the DSP: mixs[] in, efreg[] out. */
static void dsp_run(struct snd_dsp *d)
{
    for (unsigned n = 0; n < d->steps; n++) {
        const struct snd_dsp_step *p = &d->step[n];
        uint32_t m = p->flags;
        unsigned ira = p->ira, shft = p->shft;

        if (ira < 0x20)
            d->inputs = d->mems[ira];
        else if (ira < 0x30)
            d->inputs = sext(d->mixs[ira & 15] << 4, 24);
        else if (ira < 0x32)
            d->inputs = 0;                          /* external (CD) input */

        int32_t y;
        switch ((m & F_YSEL) >> 5) {
        case 0:  y = sext(d->frc, 13); break;
        case 1:  y = d->coef[p->cra]; break;
        case 2:  y = sext(d->y >> 11, 13); break;
        default: y = d->y >> 4 & 0x0FFF; break;
        }
        if (m & F_YRL)
            d->y = d->inputs;

        /* the shifter: x1 or x2, saturating to 24 bits or wrapping */
        int32_t out = shft == 1 || shft == 2 ? d->sft * 2 : d->sft;
        if (shft < 2)
            out = out > 0x7FFFFF ? 0x7FFFFF : out < -0x800000 ? -0x800000 : out;
        else
            out = sext(out, 24);

        if (m & F_FRCL)
            d->frc = (uint16_t)(shft == 3 ? out & 0xFFF : (out >> 11) & 0x1FFF);

        int32_t temp = d->temp[(p->tra + d->mdec) & 127];
        int32_t x = m & F_XSEL ? d->inputs : temp;
        int32_t add = m & F_BSEL ? d->sft : temp;
        if (m & F_NEGB)
            add = -add;
        if (m & F_ZERO)
            add = 0;
        d->sft = sext((int32_t)(((int64_t)y * x) >> 12) + add, 26);

        if (m & F_EWT)
            d->efreg[p->ewa] = (int16_t)(out >> 8);
        if (m & F_TWT)
            d->temp[(p->twa + d->mdec) & 127] = out;
        if (m & F_IWT)
            d->mems[p->iwa] = d->read_value;

        /* memory accesses land a step after they are asked for */
        uint16_t *cell = dsp_cell(d);
        if (d->read_pending) {
            unsigned w = cell ? *cell : 0;
            d->read_value = d->read_pending == 2 ? sext((int32_t)(w << 8), 24) : dsp_unpack(w);
            d->read_pending = 0;
        } else if (d->write_pending) {
            if (cell)
                *cell = d->write_value;
            d->write_pending = false;
        }
        unsigned addr = d->madrs[p->masa] + (m & F_NXADR);
        if (m & F_ADRGB)
            addr += (unsigned)sext(d->adrs, 12);
        if (!(m & F_TABLE))
            addr = (addr + d->mdec) & d->ring_mask;
        d->rw_addr = addr & 0xFFFF;
        if (m & F_MRT)
            d->read_pending = m & F_NOFL ? 2 : 1;
        if (m & F_MWT) {
            d->write_pending = true;
            d->write_value = (uint16_t)(m & F_NOFL ? out >> 8 : (int32_t)dsp_pack(out));
        }
        if (m & F_ADRL)
            d->adrs = (uint16_t)(shft == 3 ? (out >> 12) & 0xFFF : (d->inputs >> 16) & 0xFFF);
    }
    d->mdec = (d->mdec ? d->mdec : d->ring_mask + 1) - 1;
}

/* ---- mixing ---------------------------------------------------------------- */

/* One output sample. Like the SCSP: the DSP, then every slot's envelope and loop,
 * then every slot's sample. A slot's output reaches the FM stack four slots later. */
static void sample(struct snd_song *s, int16_t *out)
{
    const struct snd_banks *b = s->banks;
    uint32_t sc = s->sample;
    int32_t l = 0, r = 0;

    if (s->dsp.on) {
        dsp_run(&s->dsp);
        memset(s->dsp.mixs, 0, sizeof s->dsp.mixs);
    }

    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        if (t->eg_level >= EG_SILENT && !t->egbypass)
            t->playing = false;
        if (t->eg_level < 0x3FF || t->eg_phase != EG_RELEASE)
            envelope(t, sc);
    }
    if (s->kyonex)
        key_execute(s);
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        if (!t->playing)
            continue;
        if (!t->in_loop) {
            if ((uint16_t)(t->addr + 1) > t->lsa)
                t->in_loop = true;
        } else if ((uint16_t)(t->addr + 1) > t->lea) {
            if (!t->loop)
                t->playing = false;
            t->addr = (uint16_t)(t->addr + t->lsa - t->lea);
        }
    }

    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        unsigned g = sc * SND_SLOTS + n;            /* stack position of this slot's sample */
        int32_t smp = 0;

        if (t->playing) {
            /* FM: two stack entries move the read position; the second sample's
             * fraction comes from the next slot's phase (an SCSP quirk) */
            uint32_t fm = 0;
            if (t->mdl > 4) {
                int32_t x = s->stack[(g + t->mdxsl) & 63] + s->stack[(g + t->mdysl) & 63];
                fm = (uint32_t)((x * 64) >> (16 - t->mdl)) & ~1u;
            }
            uint32_t p0 = fm + (t->frac >> 8), p1 = fm + (s->slot[(n + 1) & 31].frac >> 8);
            int32_t i = t->addr;
            int s0 = wave(b, t, i + sext((int32_t)(p0 >> 6), 11));
            int s1 = wave(b, t, i + 1 + sext((int32_t)(p1 >> 6), 11));
            unsigned f = p0 & 63;
            if (!t->noise && !t->silent)
                smp = (int16_t)((s0 * (int)(64 - f) + s1 * (int)f) >> 6);
            unsigned step = (((0x400u ^ t->fns) + (unsigned)lfo_pitch(t, s->lfsr)) << (t->oct ^ 8)) >> 4;
            step += t->frac;
            t->addr = (uint16_t)(t->addr + (step >> 14));
            t->frac = step & 0x3FFF;
        }
        if (t->noise)
            smp = (int16_t)(s->lfsr << 8);

        if (--t->lfo_time == 0) {
            t->lfo_count++;
            t->lfo_time = (uint16_t)((((8u - (t->lfof & 3)) << 7) >> (t->lfof >> 2)) - 4);
        }
        if (t->lfore)
            t->lfo_count = 0;
        s->lfsr = s->lfsr >> 1 | ((s->lfsr >> 5 ^ s->lfsr) & 1) << 16;

        if (smp && !t->sdir) {
            /* envelope, total level and tremolo add up: 6 dB every 64 */
            unsigned att = (t->eg_phase == EG_ATTACK && t->eghold) || t->egbypass ? 0 : t->eg_level;
            att += (unsigned)t->tl << 2;
            att += lfo_level(t, s->lfsr);
            if (att > 0x3FF)
                att = 0x3FF;
            smp = (smp * (int)((att & 63) ^ 127)) >> ((att >> 6) + 7);
        }

        if (!s->slot[(n - 4) & 31].stwinh)
            s->stack[(g - 4) & 63] = s->delay[3];
        s->delay[3] = s->delay[2];
        s->delay[2] = s->delay[1];
        s->delay[1] = s->delay[0];
        s->delay[0] = (int16_t)smp;

        if (smp && !(s->mute >> t->ch & 1)) {
            if (t->imxl && s->dsp.on && !s->no_effect)
                s->dsp.mixs[t->isel] = (s->dsp.mixs[t->isel] + ((smp * 16) >> (7 - t->imxl))) & 0xFFFFF;
            l += (smp * t->direct[0]) >> 14;
            r += (smp * t->direct[1]) >> 14;
        }
        if (n < 16 && s->dsp.on) {                  /* slots 0-15 return the DSP's 16 outputs */
            l += (s->dsp.efreg[n] * t->effect[0]) >> 14;
            r += (s->dsp.efreg[n] * t->effect[1]) >> 14;
        }
    }
    s->sample++;
    out[0] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
    out[1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
}

/* ---- the driver's note logic (SDDRVS.TSK 0x2DAE-0x3FE4) --------------------- */

#define LIST_MAX 32

struct layer_slot {
    const uint8_t *layer;
    uint8_t index, slot;
};

static void set_byte(struct snd_song *s, unsigned n, unsigned r, bool high, unsigned v)
{
    unsigned w = s->slot[n].reg[r];
    slot_write(s, n, r, high ? (w & 0x00FF) | (v & 0xFF) << 8 : (w & 0xFF00) | (v & 0xFF));
}

/* The driver's key off: KYONB clear, executed at once. */
static void key_off(struct snd_song *s, unsigned n)
{
    slot_write(s, n, 0, (s->slot[n].reg[0] & 0x07FF) | 0x1000);
    key_execute(s);
}

/* The slot's total level from its loudness (0-255) and the song's level offset (0x39EE). */
static void set_level(struct snd_song *s, unsigned n, unsigned loud)
{
    s->slot[n].loud = (uint8_t)loud;
    if (s->level_offset) {
        int v = (int)loud + s->level_offset;
        loud = v < 0 ? 0 : v > 255 ? 255 : (unsigned)v;
    }
    set_byte(s, n, 6, false, ~loud);
}

/* A velocity table: up to four segments, each with a slope. Returns 0-127 (0x38EC). */
static unsigned velocity_level(const uint8_t *t, unsigned vel)
{
    unsigned from = 0, base = 0, slope = t[0];
    for (unsigned k = 1; k < 10 && vel > t[k]; k += 3) {
        from = t[k];
        base = t[k + 1];
        slope = t[k + 2];
    }
    unsigned x = (vel - from) & 0xFF, shift = slope >> 4;
    unsigned steep = slope & 8 ? ((((x & 127) * 12) << shift) & 0xFFFF) >> 3 : x << shift;
    switch (slope & 7) {
    case 1:  x = steep + base; break;
    case 2:  x = x + base; break;
    case 3:  x = (x >> shift) + base; break;
    case 5:  x = base - (x >> shift); break;
    case 6:  x = base - x; break;
    case 7:  x = base - steep; break;
    default: x = base; break;
    }
    x &= 0xFF;
    if (x & 0x80)
        x = x & 0x40 ? 0 : 127;                    /* ran off the bottom, or the top */
    return x & 127;
}

/* The driver's software vibrato, a triangle wave on the pitch: set up from the
 * bank's 4-byte table (delay, rate, period, fade-in), 0x3AFA. Table values are squared. */
static void soft_lfo_start(struct snd_slot *t, const uint8_t *e)
{
    unsigned period = (e[2] * e[2]) >> 4, fade = (e[3] * e[3]) >> 6;
    t->lfo_value = 0;
    t->lfo_delay = (int16_t)((e[0] * e[0]) >> 2);
    t->lfo_rate = (int32_t)(e[1] * e[1]) << 8;
    t->lfo_period = (int16_t)period;
    t->lfo_left = (int16_t)(fade ? period : period >> 1);
    t->lfo_fade = (int16_t)(fade ? fade * 2 - 1 : 0);
    t->lfo_step = t->lfo_rate;
}

/* One pass (four timer periods) of the vibrato; returns the pitch with it added (0x1504). */
static int soft_lfo(struct snd_slot *t, int pitch)
{
    if (t->lfo_delay) {
        t->lfo_delay = (int16_t)(t->lfo_delay > 4 ? t->lfo_delay - 4 : 0);
        return pitch;
    }
    int left = t->lfo_left - 4;
    if (left >= 0) {
        t->lfo_left = (int16_t)left;
        t->lfo_value += t->lfo_step * 4;
    } else {
        /* the wave turns round inside this pass; while fading in, each half wave is steeper */
        int before = (left + 4) & 3;
        int32_t grow = 0;
        t->lfo_left = (int16_t)(left + t->lfo_period);
        if (t->lfo_fade) {
            t->lfo_fade--;
            grow = t->lfo_rate;
            t->lfo_rate = -t->lfo_rate;
        }
        t->lfo_value += t->lfo_step * before;
        t->lfo_step = -(t->lfo_step + grow);
        t->lfo_value += t->lfo_step * (4 - before);
    }
    return pitch + (int16_t)(t->lfo_value >> 16);
}

/* Sets a slot up for a layer of the note, keyed off until the whole note is ready (0x37FE). */
static void start_layer(struct snd_song *s, unsigned n, struct layer_slot *ls, unsigned ch, unsigned key,
                        unsigned vel)
{
    struct snd_slot *t = &s->slot[n];
    struct snd_channel *c = &s->chan[ch];
    const uint8_t *l = ls->layer;

    key_off(s, n);
    t->busy = t->held = true;
    t->ch = (uint8_t)ch;
    t->key = (uint8_t)key;
    t->vel = (uint8_t)vel;
    t->layer = l;
    ls->slot = (uint8_t)n;

    /* flags and sample address go in as one sum; KYONB stays clear */
    uint32_t start = be32(l + 2) + c->bank_addr;
    slot_write(s, n, 0, start >> 16 & 0x0FFF);
    slot_write(s, n, 1, start & 0xFFFF);
    slot_write(s, n, 2, be16(l + 6));
    slot_write(s, n, 3, be16(l + 8));
    slot_write(s, n, 4, be16(l + 10));
    slot_write(s, n, 5, be16(l + 12));
    slot_write(s, n, 7, be16(l + 16));
    /* byte +14 bit 7: no LFO depth until the modulation wheel asks for it */
    slot_write(s, n, 9, (l[14] & 0x80 ? be16(l + 20) & 0xFF18 : be16(l + 20)) & 0x7FFF);
    slot_write(s, n, 10, be16(l + 22));
    /* a pan from controller 10 replaces the layer's */
    t->sent = (uint8_t)(c->pan & 0xC0 ? (l[24] & 0xE0) | (c->pan & 0x1F) : l[24]);
    set_byte(s, n, 11, true, t->sent);
    set_byte(s, n, 6, true, l[14]);

    if (!(l[2] & 0x20) && !(l[23] & 7) && !(l[24] & 0xE0)) {
        /* heard only through FM: the layer's own level, whatever the velocity and volume */
        t->level_tl = false;
        set_level(s, n, ~l[15] & 0xFF);
    } else {
        const uint8_t *bank = c->bank, *tab = bank + be16(bank + 2) + l[29] * 10;
        unsigned x = velocity_level(tab, vel) + 1;
        x = ((x * (256 - l[15]) - 1) >> 8) + 1;
        t->level_tl = true;
        t->level = (uint8_t)x;
        x = ((x * c->level - 1) & 0xFFFF) >> 6;
        int v = (int)(x & 0xFF) + c->bias;
        set_level(s, n, v < 0 ? 0 : v > 255 ? 255 : (unsigned)v);
    }

    t->soft_lfo = false;
    if (l[2] & 0x40) {
        const uint8_t *bank = c->bank;
        soft_lfo_start(t, bank + be16(bank + 6) + l[31] * 4);
        t->soft_lfo = !l[14] || !s->mod_off;
    }
    /* The bend isn't in yet: the pitch pass adds it, when it differs from what
     * it last wrote for this slot. */
    slot_write(s, n, 8, pitch_reg(key, l[25], (int8_t)l[26]));
}

/* FM input: the stack position of another layer's slot, relative to this one (0x37C8).
 * Bit 7 asks for that slot's sample of this period rather than the last. */
static unsigned stack_offset(const struct layer_slot *list, unsigned count, unsigned n, unsigned which)
{
    unsigned from = n;
    for (unsigned k = 0; k < count; k++)
        if (list[k].index == (which & 0x7F))
            from = list[k].slot;
    unsigned d = (from - n) & 31;
    if (d >= 28)
        d += 32;
    if (which & 0x80)
        d += 32;
    return d & 63;
}

static void note_off(struct snd_song *s, unsigned ch, unsigned key)
{
    unsigned count = SND_SLOTS - s->q_free;
    for (unsigned i = s->q_tail; count; count--, i = (i + 1) & 31) {
        unsigned n = s->queue[i];
        struct snd_slot *t = &s->slot[n];
        if (t->ch != ch || t->key != key)
            continue;
        t->held = false;
        key_off(s, n);
        if (s->chan[ch].sustain)        /* the pedal only keeps the slot from being reused */
            continue;
        t->busy = false;
        s->q_free++;
        /* to the back of the free slots: the one freed longest ago is reused first */
        for (unsigned j = i; j != s->q_tail; j = (j - 1) & 31) {
            uint8_t swap = s->queue[j];
            s->queue[j] = s->queue[(j - 1) & 31];
            s->queue[(j - 1) & 31] = swap;
        }
        s->q_tail = (s->q_tail + 1) & 31;
    }
}

static void note_on(struct snd_song *s, unsigned ch, unsigned key, unsigned vel)
{
    struct snd_channel *c = &s->chan[ch];
    struct layer_slot list[LIST_MAX];
    unsigned count = 0;

    if (!vel) {
        note_off(s, ch, key);
        return;
    }
    if (!c->bank)
        return;
    const uint8_t *voice = c->bank + be16(c->bank + 8 + c->program * 2);
    if (voice[2] & 0x80)
        return;
    for (unsigned i = 0; i <= voice[2]; i++) {
        const uint8_t *l = voice + 4 + i * LAYER_BYTES;
        if (key < l[0] || key > l[1])
            continue;
        if (count == LIST_MAX)
            return;
        list[count].layer = l;
        list[count].index = (uint8_t)i;
        count++;
    }
    if (!count)
        return;
    c->bias = (int8_t)voice[3];

    /* Slots already playing this key on this channel are struck again; the other
     * layers take free slots, or the longest-held ones when none is free. */
    unsigned next = 0, active = SND_SLOTS - s->q_free;
    for (unsigned i = s->q_tail; active && next < count; active--, i = (i + 1) & 31) {
        unsigned n = s->queue[i];
        if (s->slot[n].ch == ch && s->slot[n].key == key)
            start_layer(s, n, &list[next++], ch, key, vel);
    }
    while (next < count) {
        if (s->q_free) {
            s->q_free--;
        } else {
            s->q_tail = (s->q_tail + 1) & 31;
            s->steals++;
        }
        unsigned n = s->queue[s->q_head];
        s->q_head = (s->q_head + 1) & 31;
        start_layer(s, n, &list[next++], ch, key, vel);
    }
    if (SND_SLOTS - s->q_free > s->slots_peak)
        s->slots_peak = (uint8_t)(SND_SLOTS - s->q_free);

    for (unsigned k = 0; k < count; k++) {
        unsigned n = list[k].slot;
        const uint8_t *l = list[k].layer;
        slot_write(s, n, 0, (s->slot[n].reg[0] & 0x07FF) | 0x0800);
        if (be16(l + 16))
            slot_write(s, n, 7, be16(l + 16) | stack_offset(list, count, n, l[27]) << 6 |
                                stack_offset(list, count, n, l[28]));
    }
    s->kyonex = true;
}

static bool set_program(struct snd_channel *c, unsigned program)
{
    if (!c->bank || 8 + program * 2 >= be16(c->bank))
        return false;
    c->program = (uint8_t)program;
    c->bend = 0;
    c->pan &= 0x7F;
    return true;
}

/* Whether every voice and table a note could reach lies inside the file. */
static bool bank_fits(const uint8_t *bank, size_t room)
{
    unsigned voices = be16(bank) < 8 ? 0 : (be16(bank) - 8u) / 2;
    if (!voices || be16(bank) > room || be16(bank + 2) + 256u * 10 > room || be16(bank + 6) + 256u * 4 > room)
        return false;
    for (unsigned v = 0; v < voices; v++) {
        unsigned at = be16(bank + 8 + v * 2);
        if (at + 4u > room || at + 4u + ((bank[at + 2] & 0x7F) + 1u) * LAYER_BYTES > room)
            return false;
    }
    return true;
}

static void set_bank(struct snd_song *s, struct snd_channel *c, unsigned id)
{
    const struct snd_banks *b = s->banks;
    const uint8_t *bank = b->bank[id & 15] ? ram(b, b->bank[id & 15], 8) : NULL;
    if (!bank || !bank_fits(bank, b->snd_size - (size_t)(bank - b->snd)))
        return;
    c->bank = bank;
    c->bank_addr = b->bank[id & 15];
    c->volume = c->expression = c->level = 128;
    set_program(c, 0);
}

/* Controller 7 or 11: the channel's level, and every slot of the channel follows (0x326C). */
static void set_volume(struct snd_song *s, unsigned ch)
{
    struct snd_channel *c = &s->chan[ch];
    c->level = (uint8_t)(((c->volume * c->expression - 1) >> 7) + 1);
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        struct snd_slot *t = &s->slot[n];
        if (t->ch == ch && t->level_tl && t->layer) {
            unsigned loud = t->loud;                /* the driver doesn't note this one down */
            set_level(s, n, ((t->level * c->level - 1) & 0xFFFF) >> 6);
            t->loud = (uint8_t)loud;
        }
    }
}

/* A byte of the driver's 64-byte work area for each slot (from 0x8000 in sound RAM),
 * rebuilt from what the player keeps of it. */
static unsigned work_byte(const struct snd_song *s, unsigned at)
{
    const struct snd_slot *t = &s->slot[at >> 6 & 31];
    uint32_t layer = t->layer ? (uint32_t)(t->layer - s->banks->snd) + SND_RAM_SND : 0;
    unsigned i = at & 63;
    if (at >= SND_SLOTS * 64)
        return 0;
    switch (i) {
    case 0:  return t->soft_lfo ? 0x20 : 0;
    case 1:  return t->ch;
    case 2:  return t->key;
    case 3:  return t->vel;
    case 4:  return t->sent;
    case 5:  return (t->level_tl ? 1 : 0) | (t->busy ? 2 : 0) | (t->held ? 8 : 0);
    case 24: case 25: return (uint16_t)t->lfo_delay >> (25 - i) * 8 & 0xFF;
    case 26: case 27: return (uint16_t)t->lfo_period >> (27 - i) * 8 & 0xFF;
    case 28: case 29: return (uint16_t)t->lfo_left >> (29 - i) * 8 & 0xFF;
    case 30: case 31: return (uint16_t)t->lfo_fade >> (31 - i) * 8 & 0xFF;
    case 54: return t->level;
    case 56: case 57: return (uint16_t)t->pitch_seen >> (57 - i) * 8 & 0xFF;
    case 59: return t->loud;
    default: break;
    }
    if (i >= 8 && i < 24) {
        uint32_t v = i < 12 ? layer : i < 16 ? (uint32_t)t->lfo_value : i < 20 ? (uint32_t)t->lfo_rate : (uint32_t)t->lfo_step;
        return v >> (3 - (i & 3)) * 8 & 0xFF;
    }
    return 0;
}

/* Controller 10 for the notes already sounding: the driver's own loop (0x3360), bugs
 * and all, because the Saturn sounds like this.
 * - It compares each slot's sequence block with the channel's own, so only channel
 *   0's notes are ever re-panned.
 * - It halves its slot offset to reach the SCSP register, tests "leave this slot
 *   alone" with the halved offset (so on the wrong byte: for an odd slot, the top
 *   byte of a slot's vibrato step), and when the test fails carries on from the
 *   halved offset. From there it is out of step with the slots: the rest of
 *   channel 0's notes keep their old pan, and whatever it matches gets the pan
 *   written into the wrong register byte (on the reference, RUBB: the high byte
 *   of slot 2's loop end, cutting that sample's loop short).
 * It takes a pan on channel 0 while that vibrato step is negative; MAG and RUBB
 * are the stages with vibrato. */
static void pan_sounding(struct snd_song *s, unsigned ch, unsigned pan)
{
    unsigned at = 0;
    for (unsigned i = 0; i < SND_SLOTS && !(at & 1); i++, at += 64) {
        if (work_byte(s, at + 1) != ch || (work_byte(s, at + 6) << 8 | work_byte(s, at + 7)) != ch * 32)
            continue;
        at >>= 1;
        if (work_byte(s, at + 0x34) & 0x80)
            continue;
        unsigned reg = at + 0x16, n = reg >> 5, r = (reg & 31) >> 1;     /* a byte of the SCSP's slot registers */
        if (n < SND_SLOTS && r < 12) {
            unsigned old = s->slot[n].reg[r] >> (reg & 1 ? 0 : 8) & 0xFF;
            set_byte(s, n, r, !(reg & 1), (old & 0xE0) | pan);
        }
        at <<= 1;
    }
}

static void controller(struct snd_song *s, unsigned ch, unsigned ctl, unsigned val)
{
    struct snd_channel *c = &s->chan[ch];
    switch (ctl) {
    case 1:
        /* Modulation wheel: the hardware LFO's depth, and the software vibrato, of
         * the layers that have byte +14 set (0x311A). */
        s->mod_off = val < 64;
        for (unsigned n = 0; n < SND_SLOTS; n++) {
            struct snd_slot *t = &s->slot[n];
            if (!t->layer || t->ch != ch || !t->layer[14])
                continue;
            if (t->layer[2] & 0x40)
                t->soft_lfo = !s->mod_off;
            set_byte(s, n, 9, false, val < 64 ? t->layer[21] & 0x18 : t->layer[21]);
        }
        break;
    case 7:
        c->volume = (uint8_t)(val + 1);
        set_volume(s, ch);
        break;
    case 10: {
        unsigned pan = val >> 2;
        pan = pan >= 16 ? pan - 16 : 31 - pan;
        c->pan = (uint8_t)(0x80 | pan);
        pan_sounding(s, ch, pan);
        break;
    }
    case 11:
        c->expression = (uint8_t)(val + 1);
        set_volume(s, ch);
        break;
    case 32:
        set_bank(s, c, val);
        break;
    case 64: {
        c->sustain = val & 0x40;
        /* the notes released under the pedal give their slots back (0x339E) */
        unsigned count = c->sustain ? 0 : SND_SLOTS - s->q_free;
        for (unsigned i = s->q_tail; count; count--, i = (i + 1) & 31) {
            const struct snd_slot *t = &s->slot[s->queue[i]];
            if (t->ch == ch && t->busy && !t->held)
                note_off(s, ch, t->key);
        }
        break;
    }
    default:
        break;
    }
}

/* Pitch bend, scaled by the voice's bend range into 8.8 semitones (0x353C). */
static void set_bend(struct snd_channel *c, unsigned val)
{
    if (!c->bank)
        return;
    int v = (int)(val << 7) - 8192;
    unsigned range = c->bank[be16(c->bank + 8 + c->program * 2)] & 15;
    /* x/32 per semitone, by shifts: 13 comes out as 24, and 14 and 15 are not handled */
    static const uint8_t shift[14] = { 0, 5, 4, 4, 3, 3, 3, 3, 2, 2, 2, 2, 2, 1 };
    static const uint8_t eighths[14] = { 0, 8, 8, 12, 8, 10, 12, 14, 8, 9, 10, 11, 12, 12 };
    if (range > 13)
        range = 12;
    v >>= shift[range];
    switch (eighths[range]) {
    case 0:  v = 0; break;
    case 9:  v += v >> 3; break;
    case 10: v += v >> 2; break;
    case 11: v += (v >> 2) + (v >> 3); break;
    case 12: v += v >> 1; break;
    case 14: v += (v >> 1) + (v >> 2); break;
    default: break;
    }
    c->bend = (int16_t)v;
}

/* The driver's main loop, every timer A period: bend and vibrato reach the pitch
 * register of 8 slots a pass, for notes still held (0x140E). */
static void pitch_pass(struct snd_song *s)
{
    unsigned first = s->group * 8;
    s->group = (s->group + 1) & 3;
    for (unsigned n = first; n < first + 8; n++) {
        struct snd_slot *t = &s->slot[n];
        if (!t->held || !t->layer)
            continue;
        int pitch = s->chan[t->ch].bend;
        if (t->soft_lfo)
            pitch = soft_lfo(t, pitch);
        if ((int16_t)pitch == t->pitch_seen)
            continue;
        t->pitch_seen = (int16_t)pitch;
        slot_write(s, n, 8, pitch_reg(t->key, t->layer[25], (int16_t)pitch + (int8_t)t->layer[26]));
    }
}

/* ---- sequencer (SDDRVS.TSK 0x4C8E-0x5E40) ------------------------------------ */

/* The track of a part: its sequence bank holds one song. */
static const uint8_t *part_track(const struct snd_part *p, const uint8_t **end)
{
    if (p->size < 6 || be16(p->seq) < 1)
        return NULL;
    uint32_t song = be32(p->seq + 2);
    if (song > p->size || p->size - song < 8)
        return NULL;
    uint32_t track = be16(p->seq + song + 4);
    if (track < 8 || track >= p->size - song)
        return NULL;
    *end = p->seq + p->size;
    return p->seq + song + track;
}

/* The loop mark, for the music: the playlist says which part comes next, and
 * that part is entered just after its own first loop mark (0x5C80). */
static void next_part(struct snd_song *s)
{
    for (int c = 0; c < 16; c++)
        s->chan[c].pan &= 0x7F;
    for (unsigned guard = 0; guard < 256; guard++) {
        unsigned e = s->playlist[s->list_pos++ & 63];
        if (e == 0xFF)
            return;                             /* play on */
        if (e == 0x80) {
            s->list_pos = s->playlist[s->list_pos & 63];
        } else if (e > 0x80) {                  /* repeat count */
            if (!s->list_repeat)
                s->list_repeat = e & 0x7F;
            if (--s->list_repeat)
                s->list_pos = s->playlist[s->list_pos & 63];
            else
                s->list_pos++;
        } else {
            const uint8_t *end, *p = e < s->parts ? part_track(&s->part[e], &end) : NULL;
            if (!p) {
                s->ended = true;
                return;
            }
            while (p < end && *p != 0x82)
                p += (*p & 0xF0) == 0xB0 ? 4 : (*p & 0xF0) == 0xC0 ? 3 : 1;
            s->cur = e;
            s->pos = p + 2;
            return;
        }
    }
    s->ended = true;
}

/* Reads up to the next event that has to wait its turn, leaving it pending;
 * returns the ticks to wait. Sets ended at the end of the track (0x5A8A). */
static uint32_t fetch(struct snd_song *s)
{
    uint32_t delta = 0, gate = 0;
    s->pending.on = false;
    for (;;) {
        const uint8_t *end, *track = part_track(&s->part[s->cur], &end), *e = s->pos;
        unsigned st, size;
        if (!track || e >= end)
            break;
        st = e[0];
        size = st < 0x80 ? 5 : st >= 0xC0 && st < 0xF0 ? 3 : st >= 0xA0 && st < 0xC0 ? 4 : st == 0x81 ? 4 : st == 0x82 ? 2 : 1;
        if ((size_t)(end - e) < size)
            break;
        s->pos = e + size;
        if (st == 0x81) {                       /* play `count` events from elsewhere in the track */
            s->call_left = e[3];
            s->call_return = s->pos;
            s->pos = track + be16(e + 1);
            continue;
        }
        if (st == 0x82) {
            delta += e[1];
            next_part(s);
            if (s->ended)
                break;
            continue;
        }
        if (st >= 0x88 && st <= 0x8B) {         /* longer gate for the next note */
            static const uint16_t more[4] = { 0x200, 0x800, 0x1000, 0x2000 };
            gate += more[st - 0x88];
            continue;
        }
        if (st >= 0x8C && st <= 0x8F) {         /* rest */
            static const uint16_t rest[4] = { 0x100, 0x200, 0x800, 0x1000 };
            delta += rest[st - 0x8C];
            continue;
        }
        if (st >= 0x80 && st < 0xA0)            /* 0x83 ends the track; the rest the driver rejects */
            break;
        if (st >= 0xF0)
            break;
        if (st < 0x80) {
            /* status bits 5 and 6 are bit 8 of the delta and of the gate; bit 4
             * makes it a channel past the 16th, which the driver drops */
            gate += (st & 0x40u) << 2 | e[3];
            delta += (st & 0x20u) << 3 | e[4];
            s->pending.status = st & 0x10 ? 0 : 0x90;
            s->pending.ch = st & 15;
            s->pending.a = e[1];
            s->pending.b = e[2];
        } else {
            /* bit 7 of the first data byte likewise marks an event the driver drops */
            delta += st < 0xC0 ? e[3] : e[2];
            s->pending.status = e[1] & 0x80 ? 0 : st & 0xF0;
            s->pending.ch = st & 15;
            s->pending.a = e[1];
            s->pending.b = st < 0xC0 ? e[2] : 0;
        }
        s->pending.on = true;
        s->pending.gate = gate;
        if (s->call_left && --s->call_left == 0)
            s->pos = s->call_return;
        return delta;
    }
    s->ended = true;
    return delta;
}

/* The driver's main loop taking the events the sequencer queued (0x2DAE). */
static void act(struct snd_song *s)
{
    for (unsigned i = 0; i < s->queue_len; i++) {
        unsigned ch = s->queued[i].ch, a = s->queued[i].a, b = s->queued[i].b;
        switch (s->queued[i].status) {
        case 0x80: note_off(s, ch, a); break;
        case 0x90: note_on(s, ch, a, b); break;
        case 0xB0: controller(s, ch, a, b & 0x7F); break;
        case 0xC0: set_program(&s->chan[ch], a); break;
        case 0xE0: set_bend(&s->chan[ch], a & 0x7F); break;
        default: break;
        }
    }
    s->queue_len = 0;
}

static void queue_event(struct snd_song *s, unsigned status, unsigned ch, unsigned a, unsigned b)
{
    if (s->queue_len == sizeof s->queued / sizeof s->queued[0])
        act(s);
    s->queued[s->queue_len].status = (uint8_t)status;
    s->queued[s->queue_len].ch = (uint8_t)ch;
    s->queued[s->queue_len].a = (uint8_t)a;
    s->queued[s->queue_len++].b = (uint8_t)b;
}

static void dispatch(struct snd_song *s)
{
    if (!s->pending.on)
        return;
    s->pending.on = false;
    queue_event(s, s->pending.status, s->pending.ch, s->pending.a, s->pending.b);
    if (s->pending.status != 0x90)
        return;
    /* the note off waits out the gate from the note's own time, not this period's */
    for (unsigned i = 0; i < 32; i++) {
        struct snd_note_off *o = &s->off[i];
        if (o->on)
            continue;
        o->on = true;
        o->ch = s->pending.ch;
        o->key = s->pending.a;
        o->left = (int32_t)(s->pending.gate << 8) + s->wait;
        s->held++;
        break;
    }
}

/* The driver's timer B interrupt: note offs that are due, then the track. It only
 * queues the events; the main loop acts on them once it returns. A loop mark is
 * dealt with as it is read, though, one event ahead: the pans it forgets include
 * none of this step's, so a pan set just before the mark outlives it. */
static void sequencer(struct snd_song *s)
{
    for (unsigned i = 0; i < 32; i++) {
        struct snd_note_off *o = &s->off[i];
        if (!o->on)
            continue;
        o->left -= (int32_t)s->rate;
        if (o->left > 0)
            continue;
        o->on = false;
        s->held--;
        queue_event(s, 0x80, o->ch, o->key, 0);
    }
    if (!s->ended) {
        s->wait -= (int32_t)s->rate;
        while (s->wait <= 0 && !s->ended) {
            dispatch(s);
            s->wait += (int32_t)(fetch(s) << 8);
        }
    }
    act(s);
}

bool snd_song_start(struct snd_song *s, const struct snd_banks *banks, const struct snd_part *parts,
                    unsigned nparts, const uint8_t *playlist)
{
    if (!tables_ready)
        snd_driver(NULL, 0);
    memset(s, 0, sizeof *s);
    if (!nparts || nparts > SND_PARTS)
        return false;
    s->banks = banks;
    s->parts = nparts;
    for (unsigned i = 0; i < nparts; i++) {
        const uint8_t *end;
        s->part[i] = parts[i];
        if (!part_track(&parts[i], &end))
            return false;
    }
    memset(s->playlist, 0xFF, sizeof s->playlist);
    for (unsigned i = 0; i < sizeof s->playlist - 1 && playlist[i] != 0xFF; i++)
        s->playlist[i] = playlist[i];
    if (s->playlist[0] >= nparts)
        return false;

    /* The tempo is read once, from the first part (the driver never gets to the
     * later tempo events of a playlist; every part has the same one). */
    const uint8_t *end, *h;
    s->cur = s->playlist[0];
    s->pos = part_track(&s->part[s->cur], &end);
    h = s->part[s->cur].seq + be32(s->part[s->cur].seq + 2);
    unsigned ppqn = be16(h);
    uint32_t mpqn = be16(h + 2) ? be32(h + 12) : 0;
    if (ppqn < 24 || ppqn > 960 || mpqn < 200000 || mpqn > 1500000)
        return false;
    s->rate = 512000 / (mpqn / ppqn);

    for (unsigned i = 0; i < SND_SLOTS; i++) {
        s->queue[i] = (uint8_t)((i & 3) * 8 + i / 4);
        s->slot[i].eg_phase = EG_RELEASE;
        s->slot[i].eg_level = 0x3FF;
        s->slot[i].lfo_time = 1;
        slot_write(s, i, 5, 0x001F);    /* as the driver leaves idle slots */
        slot_write(s, i, 6, 0x00FF);
    }
    s->q_free = SND_SLOTS;
    s->lfsr = 1;
    s->timer_seq = TIMER_SEQ;
    s->timer_pitch = TIMER_PITCH;
    for (int c = 0; c < 16; c++)
        set_bank(s, &s->chan[c], 0);

    /* Effect and mixer, as the game sets them when the stage loads: DSP program 0,
     * and the first mixer table of bank 0 for the level and pan of its outputs. */
    dsp_load(s);
    const uint8_t *bank = s->chan[0].bank;
    if (bank && be16(bank) + 18u <= be16(bank + 2) && ram(banks, s->chan[0].bank_addr, be16(bank) + 18u))
        for (unsigned n = 0; n < 16; n++)
            set_byte(s, n, 11, false, bank[be16(bank) + n]);

    s->wait = (int32_t)(fetch(s) << 8);
    return true;
}

void snd_render(struct snd_song *s, int16_t *out, unsigned frames)
{
    for (; frames; frames--, out += 2) {
        if (--s->timer_seq == 0) {
            s->timer_seq = TIMER_SEQ;
            sequencer(s);
        }
        if (--s->timer_pitch == 0) {
            s->timer_pitch = TIMER_PITCH;
            pitch_pass(s);
        }
        sample(s, out);
    }
}
