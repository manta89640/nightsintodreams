/* Measures the fast renderer (port/common/snd_fast.c) against the exact player
 * (port/common/snd.c) on one song; tests/test_snd_fast.py runs it and holds the
 * numbers to its limits.
 *   fast SND SEQ SDDRVS.TSK seconds rate playlist offset... [--cmd T:OP,CTL,BANK,SONG]...
 * --cmd: a sound effect command (as tools/snd_render.c takes them) for both, at the
 * end of the sequencer period sample T falls in.
 * Prints one "name value..." line per measurement:
 *   state    the two side by side, compared at the end of every sequencer period:
 *            slot registers, envelopes and LFOs that differ, and the largest
 *            envelope difference
 *   at44     the fast renderer at the exact player's rate, sample against sample
 *            (it plays everything one sample late):
 *            how far below the signal the difference is (dB), for the mix with and
 *            without the effect and for each channel alone
 *   level    at `rate`: level in 100 ms windows that aren't all but silent, fast - exact
 *            (dB): median, 5th and 95th percentile, largest, windows where only one
 *            sounds, windows
 *   bands    at `rate`: level below 500 Hz, from there to 4 kHz and from there to
 *            12 kHz, fast - exact (dB)
 *   below8k  at `rate`, resampled to the exact player's: the difference below 8 kHz
 *            against the signal (dB), and the lag in samples that matches best
 *   effect   what the effect adds to the mix's level: exact, fast (dB)
 * With commands, the sound effects alone are measured too, as "effects".
 *
 * --fm-half, --effect-half: the fast renderer (and the hybrid) work FM out at
 * half rate, run the effect at half the output rate.
 * --only-hybrid: the hybrid's lines and nothing else.
 * --hw N [--hw-nosend]: also the hybrid the DSi plays: the fast renderer at the DS mixer's rate
 * handing its ordinary voices to N hardware channels (snd_hw.h), whose events are
 * played here as the DS's channels play them (no interpolation, a channel's
 * sample held until its timer next runs out). Its lines start "hybrid": the same
 * measures against the exact player, "hybrid vsfast" against the fast renderer at
 * the same rate, and "hybrid voices": notes started on a channel, of them on a
 * channel taken from another voice, those moved to the mix or let go, notes left
 * to the mix, events a second, events lost, samples and their bytes, and the
 * ordinary voices a block the renderer still mixed itself, and sends it made.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/snd.c"
#include "common/snd_fast.c"
#include "common/snd_hw.c"

static unsigned char *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc(*size);
    if (buf && fread(buf, 1, *size, f) != *size) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    return buf;
}

static struct snd_banks banks;
static struct snd_part parts[SND_PARTS];
static unsigned nparts;
static uint8_t playlist[64];
static struct snd_song exact;
static struct snd_fast fast;
static int16_t *words;
static struct { unsigned long at; unsigned op, ctl, bank, song; } cmd[1024];
static unsigned ncmd;
static bool fm_half;           /* --fm-half */
static bool effect_half;       /* --effect-half */
static bool only_hybrid;       /* --only-hybrid */

/* The commands due by `sample`, which is the end of a sequencer period; from *next on. */
static void commands(struct snd_song *s, unsigned *next, uint32_t sample)
{
    for (; *next < ncmd && cmd[*next].at <= sample; ++*next) {
        if (cmd[*next].op == 1)
            snd_effect_start(s, cmd[*next].ctl, cmd[*next].bank, cmd[*next].song);
        else
            snd_effect_stop(s, cmd[*next].ctl);
    }
}

/* mute: music channels left out; bit 16: the music, all of it; bit 17: the effects */
static int16_t *render_exact(unsigned frames, unsigned mute, bool dry)
{
    int16_t *out = malloc(frames * 2 * sizeof *out);
    unsigned next = 0;
    if (!out || !snd_song_start(&exact, &banks, parts, nparts, playlist))
        exit(2);
    exact.mute = (uint16_t)mute;
    exact.mute_seq = (uint8_t)((mute >> 16 & 1) | (mute >> 17 & 1 ? 0xFE : 0));
    exact.no_effect = dry;
    for (unsigned i = 0; i < frames; i++) {
        if (exact.sample % SND_TIMER_SEQ == SND_TIMER_SEQ - 1)
            commands(&exact, &next, exact.sample);
        snd_render(&exact, out + i * 2, 1);
    }
    return out;
}

/* Block by block, for the commands to come between them as in the exact player. */
static int16_t *render_fast(unsigned frames, unsigned rate, unsigned mute, bool dry)
{
    int16_t *out = malloc((frames + SND_FAST_FRAMES) * 2 * sizeof *out);
    unsigned next = 0, done = 0;
    if (!out || !snd_fast_start(&fast, &banks, parts, nparts, playlist, rate, words))
        exit(2);
    fast.song.mute = (uint16_t)mute;
    fast.song.mute_seq = (uint8_t)((mute >> 16 & 1) | (mute >> 17 & 1 ? 0xFE : 0));
    fast.song.no_effect = dry;
    fast.fm_half = fm_half;
    if (effect_half)
        snd_fast_effect_half(&fast);
    while (done < frames) {
        commands(&fast.song, &next, fast.song.sample);
        done += block(&fast, out + done * 2);
    }
    return out;
}

/* ---- the DS's sound channels, as the hybrid's events drive them ---- */

#define DS_MIXER_RATE 32728     /* the DS's mixer: SND_HW_CLOCK / 512 */

struct ds_channel {
    const struct snd_hw_sample *sample;
    uint32_t pos;               /* samples into the sample, 20.12 */
    uint16_t volume, timer;
    uint8_t pan;
    bool on;
};

static unsigned hw_channels;
static bool hw_sends = true;
static struct snd_hw hw;

/* Frames [from, to) of the channels into out (stereo, the hybrid's half level). */
static void ds_play(struct ds_channel *ch, uint32_t from, uint32_t to, int32_t *out)
{
    for (uint32_t frame = from; frame < to; frame++, out += 2) {
        struct snd_hw_event e;
        while (snd_hw_next(&hw, frame, &e)) {
            struct ds_channel *c = &ch[e.ch];
            if (e.op == SND_HW_START) {
                *c = (struct ds_channel){ e.sample, 0, e.volume, e.timer, e.pan, true };
            } else if (e.op == SND_HW_LEVEL) {
                c->volume = e.volume;
                c->pan = e.pan;
            } else if (e.op == SND_HW_RATE) {
                c->timer = e.timer;
            } else {
                c->on = false;
            }
        }
        int64_t l = 0, r = 0;
        for (unsigned k = 0; k < SND_HW_CHANNELS; k++) {
            struct ds_channel *c = &ch[k];
            if (!c->on)
                continue;
            const struct snd_hw_sample *smp = c->sample;
            uint32_t per = smp->pcm16 ? 2 : 4, total = smp->words * per, idx = c->pos >> 12;
            if (idx >= total) {
                if (!smp->loop) {
                    c->on = false;
                    continue;
                }
                c->pos -= (smp->words - smp->loop_words) * per << 12;
                idx = c->pos >> 12;
            }
            int v = smp->pcm16 ? ((const int16_t *)smp->data)[idx] : ((const int8_t *)smp->data)[idx] * 256;
            l += (int64_t)v * c->volume * (128 - c->pan);
            r += (int64_t)v * c->volume * c->pan;
            c->pos += (512u << 12) / c->timer;
        }
        out[0] += (int32_t)(l / (SND_HW_VOLUME * 128));
        out[1] += (int32_t)(r / (SND_HW_VOLUME * 128));
    }
}

/* The hybrid at the DS mixer's rate, brought to the fast renderer's full level. */
static int16_t *render_hybrid(unsigned frames, unsigned mute, bool dry)
{
    static const uint8_t numbers[SND_HW_CHANNELS] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    static struct ds_channel ch[SND_HW_CHANNELS];
    int16_t *out = malloc((frames + SND_FAST_FRAMES) * 2 * sizeof *out);
    int32_t *voices = calloc((frames + SND_FAST_FRAMES) * 2, sizeof *voices);
    unsigned next = 0, done = 0;
    if (!out || !voices || !snd_fast_start(&fast, &banks, parts, nparts, playlist, DS_MIXER_RATE, words))
        exit(2);
    snd_hw_free(&hw);
    if (!snd_hw_init(&hw, &banks, words, numbers, hw_channels))
        exit(2);
    memset(ch, 0, sizeof ch);
    hw.sends = hw_sends;
    fast.hw = &hw;
    fast.fm_half = fm_half;
    if (effect_half)
        snd_fast_effect_half(&fast);
    fast.song.mute = (uint16_t)mute;
    fast.song.mute_seq = (uint8_t)((mute >> 16 & 1) | (mute >> 17 & 1 ? 0xFE : 0));
    fast.song.no_effect = dry;
    while (done < frames) {
        commands(&fast.song, &next, fast.song.sample);
        unsigned made = block(&fast, out + done * 2);
        ds_play(ch, done, done + made, voices + done * 2);
        done += made;
    }
    for (unsigned i = 0; i < done * 2; i++) {
        int32_t v = out[i] + voices[i] * 2;
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    free(voices);
    return out;
}

static double db(double power_ratio)
{
    return power_ratio > 0 ? 10 * log10(power_ratio) : -99;
}

static double power(const int16_t *a, unsigned frames)
{
    double sum = 0;
    for (unsigned i = 0; i < frames * 2; i++)
        sum += (double)a[i] * a[i];
    return sum / (frames * 2.0);
}

/* How far below a the difference between a and b lies, in dB. b is the fast
 * renderer's, which plays everything one sample late. */
static double above_difference(const int16_t *a, const int16_t *b, unsigned frames)
{
    double signal = 0, diff = 0;
    for (unsigned i = 0; i + 2 < frames * 2; i++) {
        signal += (double)a[i] * a[i];
        diff += (double)(a[i] - b[i + 2]) * (a[i] - b[i + 2]);
    }
    return signal ? db(signal / (diff ? diff : 1e-9)) : 0;
}

static int by_value(const void *a, const void *b)
{
    double d = *(const double *)a - *(const double *)b;
    return d < 0 ? -1 : d > 0;
}

/* Level in 100 ms windows, b - a in dB where both sound. */
static void levels(const char *name, const int16_t *a, unsigned rate_a, const int16_t *b, unsigned rate_b, double seconds)
{
    unsigned windows = (unsigned)(seconds * 10), count = 0, only_one = 0;
    double *d = malloc((windows + 1) * sizeof *d), worst = 0;
    for (unsigned w = 0; w < windows; w++) {
        /* the same stretch of time in both, to the frame */
        size_t a0 = (size_t)w * rate_a / 10, a1 = (size_t)(w + 1) * rate_a / 10;
        size_t b0 = (size_t)w * rate_b / 10, b1 = (size_t)(w + 1) * rate_b / 10;
        double pa = sqrt(power(a + a0 * 2, (unsigned)(a1 - a0))), pb = sqrt(power(b + b0 * 2, (unsigned)(b1 - b0)));
        /* a window 60 dB below full scale says nothing; one is silent in one of the two if
         * it is twice that in the other */
        if (pa > 33 && pb > 33)
            d[count++] = 2 * db(pb / pa);
        else if ((pa > 66) != (pb > 66))
            only_one++;
    }
    qsort(d, count, sizeof *d, by_value);
    for (unsigned i = 0; i < count; i++)
        if (fabs(d[i]) > worst)
            worst = fabs(d[i]);
    if (count)
        printf("%s %.2f %.2f %.2f %.2f %u %u\n", name, d[count / 2], d[count / 20], d[count - 1 - count / 20], worst,
               only_one, windows);
    else
        printf("%s 0 0 0 0 %u %u\n", name, only_one, windows);
    free(d);
}

/* To the exact player's rate, by a windowed sinc (its phase to 1/1024 frame). */
static double *resample(const int16_t *a, unsigned frames, unsigned rate, unsigned out_frames)
{
    enum { HALF = 24, PHASES = 1024 };
    static double table[PHASES + 1][2 * HALF];
    double *out = calloc(out_frames * 2, sizeof *out);
    if (rate == SND_RATE) {
        for (unsigned i = 0; i < out_frames * 2 && i < frames * 2; i++)
            out[i] = a[i];
        return out;
    }
    for (unsigned p = 0; p <= PHASES; p++)
        for (int k = 0; k < 2 * HALF; k++) {
            double x = (double)p / PHASES - (k - HALF + 1);
            table[p][k] = fabs(x) < 1e-9 ? 1 : sin(M_PI * x) / (M_PI * x) * (0.5 + 0.5 * cos(M_PI * x / HALF));
        }
    for (unsigned n = 0; n < out_frames; n++) {
        double at = (double)n * rate / SND_RATE;
        long whole = (long)floor(at), first = whole - HALF + 1;
        const double *h = table[(unsigned)((at - whole) * PHASES + 0.5)];
        if (first < 0 || first + 2 * HALF > (long)frames)
            continue;
        const int16_t *in = a + first * 2;
        double l = 0, r = 0;
        for (int k = 0; k < 2 * HALF; k++) {
            l += h[k] * in[k * 2];
            r += h[k] * in[k * 2 + 1];
        }
        out[n * 2] = l;
        out[n * 2 + 1] = r;
    }
    return out;
}

/* Fourth-order low-pass, in place. */
static void low_pass(double *a, unsigned frames, double hz)
{
    for (unsigned pass = 0; pass < 2; pass++) {
        double q = pass ? 1.3066 : 0.5412, w = 2 * M_PI * hz / SND_RATE, alpha = sin(w) / (2 * q);
        double b0 = (1 - cos(w)) / 2 / (1 + alpha), b1 = (1 - cos(w)) / (1 + alpha);
        double a1 = -2 * cos(w) / (1 + alpha), a2 = (1 - alpha) / (1 + alpha);
        for (unsigned ch = 0; ch < 2; ch++) {
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for (unsigned i = ch; i < frames * 2; i += 2) {
                double x = a[i], y = b0 * x + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2;
                x2 = x1;
                x1 = x;
                y2 = y1;
                y1 = y;
                a[i] = y;
            }
        }
    }
}

/* Power below 500 Hz, from there to 4 kHz, and from there to 12 kHz, of sound
 * at the exact player's rate. Leaves it low-passed. */
static void bands(double *a, unsigned frames, double out[3])
{
    static const double edge[3] = { 12000, 4000, 500 };
    double below[3];
    for (unsigned k = 0; k < 3; k++) {
        low_pass(a, frames, edge[k]);
        below[k] = 0;
        for (unsigned i = 0; i < frames * 2; i++)
            below[k] += a[i] * a[i];
        below[k] /= frames * 2.0;
    }
    /* the bands hardly overlap, so their powers are the differences */
    out[0] = below[2];
    out[1] = below[1] - below[2];
    out[2] = below[0] - below[1];
}

static void compare_bands(const char *name, const int16_t *a, unsigned frames, const int16_t *b, unsigned b_frames,
                          unsigned rate)
{
    double *x = resample(a, frames, SND_RATE, frames), *y = resample(b, b_frames, rate, frames), pa[3], pb[3];
    bands(x, frames, pa);
    bands(y, frames, pb);
    /* a band with next to nothing in it says nothing: shown as 0 */
    double all = pa[0] + pa[1] + pa[2], d[3];
    for (unsigned k = 0; k < 3; k++)
        d[k] = pa[k] > all / 1000 ? db(pb[k] / pa[k]) : 0;
    printf("%s %.2f %.2f %.2f\n", name, d[0], d[1], d[2]);
    free(x);
    free(y);
}

/* The two side by side, a sequencer period at a time. */
static void compare_state(unsigned frames, unsigned rate)
{
    unsigned long periods = 0, registers = 0, envelopes = 0, lfos = 0, keys = 0;
    unsigned worst = 0;
    int16_t one[2], sink[SND_FAST_FRAMES * 2];
    if (!snd_song_start(&exact, &banks, parts, nparts, playlist) ||
        !snd_fast_start(&fast, &banks, parts, nparts, playlist, rate, words))
        exit(2);
    unsigned next = 0, next_exact = 0;
    while (fast.song.sample < frames) {
        commands(&fast.song, &next, fast.song.sample);
        commands(&exact, &next_exact, exact.sample);
        block(&fast, sink);
        while (exact.sample < fast.song.sample)
            snd_render(&exact, one, 1);
        periods++;
        for (unsigned n = 0; n < SND_SLOTS; n++) {
            const struct snd_slot *a = &exact.slot[n], *b = &fast.song.slot[n];
            unsigned d = a->eg_level > b->eg_level ? a->eg_level - b->eg_level : b->eg_level - a->eg_level;
            registers += memcmp(a->reg, b->reg, sizeof a->reg) != 0;
            envelopes += d || a->eg_phase != b->eg_phase;
            lfos += a->lfo_count != b->lfo_count || a->lfo_time != b->lfo_time;
            keys += a->kyonb != b->kyonb || a->busy != b->busy || a->held != b->held;
            if (d > worst)
                worst = d;
        }
    }
    printf("state %lu %lu %lu %lu %lu %u\n", periods * SND_SLOTS, registers, envelopes, lfos, keys, worst);
}

/* The difference below 8 kHz against the signal, once the fast renderer's sound
 * is at the exact player's rate and moved by the lag that matches best. */
static void compare_below_8k(const char *name, const int16_t *a, unsigned frames, const int16_t *b, unsigned b_frames,
                             unsigned rate)
{
    double *ref = resample(a, frames, SND_RATE, frames), *up = resample(b, b_frames, rate, frames);
    low_pass(up, frames, 8000);
    low_pass(ref, frames, 8000);
    double best = -1e9;
    int best_lag = 0;
    for (int lag = -6; lag <= 6; lag++) {
        double signal = 0, diff = 0;
        for (unsigned i = 64; i + 64 < frames; i++)
            for (unsigned ch = 0; ch < 2; ch++) {
                double x = ref[i * 2 + ch], y = up[(i + lag) * 2 + ch];
                signal += x * x;
                diff += (x - y) * (x - y);
            }
        if (signal && db(signal / (diff ? diff : 1e-9)) > best) {
            best = db(signal / (diff ? diff : 1e-9));
            best_lag = lag;
        }
    }
    printf("%s %.1f %d\n", name, best, best_lag);
    free(ref);
    free(up);
}

int main(int argc, char **argv)
{
    size_t snd_size, seq_size, drv_size;
    if (argc < 8) {
        fprintf(stderr, "usage: fast SND SEQ SDDRVS.TSK seconds rate playlist offset...\n");
        return 2;
    }
    unsigned char *snd = slurp(argv[1], &snd_size), *seq = slurp(argv[2], &seq_size), *drv = slurp(argv[3], &drv_size);
    double seconds = atof(argv[4]);
    unsigned rate = (unsigned)atoi(argv[5]);
    if (!snd || !seq || !drv) {
        fprintf(stderr, "fast: cannot read input\n");
        return 2;
    }
    snd_driver(drv, drv_size);
    unsigned n = 0;
    for (const char *p = argv[6]; *p && n < sizeof playlist - 1;) {
        char *e;
        playlist[n++] = (uint8_t)strtoul(p, &e, 0);
        p = *e ? e + 1 : e;
    }
    playlist[n] = 0xFF;
    for (int i = 7; i < argc; i++) {
        if (!strcmp(argv[i], "--only-hybrid")) {
            only_hybrid = true;
            continue;
        }
        if (!strcmp(argv[i], "--effect-half")) {
            effect_half = true;
            continue;
        }
        if (!strcmp(argv[i], "--fm-half")) {
            fm_half = true;
            continue;
        }
        if (!strcmp(argv[i], "--hw-nosend")) {
            hw_sends = false;
            continue;
        }
        if (!strcmp(argv[i], "--hw") && i + 1 < argc) {
            hw_channels = (unsigned)atoi(argv[++i]);
            continue;
        }
        if (!strcmp(argv[i], "--cmd") && i + 1 < argc && ncmd < sizeof cmd / sizeof cmd[0]) {
            sscanf(argv[++i], "%lu:%u,%u,%u,%u", &cmd[ncmd].at, &cmd[ncmd].op, &cmd[ncmd].ctl, &cmd[ncmd].bank,
                   &cmd[ncmd].song);
            ncmd++;
            continue;
        }
        if (nparts == SND_PARTS)
            continue;
        unsigned long off = strtoul(argv[i], NULL, 0);
        parts[nparts].seq = seq + off;
        parts[nparts++].size = seq_size - off;
    }
    snd_banks_parse(&banks, snd, snd_size);
    words = malloc(snd_size);
    if (!words)
        return 2;
    snd_fast_words(snd, snd_size, words);

    unsigned frames = (unsigned)(seconds * SND_RATE), fast_frames = (unsigned)(seconds * rate);
    if (!only_hybrid)
        compare_state(frames, rate);

    /* channels with notes: those whose slots the exact player used */
    unsigned used = 0;
    if (!snd_song_start(&exact, &banks, parts, nparts, playlist))
        return 2;
    for (unsigned i = 0; i < frames; i += 64) {
        int16_t skip[128];
        snd_render(&exact, skip, 64);
        for (unsigned k = 0; k < SND_SLOTS; k++)
            if (exact.slot[k].playing)
                used |= 1u << exact.slot[k].ch;
    }

    int16_t *wet = render_exact(frames, 0, false), *dry = render_exact(frames, 0, true);
    int16_t *wet_fast = render_fast(fast_frames, rate, 0, false);
    if (!only_hybrid) {
        int16_t *wet44 = render_fast(frames, SND_RATE, 0, false), *dry44 = render_fast(frames, SND_RATE, 0, true);
        int16_t *dry_fast = render_fast(fast_frames, rate, 0, true);
        printf("echo %d input %u taps %u %u; tone %d input %u\n", fast.echo.on, fast.echo.input, fast.echo.tap[0],
               fast.echo.tap[1], fast.tone.on, fast.tone.input);
        printf("at44 mix %.1f\nat44 dry %.1f\n", above_difference(wet, wet44, frames), above_difference(dry, dry44, frames));
        levels("level mix", wet, SND_RATE, wet_fast, rate, seconds);
        levels("level dry", dry, SND_RATE, dry_fast, rate, seconds);
        printf("effect %.2f %.2f\n", db(power(wet, frames) / power(dry, frames)),
               db(power(wet_fast, fast_frames) / power(dry_fast, fast_frames)));

        compare_bands("bands mix", wet, frames, wet_fast, fast_frames, rate);

        compare_below_8k("below8k mix", wet, frames, wet_fast, fast_frames, rate);
    }

    if (hw_channels) {
        unsigned hframes = (unsigned)(seconds * DS_MIXER_RATE);
        int16_t *hwet = render_hybrid(hframes, 0, false);
        struct snd_hw_stats st = hw.stats;
        int16_t *hdry = render_hybrid(hframes, 0, true);
        int16_t *fwet = rate == DS_MIXER_RATE ? wet_fast : render_fast(hframes, DS_MIXER_RATE, 0, false);
        levels("hybrid level mix", wet, SND_RATE, hwet, DS_MIXER_RATE, seconds);
        levels("hybrid level dry", dry, SND_RATE, hdry, DS_MIXER_RATE, seconds);
        printf("hybrid effect %.2f %.2f\n", db(power(wet, frames) / power(dry, frames)),
               db(power(hwet, hframes) / power(hdry, hframes)));
        compare_bands("hybrid bands mix", wet, frames, hwet, hframes, DS_MIXER_RATE);
        compare_below_8k("hybrid below8k mix", wet, frames, hwet, hframes, DS_MIXER_RATE);
        levels("hybrid vsfast level mix", fwet, DS_MIXER_RATE, hwet, DS_MIXER_RATE, seconds);
        printf("hybrid voices %lu %lu %lu %lu %lu %.0f %lu %u %lu %.2f %.2f\n", (unsigned long)st.starts,
               (unsigned long)st.taken, (unsigned long)st.moved, (unsigned long)st.dropped, (unsigned long)st.mixed,
               st.events / seconds, (unsigned long)st.lost, hw.samples, (unsigned long)hw.sample_bytes,
               (double)st.own / st.blocks, (double)st.sent / st.blocks);
        if (ncmd) {
            unsigned only = 1u << 16;
            int16_t *a = render_exact(frames, only, true), *c = render_hybrid(hframes, only, true);
            levels("hybrid level effects", a, SND_RATE, c, DS_MIXER_RATE, seconds);
            compare_bands("hybrid bands effects", a, frames, c, hframes, DS_MIXER_RATE);
            free(a);
            free(c);
        }
        free(hwet);
        free(hdry);
    }

    if (only_hybrid)
        return 0;
    if (ncmd) {
        unsigned only = 1u << 16;
        int16_t *a = render_exact(frames, only, true), *b = render_fast(frames, SND_RATE, only, true);
        int16_t *c = render_fast(fast_frames, rate, only, true);
        printf("at44 effects %.1f\n", above_difference(a, b, frames));
        levels("level effects", a, SND_RATE, c, rate, seconds);
        compare_bands("bands effects", a, frames, c, fast_frames, rate);
        compare_below_8k("below8k effects", a, frames, c, fast_frames, rate);
        free(a);
        free(b);
        free(c);
    }

    for (unsigned ch = 0; ch < 16; ch++) {
        char name[32];
        if (!(used >> ch & 1))
            continue;
        unsigned mute = (~(1u << ch) & 0xFFFF) | 1u << 17;
        int16_t *a = render_exact(frames, mute, true), *b = render_fast(frames, SND_RATE, mute, true);
        int16_t *c = render_fast(fast_frames, rate, mute, true);
        printf("at44 ch%u %.1f\n", ch, above_difference(a, b, frames));
        snprintf(name, sizeof name, "level ch%u", ch);
        levels(name, a, SND_RATE, c, rate, seconds);
        snprintf(name, sizeof name, "bands ch%u", ch);
        compare_bands(name, a, frames, c, fast_frames, rate);
        snprintf(name, sizeof name, "below8k ch%u", ch);
        compare_below_8k(name, a, frames, c, fast_frames, rate);
        free(a);
        free(b);
        free(c);
    }
    return 0;
}
